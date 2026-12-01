# Intel Arc B390 (Panther Lake / Xe3) 快速移植与适配指南 (`v0.8.1`)

面向 **Intel Arc B390（Panther Lake / Xe3 iGPU）** 开发者整理的 `Intel-NR` 完整交接包说明，包含开箱便携包、纯源码包与适配指引。

---

## 1. 本交接目录内容清单 (`B390-DevKit-v0.8.1`)

| 文件 / 目录 | 大小 / 定位 | 说明 |
|---|---|---|
| `Intel-NR-DX12-v0.8.1-bmg-full-portable.zip` | ~464 MB · 完整便携包 | 已内置 B580 封板 `bmg.zebin` 与 Full (`150`) + Small (`70`) 冷权重，配 `IntelNR.Launcher.exe` 图形启动器，开箱即可在 B580 上验证 |
| `Intel-NR-DX12-v0.8.1-bmg-github-noweights.zip` | ~237 MB · 无权重发布版 | 已剔除所有 NVIDIA 冷权重（`cold_bins=0`），内置零 Python C++17 解包器 `tools\intel_nr_extract.exe`，支持拖入本地 `nvngx_dlssnr.dll` 离线解包 |
| `Intel-NR-v0.8.1-B390-SourceKit.zip` | 纯源码 + 构筑脚本包 | 自包含全部源码：ESIMD 内核（Full / Small / common）、`bridge-v081`（含 `RecoverFused` / `PrepareY/X` 优化着色器头文件）、`optiscaler-overlay-v081`、`extractor-v081`、`launcher-v081`、网络清单与工程脚本（无 `.bin` 权重、`exe/dll/obj`） |
| `docs/00-README-B390-ADAPTATION.md` | 本文档 | B390 架构差异、必须修改的 4 处源码位置、SPIR-V JIT 快速点亮与 PTL AOT 编包流程 |
| `docs/01-ARCHITECTURE-AND-ABI.md` | 架构与 ABI | 数据流、`nrvk_bridge.dll` 导出接口、控制参数、`nvngx_dlssnr.dll` 解包格式 |
| `docs/02-VERIFIED-BASELINE.md` | 封板基线 | B580 实机/离线 0 ULP 验收成绩与核心二进制 SHA-256 基线 |
| `SHA256SUMS.txt` | 校验文件 | 全部 Zip 与文档的 SHA-256 校验和 |

---

## 2. BMG (Xe2) → B390 (Panther Lake / Xe3) 架构兼容性判断

### 可零改动直接复用的部分
- **神经网络权重格式与解包器（100% 复用）**：B580 的 150 个 Full 权重文件与 70 个 Small 权重文件均已解码为标准 FP16（E4M3→binary16 无损精确表示）及 FP32 `attn_pos_bias`/`scales` 分块布局；`extractor-v081/intel_nr_extract.cpp` 为纯 C++17 `/MT` 实现，仅依赖 `KERNEL32.dll`。
- **D3D12 预处理与融合后处理（100% 复用）**：`bridge-v081/shaders/PrepareY.h`、`PrepareX.h`、`RecoverFused.h`、`NativePrepare.h`、`NativeRecover.h`（CS 6.0 / `frame.hlsl`）在 D3D12 上运行，与 Xe2/Xe3 无关，已在 `v0.8.1` 中完成 `table` 放 VRAM、SoA `scratch` 与单 Pass `RecoverFused` 融合优化。
- **OptiScaler 宿主与图形启动器（100% 复用）**：`optiscaler-overlay-v081` 固定通用顺序 `NR -> SR`、支持自由高度滑块（240–2160 px，Ctrl+Click 128–4320）及面板内 `保存设置 / 恢复默认`；`launcher-v081` 已支持 Intel 显卡自动检测、Proxy 推荐、OptiPatcher、XeSS 兼容修复与离线拖包解包。
- **ESIMD 核心原语**：Xe3 与 Xe2 同属 16-wide SIMD 与 512-bit XMX（`es::xmx::dpas<8,8,float>`、`es::load_2d` / `store_2d`、`grf_size<128>`），算法与张量分块逻辑 (`esimd-kernels/common` 与 `stage2.cpp`) 不需要推倒重写。

---

## 3. B390 适配必须修改的 4 处核心点（附精确位置）

### 修改点 1：放开 PCI Device ID 过滤（BMG `0xE2xx` 硬编码）
当前 `NativeList::open()` 硬编码仅识别 BMG (`0xE2xx`)：
- **`bridge-v081/generated/full/recorded_stage2.hpp` 第 164 行**
- **`bridge-v081/generated/small/recorded_stage2.hpp` 第 164 行**
- （如单独编译测试台：`esimd-kernels/full/recorded_stage2.hpp` 与 `esimd-kernels/small/recorded_stage2.hpp` 同位置）

```cpp
// 当前 BMG 代码 (第 164 行):
if (p.type != ZE_DEVICE_TYPE_GPU || p.vendorId != 0x8086 || (p.deviceId & 0xff00u) != 0xe200u)
    continue;
```
**适配改法**：
D3D12 桥接入口 `engine_open(LUID luid, ...)` 已传入主渲染 DX12 适配器的精确 `LUID`（`requested != nullptr`）。建议当 `requested != nullptr` 时仅校验 `p.type == ZE_DEVICE_TYPE_GPU && p.vendorId == 0x8086` 并直接依赖下方 LUID 比对（第 166–173 行），或同时放行 Panther Lake / B390 对应的 `deviceId` 段（参考 `esimd-kernels/common/official/metric_info_PTL.tsv` 所在世代）。

---

### 修改点 2：ESIMD 内核在 B390 上运行（两条路径：SPIR-V JIT 快速点亮 vs PTL AOT 封板）
当前生产运行流程：
- `esimd-kernels/{full,small}/build.cmd` 第 22 行使用 `-fsycl-targets=spir64_gen -Xs "-device bmg"` AOT 编译为 `bmg.zebin`。
- `bridge-v081/engine.cpp` 第 112 行与 `processor.cpp` 第 739 行读取 `bmg.zebin`，并通过 `bridge-v081/generated/{full,small}/recorded_stage2.hpp` 第 207 行使用 `ZE_MODULE_FORMAT_NATIVE` 加载。

**路径 A（5 分钟快速在 B390 上点亮验证，最推荐先试）**：
本源码包已在 `esimd-kernels/full/native/.spv`（~801 KB）和 `esimd-kernels/small/native/.spv`（~753 KB）保存好未绑定具体硬件二进制的 SPIR-V IL：
1. 将 `.spv` 放至模型目录（或修改 `engine.cpp` L112 / `processor.cpp` L739 读取路径）。
2. 在 `recorded_stage2.hpp` 第 207 行将模块格式从 `ZE_MODULE_FORMAT_NATIVE` 改为 **`ZE_MODULE_FORMAT_IL_SPIRV`**（并在失败时打印 `zeModuleBuildLogGetString`）：
   ```cpp
   const ze_module_desc_t m{ZE_STRUCTURE_TYPE_MODULE_DESC, nullptr, ZE_MODULE_FORMAT_IL_SPIRV,
                            spv_or_zebin.size(), spv_or_zebin.data(), nullptr, nullptr};
   ```
   由 B390 显卡驱动内置 IGC/Level Zero 在首次初始化时直接 JIT 编译为 Xe3 机器码（注意：`nrvk_bridge.dll` 只在分辨率变化/初始化时 `engine_open` 一次，游戏内无逐帧编译开销）。

**路径 B（正式发布 AOT 封板）**：
1. 在 B390 适配机上用 Intel oneAPI 2026.x 的 `ocloc compile -help` 确认驱动/工具链支持的 Xe3 目标名称（通常为 `ptl` / 具体步进代号）。
2. 修改 `esimd-kernels/{full,small}/build.cmd` 第 22 行 `-Xs "-device <ptl_target>"`，或直接用 `ocloc compile -file native/.spv -spirv_input -device <ptl_target>` 生成 `ptl.zebin`。
3. 核对 `ocloc` 日志中无意外寄存器溢出（0 spill），并将 `engine.cpp` L112 / `processor.cpp` L739 改为按设备或目标加载对应 `.zebin`。

---

### 修改点 3：核显 UMA 内存、D3D12↔Level Zero 互操作与队列组验证
B580 为独立显存（dGPU），B390 为系统统一内存核显（UMA iGPU），重点检查：
1. **D3D12 共享资源导出/导入**：
   - `bridge-v081/processor.cpp` 使用 `D3D12_HEAP_FLAG_SHARED` + `CreateSharedHandle` 创建共享句柄，在 `bridge-v081/engine.cpp` 第 138–146 行通过 `zeMemAllocDevice(ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE, handle)` 导入。
   - **实机验证项**：确认 B390 Windows 驱动在 UMA 模式下支持 `ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE` 以及 `ZE_EXTERNAL_SEMAPHORE_EXT_FLAG_D3D12_FENCE`（D3D12 Fence 导入信号量 `prepared` / `completed`）。如日志报错 `zeMemAllocDevice failed` 或 `zeDeviceImportExternalSemaphoreExt failed`，可优先检查是否需要搭配 `D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER` 或最新 Arc 核显驱动。
2. **计算队列组（Compute Queue Ordinal）与 Pacing 模式**：
   - `recorded_stage2.hpp` 第 182–191 行查找首个 `ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE` 队列组。
   - B390 上可通过环境变量快速 A/B 切换排队/同步策略（无需重编 DLL）：
     - `NR_V08_PACING=event-slots`（默认，CPU Event 接力 + 常规队列 + 双预录列表，2077/巫师三均实测 0 stall）
     - `NR_V08_PACING=event-shared`
     - `NR_V08_PACING=late`
     - 通过 `status.json` 与 `nr_stall.log`（写于模型根目录上一级 `nr-intel/`）观测是否出现 `fence_wait > 35 ms` 或绕过计数。

---

### 修改点 4：L3 / SLM 容量与内核 Launch / `Prepare` 耗时核查
- `c32_stripes.hpp` 内部已调用 `NativeList::l3_cache_bytes()` 自动读取目标 GPU 的 L3 大小；无需硬编码 B580 L3 容量。
- **重点核查点**：B390 若 SLM（Shared Local Memory）上限或 EU/XMX 引擎数量、Xe3 2D Block Load (`load_2d` / `store_2d`) 约束存在微调，跑通 SPIR-V JIT 后先用 `stage2` / 游戏内统计看中位数推理耗时与 42 帧离线数值误差（预期与 B580 `0 ULP` 或 `<= 1 ULP` 极小差异，如有大偏移重点检查 `native.hpp` 中的 `attention_exp`、`norm32` 与 `es::load_2d` pitch 边界）。

---

## 4. 源码编译步骤

### 环境要求
- Visual Studio 2022 BuildTools (`v143` 14.44+) + Windows 10/11 SDK (`10.0.26100.0`)
- Intel oneAPI Base / DPC++ Toolkit `2026.1`（提供 `icx-cl.exe`、`ocloc.exe`、`clang-cl.exe`）
- Python 3（仅部分辅助构筑脚本需要；终端用户包**零 Python 依赖**）

### 构建顺序
1. **重编 ESIMD 内核（若改用路径 A SPIR-V JIT，可先跳过此步）**：
   - 分别参考 `esimd-kernels/full/build.cmd` 和 `esimd-kernels/small/build.cmd`，将 `-device bmg` 替换为目标参数。
2. **编译 `nrvk_bridge.dll` (Full & Small)**：
   - 修改 `bridge-v081/generated/{full,small}/recorded_stage2.hpp`（第 164 行 deviceId 过滤，及第 207 行如走 SPIR-V JIT）、`bridge-v081/engine.cpp` 第 112 行与 `bridge-v081/processor.cpp` 第 739 行。
   - 参照 `bridge-v081/build-engine.cmd` 与 `bridge-v081/build-bridge.cmd` 编译生成 `full/nrvk_bridge.dll` 与 `small/nrvk_bridge.dll`（注意链接时必须保留 `/clang:-fno-fast-math /clang:-ffp-contract=off`，否则 `attention_exp`/`norm32` 会精度漂移）。
3. **（可选）编译 `OptiScaler.dll`**：
   - `optiscaler-overlay-v081` 已包含完整 v0.8.1 源码，一般仅改硬件后端时无需重编 `OptiScaler.dll`，直接替换便携包里的 `payload\nr-intel\{full,small}\nrvk_bridge.dll` 与 `bmg.zebin`（及同步 `payload\nrvk_bridge.dll` 为 Full 副本）即可上机测试。
4. **验证权重解包器（如需自带权重测试）**：
   - 使用便携包内的 `tools\intel_nr_extract.exe --dll <path\to\nvngx_dlssnr.dll> --out <out_dir> --profile both`（需 `310.9.16.0` 版 DLL 同时解出 Full+Small；`310.8.0.0` 仅解出 Full）。
