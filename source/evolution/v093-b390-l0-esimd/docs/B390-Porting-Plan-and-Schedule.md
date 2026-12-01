# Intel NR (`v0.8.1`) 从 Arc B580 移植至 Intel Arc B390 (Panther Lake / Xe3) 技术分析、优化方案与实施计划书

> **文档状态**：**Phase 0–4 已于 Intel Arc B390 (`PCI\VEN_8086&DEV_B080&REV_04`) 实机完成并通过全套验证（`OVERALL PASSED = True`）**，仅 Phase 5 实机游戏长稳压测与独立发行打包待在游戏环境中开展；完整实测数据与优化报告见 [B390-Benchmark-and-Optimization-Report.md](file:///d:/b390-nr/B390-Benchmark-and-Optimization-Report.md)  
> **基准版本**：`Intel-NR-DX12-v0.8.1-bmg`（Arc B580 / Xe2 封板基线：84/84 帧 0 ULP、6/6 生命周期 PASS）  
> **目标平台**：Intel Arc B390 iGPU（Panther Lake / Xe3 架构、UMA 统一内存）

---

## 实机完成状态汇总（2026-11-28 更新）

- **Phase 0（环境与探针基线）**：**已完成** — 已安装 Intel oneAPI `2026.2.0`，完成 `b390_d3d12_l0_probe.exe --probe` (`comparisons_failed=0`) 与 `offline`（Full 217 / Small 107）自检。
- **Phase 1 & 2（缺陷修复 + PTL AOT 零溢出封板 + SPIR-V 回退）**：**已完成** — 修复 D1–D7 与 IGC 2026.2 `store_up64_window`/`ResidentBody<32, Up>` ICE，编出 Full `ptl.zebin`（40 核 `spills=0, private=0`）与 Small `ptl.zebin`（42 核 `spills=0, private=0`）及可回退 `kernels.spv`。
- **Phase 3 & 4（UMA/Xe3 剖析与 A/B 优化）**：**已完成** — 新增 `NR_V08_PROFILE=1` 完成 13 段瓶颈剖析，完成 C32 Striping / Pacing / L1 Streaming / 12-tap `history5` / GRF=256 / ViT 分块交错实测；最终保留 B390 自适应 `C32_STRIPES="auto"`（全分辨率稳态提速且 0 ULP）。
- **最终门禁验证（[b390-final\report.json](file:///d:/b390-nr/work/results/b390-final/report.json)）**：`probe`、`offline`、`matrix`（12/12 组 84 帧，对比基线全部 `0 bit diff / 0 ULP`）、`lifecycle`（6/6）、`pacing`（`extra=0` **45.61 FPS** / `extra=2` **45.44 FPS**, `bypass=0`）及 Full/Small `NR_V08_FORCE_SPIRV=1` 全部 **100% PASS**。
- **Phase 5（待游戏实机运行）**：将 [work\payload-b390](file:///d:/b390-nr/work/payload-b390) 内发布件部署至 DX12 游戏目录开展 20,000+ 帧长稳监控与 Launcher 预设收尾。

---

## 一、项目全景与源码架构深度剖析

### 1.1 项目定位与核心链路

本项目是面向 Intel Arc GPU 的 **DX12 Neural Rendering（DLSS 5 / NR）原生推理与游戏注入运行时**。它通过离线无损解包 NVIDIA `nvngx_dlssnr.dll` 中的冷权重（运行时零依赖 NVIDIA DLL），将完整的神经网络推理图重写为 **40 个手写 Intel ESIMD + XMX DPAS 内核**，运行在 **Level Zero Regular Command List** 上，并经由 D3D12 共享缓冲桥接至 `OptiScaler.dll`，以固定顺序 **`NR → SR（XeSS/FSR）→ FG`** 插入 DX12 游戏渲染管线。

```mermaid
flowchart TD
    G["DX12 游戏渲染管线\nColor(HDR/LDR) + Motion + Depth + Jitter"] --> O["OptiScaler.dll\n(dlssnr/backend/IntelBackend.cpp)\n固定顺序: NR -> SR -> FG"]
    O -->|"NRB_Frame\n(含 IntelInputHeight 自由高度)"| P["nrvk_bridge.dll\n(bridge-v081/processor.cpp)"]

    subgraph D3D12_PREP ["D3D12 预处理阶段 (frame.hlsl -> CS 6.0)"]
        P -->|"原生分辨率"| NP["NativePrepare"]
        P -->|"降采分辨率 (如 1440p->720p)"| PY["PrepareY (32x4 SLM 权重缓存)"]
        PY --> PX["PrepareX (16x4 SLM 行缓存)"]
    end

    NP & PX -->|"NT Shared Handle\nD3D12_HEAP_FLAG_SHARED\n-> zeMemAllocDevice(0x80)"| SYNC["跨 API 同步接力\n默认 EventSlots: CPU Highest Worker\nD3D12 prepared Fence -> Event -> L0 -> network_done Fence"]

    subgraph L0_GRAPH ["Level Zero 预录制双槽计算图 (engine.cpp + frozen_runner.inc)"]
        SYNC --> E0["Front 边界特征 + C32 编码\n(image_boundary.hpp + small.hpp)"]
        E0 --> E1["C64 / C128 / C256 空间注意力\n(small_core.hpp + spatial_deep.hpp)"]
        E1 --> E2["Split16 编码 + 40-pass ViT 骨干\n(split_round1.hpp + deep.hpp + vit.hpp)"]
        E2 --> E3["Split16 / C256 / C128 / C64 / C32 解码 + Tail 后处理\nFull: 193 pass / 217 launches\nSmall: 95 pass / 107 launches"]
    end

    E3 -->|"netout 共享缓冲\n+ 历史帧 ping-pong"| REC

    subgraph D3D12_REC ["D3D12 还原阶段 (frame.hlsl)"]
        REC["是否降采?"] -->|"原生"| NR["NativeRecover"]
        REC -->|"降采"| RF["RecoverFused (16x16 单 Pass SLM 融合\nFP16 pack_half3 残差上采回原生分辨率)"]
    end

    NR & RF -->|"output_ready Fence\n+ 3 槽输出环"| O2["返回 OptiScaler 合成\n进入 SR (XeSS/FSR) -> Present"]
```

### 1.2 核心源码目录与模块职责拆解

| 模块目录 | 关键源码文件 | 核心职责与实现细节 | B390 移植改动量 |
|---|---|---|---|
| **桥接运行时**<br>`bridge-v081/` | `processor.cpp` (802 行) | 导出 `NRVK_AttachToBridge` / `NRVK_Shutdown` / `NRVK_ComponentSelfTest`；管理 5 个 D3D12 Compute PSO、3 槽输出环、异步状态写入 `status.json`、`run_worker()` 跨线程接力、3 种 Pacing 模式（`EventShared` / `EventSlots` / `Late`）与 GPU 时间戳采样。 | **中**：修默认 Pacing 宏、模型文件/格式探测、更新 `profile/build_id` |
| **L0 执行引擎**<br>`bridge-v081/` | `engine.cpp` (194 行)<br>`generated/{full,small}/recorded_stage2.hpp` (292 行)<br>`generated/{full,small}/frozen_runner.inc` (267 行) | 加载 `.zebin`/`.spv`、构造运行时 `Graph`（路由 + 显存池着色 + 矩阵视图）、打包上传 u8/FP16 权重、预录双历史帧 `zeCommandList`（`EXPLICIT_ONLY` FIFO 常规列表）、通过 `ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE` 导入 D3D12 缓冲。 | **高（核心改点）**：修复 3 参 `open()` 编译错误、放开 `0xE200` 过滤、支持 SPIR-V JIT / PTL AOT、接入 C32 Striping |
| **D3D12 着色器**<br>`bridge-v081/` | `frame.hlsl` (254 行)<br>`compiled-shaders/*.h` | `NativePrepare`、`PrepareY`、`PrepareX`、`NativeRecover`、`RecoverFused`。已采用 `table` 常驻 VRAM、SoA `scratch` 及 `RecoverFused` 单 Pass SLM 融合（B580 降采还原提速 `3.57×`）。 | **低**：硬件无关，100% 复用；后期可针对 UMA 探索带宽减负 |
| **ESIMD/XMX 内核**<br>`esimd-kernels/{full,small}/` | `native.hpp` (435 行)<br>`small.hpp` / `small_core.hpp` / `small_transition.hpp`<br>`spatial_deep.hpp` (499 行) / `spatial_transitions.hpp`<br>`split_round1.hpp` / `deep.hpp` / `vit.hpp` / `window_attention.hpp`<br>`image_boundary.hpp` (443 行) | 40 个 ESIMD 内核实现完整 U-Net + Window Attention + ViT 网络。全部使用 `es::xmx::dpas<8,8,float>`、`es::load_2d`/`store_2d`、`grf_size<128>`（0 spill、0 scratch、0 SLM bank conflict）。已内置编译好的 `native/.spv`（Full 820 KB、Small 770 KB）。 | **中→高**：路径 A 直接 JIT 复用 `.spv`；路径 B 用 `ocloc -device ptl` AOT 重编；P2 阶段针对 Xe3 12-core/256KB SLM 调优 |
| **宿主层**<br>`optiscaler-overlay-v081/` | `dlssnr/backend/IntelBackend.cpp` (809 行)<br>`dlssnr/backend/Selector.cpp`<br>`dlssnr/DlssNr_Menu.cpp` | 固定走 `Kind::Intel` 与 `NR -> SR`；通过 `nr_hdr_proxy` + `nr_input_adapter.hlsl` 完成输入契约适配、14.5 calls/frame 同帧去重、10 s 卡死熔断保护及自由高度滑块 UI（240–2160 px）。 | **零→低**：运行时免重编即可测试；封板期可加 B390 默认推荐档位 |
| **权重解包与启动器**<br>`extractor-v081/`<br>`launcher-v081/` | `intel_nr_extract.cpp` (`KERNEL32.dll` 零依赖)<br>`IntelNR.Launcher.exe` | 离线解析 `nvngx_dlssnr.dll` PE 资源并做 100% SHA-256 校验输出 150 个 Full + 70 个 Small 权重（已转为 XMX FP16 分块）；启动器负责显卡检测、Proxy 安装与部署。 | **零→低**：解包器 100% 复用；启动器需确认识别 `0xB080` 并推荐 B390 档位 |
| **测试套件**<br>`Intel-NR-v0.8.1-B390-TestKit/` | `Run-B390-TestSuite.ps1`<br>`b390_d3d12_l0_probe.exe`<br>`intel_host_gpu.exe`<br>`concurrent_pacing_bench.exe`<br>`frame_metrics_ulp.exe` | 5 步递进验证：硬件互操作探针 → 离线路由/组件自检 → 720p 冒烟 → 12 组×7 帧（84 帧）金标比对 → 6 项生命周期 + 120 帧并发 Pacing 压测。 | **零**：已放开 GPU ID 限制，开箱可用 |

### 1.3 源码中的关键工程设计与数值契约（移植红线）

1. **严格的位级精度契约（不可破坏）**：
   - `build-engine.cmd` 与 `esimd-kernels/*/build.cmd` 强制携带 **`/clang:-fno-fast-math /clang:-ffp-contract=off`**。
   - `native.hpp:123-131`（`norm32<true>`）与 `deep.hpp:23-27`（`deep_split_norm`）及 `small_core.hpp:52-57` 特意用 `bit_cast_view<Word>() & 0x7fff` 清符号位的方式强制阻断 IGC 将 `a*a + b*b` 融合成 FMA，以与冻结金标逐位一致；而 `spatial_deep.hpp:415` 则刻意使用 `ee::fma` 匹配冻结空间着色器的收缩行为。
   - **移植约束**：在 B390 上无论走 SPIR-V JIT 还是 PTL AOT，**严禁开启 `-ffast-math` 或改变 FMA 收缩属性**，否则会导致 `attention_exp` 与 `norm32` 数值漂移。
2. **无损 u8 权重打包与高速位运算解包**：
   - `native.hpp:59-63` 的 `unpack_weight_u8()` 仅用 2 条整数扩展/移位/掩码指令（`int8 -> int16 -> (<< 7) & 0xbfff -> bit_cast<half>`）将 1 字节码字无损还原为 FP16（256/256 码字逐位一致），相比 Round 6c 消除了全部 `mad 128:w` 并缩减指令数 13%–23%。
   - 当前权重显存账本：
     - **Full**：360 个唯一矩阵视图（66 个 u8 视图 = `110.10 MB`，294 个 FP16 视图 = `67.46 MB`，打包后总计 **`177.56 MB`**，冷文件 150 个 ~286 MB）。
     - **Small**：152 个唯一矩阵视图（42 个 u8 视图 = `103.81 MB`，110 个 FP16 视图，冷文件 70 个 ~222 MB）。
3. **128 GRF 零溢出架构**：
   - 全部 40 个核显式声明 `small_grf = sx::properties{ix::grf_size<128>}`，在 B580 上实现 **40/40 核 0 spill、0 scratch、0 private、0 SLM bank conflict**。
4. **C32 Striping 动态条带机制（已写好但默认关闭）**：
   - `c32_stripes.hpp` 根据 `NativeList::l3_cache_bytes()` 自动切分 C32 编码/解码条带使工作集落入 L3 的 85% 以内，`frozen_runner.inc:170-181` 已包含防覆盖的 `STRIPE_LIVE_IN_PROTECTION`。B580 因 456 GB/s GDDR6 带宽充裕而默认关闭，但 B390 上这是核心带宽优化武器。

---

## 二、B580 (Xe2 dGPU) vs B390 (Xe3 iGPU) 差异分析与本机实测诊断

### 2.1 本机实机环境与探针实测结果（已完成采集）

在当前目标机上执行硬件信息采集、`b390_d3d12_l0_probe.exe --probe` 以及 `Run-B390-TestSuite.ps1 -Suite offline`，获得如下一手基线：

| 诊断项 | 实测结果 | 移植含义 |
|---|---|---|
| **GPU 型号与 PCI ID** | `Intel(R) Arc(TM) B390 GPU`<br>`PCI\VEN_8086&DEV_B080&REV_04` | Device ID 为 **`0xB080`**，与代码硬编码 `0xE2xx` 不符，必须修改 |
| **显卡驱动与 L0 API** | 驱动 `32.0.101.9175`；Level Zero API **`1.17`**（`ze_intel_gpu64.dll` + `igc-default64.dll`） | 支持最新 Xe3 扩展（含 `ZE_extension_external_semaphores`、`ZE_extension_device_luid`、`ZE_extension_memory_compression_hints`、`ZE_experimental_mutable_command_list`） |
| **CPU 与系统内存 (UMA)** | 14 核处理器 + **32 GB (8×4 GB) LPDDR5X @ 8533 MT/s** | 128-bit 理论峰值带宽 **~136.5 GB/s**（与 CPU/游戏 3D 共享），约为 B580 的 **30%** |
| **DXGI 多适配器枚举** | 发现 **2 个** `0x8086:0xB080` DXGI 适配器（`LUID 0x101d3` 与 `0x1b051`）+ `OrayIddDriver`；L0 绑定 `0x101d3` | 必须使用 **精确 LUID 匹配**，绝不能仅靠 `vendorId==0x8086` 盲选 |
| **L0 队列组** | `ordinal=0, flags=0x7`（Compute + Copy + Cooperative） | 常规计算队列组可用 |
| **D3D12↔L0 共享内存** | `D3D12_COMMITTED_RESOURCE (flag=0x80)`: **PASS (16 MB, byte_diff=0, bit_diff=0)**<br>`D3D12_COMMITTED_OPAQUE_WIN32 (0x04)`: PASS<br>`D3D12_HEAP (0x40)`: PASS | `processor.cpp` 现有 `D3D12_HEAP_FLAG_SHARED` + `zeMemAllocDevice(0x80)` 路径在 B390 UMA 上 **100% 兼容，零改动可用** |
| **跨 API 同步延迟** | `CPU_EVENT` (240 次): **PASS, 0 timeout**, 中位 **`14.6 µs`** (p95 `16.7 µs`, p99 `150.3 µs`)<br>`D3D12_FENCE` 外部信号量 GPU 往返 (240 次): **PASS, 0 timeout**, 中位 **`111.2 µs`** (p95 `252.3 µs`, p99 `498.5 µs`) | 现有 `EventSlots`（CPU Event 接力）延迟极低且稳定；同时具备向纯 GPU 外部信号量演进的驱动能力 |
| **Pinned H2D+D2H 实测带宽** | `56.064 GB/s`（32 MB 往返中位 `598.5 µs`） | 印证 UMA 单向有效拷贝带宽约 28 GB/s，凸显零拷贝共享缓冲和降低 DRAM 读写的必要性 |
| **TestKit 离线自检** | `plan_full` (217 launches × 3 分辨率) + `plan_small` (107 launches × 3 分辨率) + `component-self-test`: **100% PASS** | 便携包内冷权重与路由清单完整无损 |
| **本机编译工具链现状** | **已装**：VS 2022 BuildTools、Win11 SDK `10.0.26100.0`、Vulkan SDK `1.4.363.0` (`dxc.exe`)<br>**缺失**：**Intel oneAPI Base / DPC++ Toolkit `2026.x`**（`clang-cl`、`icx-cl`、`ocloc`、SYCL headers） | **前置动作**：需安装 Intel oneAPI 2026.1（或含 DPC++ 编译器与 `ocloc` 的独立组件） |

### 2.2 B580 (Xe2) 与 B390 (Xe3) 核心硬件对比与性能瓶颈预测

| 维度 | Intel Arc B580 (BMG-G21 / Xe2) | Intel Arc B390 (Panther Lake / Xe3) | 比例 / 架构差异影响 |
|---|---|---|---|
| **设备类型与功耗墙** | 独立显卡 (dGPU), 190 W TBP | 移动核显 (UMA iGPU), SoC 共享功耗墙 | B390 存在 CPU+GPU 功率/热预算动态分配，易受热节流影响 |
| **Xe-Core / XMX 引擎** | 20 Xe2-cores / 160 XMX | **12 Xe3-cores / 96 XMX** | 核心数为 B580 的 **60%**；但 Xe3 单核 XMX 效率更高且支持可变 GRF |
| **峰值频率** | 2670 MHz | ~2500 MHz | 频率接近（~94%），但实战受功耗限制会有波动 |
| **片上 L2/L3 缓存** | 18 MiB L2 | **16 MiB L2** | 容量接近（89%），单核可用 L2 反而更大（1.33 MB/核 vs 0.90 MB/核）！ |
| **每 Xe-Core SLM** | 192 KB | **256 KB (+33%)** | SLM 充裕度提升，高 SLM 占用的空间注意力核不再受限于占用率 |
| **显存/内存带宽** | 12 GB GDDR6 · **456 GB/s** (独立) | 32 GB LPDDR5X-8533 · **~136.5 GB/s** (共享) | **头号瓶颈！带宽仅 B580 的 30%**，且需与游戏 3D 渲染与 CPU 争抢 |
| **B580 720p 实测耗时** | Full `8.70 ms` / Small `5.06 ms` (纯网络) | **预期未优化**：Full ~`16–22 ms` / Small ~`9–13 ms`<br>**预期优化后**：Full ~`12–16 ms` / Small ~`6.5–9 ms` | 在 B390 上 **Small 模型 + 540p–720p 降采** 将是畅玩 60+ FPS 的主力组合 |

> **关键洞察（来自 B580 VTune 数据反推 B390 瓶颈）**：  
> 在 B580 上，Full 模型 `0-192` 的 DRAM 读写已达 `85.5 GB/s`（Small 为 `88.3 GB/s`），这已经占到 B390 整机理论峰值带宽（`136.5 GB/s`）的 **63%–65%**！而在 C32 阶段（`ord 1-4` 与 `ord 188-191`），L3 Miss 高达 **35%–40%**，DRAM 读写高达 **`70.9 GB/s`**。加上游戏本体 3D 渲染与超分同时消耗内存带宽，**B390 移植后的第一瓶颈必然是 UMA 内存带宽（Memory-Bound），其次才是 12 Xe-core 的 XMX 算力与波次尾效应（Tail-Wave）**。

---

## 三、源码级移植阻塞点与隐藏缺陷清单（共 7 项）

通过对 `SourceKit` 逐行静态审计，除官方文档列出的 4 个适配点外，**额外发现 5 处会导致编译失败或运行时行为退化的隐藏缺陷**：

| 编号 | 严重度 | 精确源码位置 | 现状问题 | 修复方案 |
|---|---|---|---|---|
| **D1** | **P0 编译阻断** | `bridge-v081/engine.cpp:113`<br>vs<br>`bridge-v081/generated/{full,small}/recorded_stage2.hpp:141` | `engine.cpp` 调用 3 参数 `gpu.open(bytes, &luid, ordinal)`，但 `recorded_stage2.hpp` 的 `NativeList::open()` 仅声明 2 参数 `(zebin, requested=nullptr)`，**直接编译报错**！ | 在两份 `recorded_stage2.hpp` 中为 `open()` 补齐第 3 参数 `int requested_ordinal = -1`，当 `requested_ordinal >= 0` 时校验并选用指定计算队列组，否则回退至首个 Compute 队列组。 |
| **D2** | **P0 运行阻断** | `bridge-v081/generated/{full,small}/recorded_stage2.hpp:164`<br>`esimd-kernels/{full,small}/recorded_stage2.hpp:158` | 硬编码 `(p.deviceId & 0xff00u) != 0xe200u`，直接拒识 B390 (`0xB080`) 并抛异常。 | 当 `requested != nullptr` 时仅校验 `p.type == ZE_DEVICE_TYPE_GPU && p.vendorId == 0x8086` 并依赖下方精确 LUID 匹配；无 LUID 时允许 Xe2 (`0xE2xx`) 与 Xe3/PTL (`0xB0xx`)。同时更新错误提示文案（移除 `BMG` 限定）。 |
| **D3** | **P0 运行阻断** | `bridge-v081/engine.cpp:112`<br>`bridge-v081/processor.cpp:739`<br>`bridge-v081/generated/{full,small}/recorded_stage2.hpp:207` | 硬编码加载 `bmg.zebin` 且固定 `ZE_MODULE_FORMAT_NATIVE`。B390 无法执行 BMG ISA 二进制。 | 实现**自适应二进制加载**：优先按目标设备寻找 `ptl.zebin`（`ZE_MODULE_FORMAT_NATIVE`），若不存在则自动回退加载 `kernels.spv`（`ZE_MODULE_FORMAT_IL_SPIRV`）并缓存编译日志；同时兼容保留 `bmg.zebin` 以便单份代码跨 B580/B390 运行。 |
| **D4** | **P0 编译阻断** | `bridge-v081/build-engine.cmd:3,11,12`<br>`bridge-v081/build-bridge.cmd:3,12`<br>`esimd-kernels/{full,small}/build.cmd:22` | 全部硬编码原作者机器路径 `E:/NR-Workspaces-20261015/...`，本机无法直接构建。 | 全部改写为基于 `%~dp0` 的相对路径（指向 `SourceKit` 内部自带的 `common/official`、`bridge-include`、`compiled-shaders`、`generated/{full,small}` 及本机 `VulkanSDK/Include`），新增一键总控脚本 `build-b390.cmd`。 |
| **D5** | **P1 行为退化** | `bridge-v081/processor.cpp:146-149`<br>`bridge-v081/build-bridge.cmd:12` | `processor.cpp` 默认 `#define NR_PACING_DEFAULT_MODE 2` 对应 `Pacing::Late`（额外建 Direct 队列），而非文档声称的 `EventSlots` (`1`)！且 `build-bridge.cmd` 未传入覆写宏。 | 在 `processor.cpp` 将默认值改为 `1`（`Pacing::EventSlots`）或在 `build-bridge.cmd` 显式追加 `/DNR_PACING_DEFAULT_MODE=1`，避免重编 DLL 后静默退回 `Late` 模式。 |
| **D6** | **P1 性能漏失** | `bridge-v081/engine.cpp:104,125`<br>`bridge-v081/generated/{full,small}/c32_stripes.hpp:14` | `engine.cpp:125` 硬编码 `stripe_option="0"` 且第 104 行调用 `runner->record()` 而非 `runner->record_step()`，导致源码里已经写好的 C32 Striping 机制在运行时完全不可用（连环境变量都无法开启）。 | 在 `engine.cpp` 中增加 `NR_V08_C32_STRIPES` 环境变量读取（B390 默认 `"auto"`，支持 `"0"`/`"auto"`/`K` 实时 A/B 对比），并将第 104 行循环切换为 `i = runner->record_step(q, i, true, striping)`；同时核实 `expected_launches` 在开启条带时的动态校验逻辑（不能再写死 217/107）。 |
| **D7** | **P2 观测与产品化** | `bridge-v081/processor.cpp:630-631`<br>`launcher-v081/` | `status.json` 硬编码 `"profile":"level-zero-bmg"` 与 `"build_id":"intel-nr-dx12-v0.8-bmg"`；启动器推荐配置面向 B580。 | 改为按运行时检测到的 GPU 自动输出 `"level-zero-ptl"` / `"intel-nr-dx12-v0.8.1-b390"`，并在启动器中为 `0xB080` 预设 Small + 600p/720p 推荐配置。 |

---

## 四、面向 Intel B390 (Xe3 + UMA) 的分层优化方案

本优化方案严格遵循 **“先正确点亮 → 再测量定位 → 后逐项量化验证（每项必须过 84 帧数值门禁 + 帧时中位数/p99 回归）”** 的工程原则，分三级推进：

### 4.1 P0 级：快速点亮与 AOT 零溢出封板（必做）

1. **路径 A：SPIR-V JIT 快速点亮（Day 1–2）**
   - 直接复用 `esimd-kernels/{full,small}/native/.spv`，通过 `ZE_MODULE_FORMAT_IL_SPIRV` 交由 B390 驱动内置 IGC (`32.0.101.9175`) 首次初始化 JIT 为 Xe3 机器码。
   - **目标**：最快跑通 `TestKit` 的 `smoke` → `matrix (84 帧)` → `lifecycle (6 项)` → `pacing (120 帧)`，立刻获得 B390 的真实性能基线与 ULP 精度数据（无需等待所有 ESIMD 内核重编）。
2. **路径 B：PTL AOT 正式封板（Day 3–4）**
   - 安装 Intel oneAPI 2026.x 后，用 `ocloc compile -help` 确认本机驱动与工具链对应的 Xe3 目标名（`ptl` / `ptl-h` / 具体 stepping）。
   - 执行 AOT 编译生成 `full/ptl.zebin` 与 `small/ptl.zebin`，消除游戏启动或切换分辨率时的 JIT 首次编译卡顿（JIT 首次编译 40 个 ESIMD 核预计耗费 2–6 秒，AOT 可压降至 < 50 ms）。
   - **逐核 ISA 门禁检查**：解析 `ocloc` 编译日志与 `.ze_info`，逐核确认 **40/40 核均为 0 register spill、0 scratch space、0 禁用缓存消息**；对比 JIT 与 AOT 在 720p/1080p 下的性能差异与 0 ULP 一致性。

### 4.2 P1 级：UMA 带宽减负与跨队列并发优化（高 ROI，预期提速 15%–35%）

1. **核心优化 1：激活并精调 C32 Striping（直击 UMA 带宽命门）**
   - **原理**：在 B580 VTune 数据中，C32 编码（`ord 1-4`）与解码（`ord 188-191`）合计占 Full 整图耗时 ~17%、Small 耗时 ~16%，且 DRAM 读写高达 `70.9 GB/s`、L3 Miss 高达 `38%–40%`。开启 Striping 后 DRAM 流量直接腰斩至 `35.9 GB/s`，L3 Miss 降至 `15%`。
   - **B390 调优策略**：
     - 验证 `NativeList::l3_cache_bytes()` 在 B390 上是否准确返回 `16 MiB`（若返回 0 则更新 `fallback_l3 = 16*1024*1024`）；
     - 针对 720p / 900p / 1080p / 600p 分别做 `NR_V08_C32_STRIPES = 0 / 2 / 3 / 4 / auto` 的 A/B 实测（注意同时测**单独跑帧**和**带游戏 3D 负载并发压测 `concurrent_pacing_bench extra=2`**，因为在并发带宽争抢下 Striping 的收益会进一步放大！）；
     - 同步扩展 Small 模型的 C32 Striping 实测（`small/frozen_runner.inc:201` 已实现 2-pass 条带录制）。
2. **核心优化 2：UMA Pacing 模式与同步开销压榨**
   - 在 `concurrent_pacing_bench.exe` (`extra=0, 2, 4`) 下系统横评 3 种 Pacing 模式：
     - `event-slots`（3 槽独立共享缓冲，更高并发度，但多占 ~150–250 MB 系统共享内存）；
     - `event-shared`（1 槽复用共享缓冲，省 2/3 共享缓冲占用，且更利于 L2 常驻缓存复用！在 UMA 上值得重点对比）；
     - `late`（独立 Direct 还原队列）。
   - **进阶实验**：利用本机已探明 PASS 的 `ZE_extension_external_semaphores`（`D3D12_FENCE` 导出至 L0 Wait/Signal），原型验证 **纯 GPU 侧 D3D12↔L0 互同步**（消除 `run_worker()` CPU 唤醒抖动，重点对比 p99 帧时与 `post_network_ms` 尾延迟，避免 CPU 高负载游戏下 Worker 线程调度引发的 150–700 µs 尖峰）。
3. **核心优化 3：Front / Tail 像素边界核访存减负（`image_boundary.hpp`）**
   - **现状剖析**：B580 实测中 `Front (ord 0)` + `Tail (ord 192)` 合计耗时 **`0.97 ms`**，在 Small 模型中占比高达 **20.5%**！阅读 `image_boundary.hpp:325-345` 发现：
     - `history5()` 做 5-tap Catmull-Rom 滤波，每 tap 调 4 次 `es::gather<float, 64, 4>`，即单次 `history5` 触发 **20 次跨行散读**；
     - `Front`（第 357 行）和 `Tail`（第 415 行）对同一帧历史缓冲**分别独立执行一次 `history5()`**（同一像素读取 40 次 history RGBA32F！）；
     - `history` 缓冲使用 `FP32`（16 B/像素），而 `color`/`netout` 共享缓冲也是 `FP32`（`processor.cpp:373`：`n*16` 字节），在 720p 下单帧仅输入输出缓冲就读写超过 60 MB。
   - **优化方向**（严格验证数值门禁 `max_half_ulp <= 1, PSNR > 55 dB`）：
     - ① 评估在 `image_boundary.hpp` 中用 `es::load_2d` 或按 4×4 tile 共享边界缓存减少重复 `gather`；
     - ② 评估 `history` 缓冲在 `Front` 与 `Tail` 间复用已采样 history（仅在 `ctl[11]==0` 默认关闭 depth-neighborhood 时 Front 与 Tail 采样坐标完全一致！可直接省掉 Tail 中整套 20-tap `history5` + `motion` 采样！需检查显存额外占用：720p FP32 仅 14.7 MB，或 FP16 仅 7.3 MB，对比收益）；
     - ③ 检查 `RecoverFused` 与 `PrepareY/X` 在 B390 上的耗时占比（因 UMA 带宽为 B580 的 30%，B580 上 `0.84 ms` 的 Prepare+Recover 在 B390 上可能膨胀至 `2.2–2.8 ms`！），评估将 `NativePrepare` 合并进 `Front` 消除一次全帧写+读，或对 `PrepareY/X` 调整 `[numthreads]` 以提升 B390 L1/L2 命中率。
4. **核心优化 4：B390 专属默认档位与画质/帧率甜点标定**
   - 标定 1080p / 1200p / 1440p 渲染分辨率下 `IntelInputHeight = 480 / 540 / 600 / 720` × `{Small, Full}` 的端到端耗时与画质主观/客观（PSNR/SSIM）曲线，为 B390 掌机/轻薄本制定开箱推荐预设（预计 **Small + 540p/600p** 达成 60–90 FPS 甜点，**Full + 600p** 达成高画质 45–60 FPS 甜点）。

### 4.3 P2 级：Xe3 (Panther Lake) 微架构深度调优（探索项，追求极致性能）

1. **12 Xe-core 波次对齐（Wave Occupancy & Tail-Wave 消除）**
   - 当前内核工作组配置针对 B580 的 **20 Xe-core** 调优：
     - `Dense<0/3/4>` (`native.hpp:375`)：`local = {3, 2}`（每组 6 线程，M=32, N=32）；
     - `DenseN16<1/2, 32>` (`native.hpp:404`)：`local = {3, 2}`；
     - `DeepVitHead` (`deep.hpp:151`)：`local = {3, 2}`；
     - `VitAttn<16>` (`vit.hpp:31`)：`local = {2, 2}`。
   - B390 为 **12 Xe-core（2 Render Slices × 6 Xe-cores）**，每个 Xe3-core 具备更高的硬件线程槽位与更强 XMX 单元。需通过 Level Zero 逐段计时（复用 `stage2` 分段 profiler）定位 B390 上耗时 Top-5 算子家族（重点盯防 `ViT` `ord 74-113`、`C32`、`C128/C256`、`Front/Tail`），微调 `{MBlocks, local_x, local_y}` 消除 12-core 下的尾波空闲。
2. **Xe3 可变 GRF 分配 & 256 KB SLM 扩容红利**
   - Xe3 引入 **Variable Register Allocation** 与 **256 KB SLM**（较 Xe2 的 192 KB +33%）。
   - 对寄存器最紧张的核（如 `VitQkv`、`Dense<0>`、`SplitL0`、`GroupedFfn`）分别对比 `grf_size<128>` vs 编译器自动 GRF（去掉强制 `small_grf`）的 spill、occupancy 与实测 ms。
   - 评估 `C64`/`C128` 空间注意力核能否利用更宽裕的 256 KB SLM 增大驻留瓦片或合并冗余 `es::barrier()`。
3. **LPDDR5X 内存预取距离重调**
   - LPDDR5X-8533 访问延迟高于本地 GDDR6，当前 `native.hpp:273-307`（`k+64`/`k+80`/`k+96`/`k+112`）与 `spatial_deep.hpp:90,122,184,337,390,459`（`k+32`）的 `prefetch_weight_*` 提前量按 BMG 延迟设定；在 B390 上可对热点算子做 `k+32 / k+64 / k+96` 参数扫描，结合 `metric_info_PTL.tsv`（源包已内置！）采集的 `SBID%`、`XMX active%` 与 `L3 Miss%` 指导调参。
4. **Spatial 冷矩阵 u8 无损压缩扩展评估**
   - 检查 Full 的 294 个 FP16 矩阵与 Small 的 110 个 FP16 矩阵是否全部源自 NVIDIA E4M3 码表（即是否 100% 可无损打包为 u8）；若可行，可将总权重读写体积再压降 ~30%–40%（`67.5 MB -> 33.7 MB`），对 B390 UMA 带宽具有显著红利。

---

## 五、分阶段移植实施计划书（Phase 0 – Phase 5）

### Phase 0：开发环境搭建与基线锁定（Day 1）
- **核心任务**：
  1. 在本机安装 **Intel oneAPI Base Toolkit / DPC++ Compiler `2026.1`**（至少勾选 `Intel oneAPI DPC++/C++ Compiler`、`ocloc`、Level Zero/TBB/UMF 运行时头文件）。
  2. 验证 `icx-cl --version`、`clang-cl --version`、`ocloc compile -help`（确认 Xe3/PTL 目标参数名）。
  3. 建立工作分支/目录 `d:\b390-nr\work\`（保留 `B390-DevKit-v0.8.1` 原始包只读不污染），编写相对路径化构建脚本 `build-b390.cmd`。
- **验收门禁 (Exit Criteria)**：
  - `ocloc` 可正常识别目标架构（如 `ptl`）；
  - `b390_d3d12_l0_probe.exe --probe` 与 `TestKit -Suite offline` 留存基线报告（**已完成**，均 100% PASS）。

### Phase 1：源码缺陷修复与 SPIR-V JIT 快速点亮（Day 2）
- **核心任务**：
  1. 修复 **D1**（`recorded_stage2.hpp` 补齐 `requested_ordinal` 3 参 `open()`）。
  2. 修复 **D2**（放开 `0xE200` 过滤，严格按精确 LUID 匹配，适配本机双 `0xB080` 适配器）。
  3. 修复 **D3**（支持加载 `.spv` 走 `ZE_MODULE_FORMAT_IL_SPIRV` 及自动回退机制，失败打印完整 `zeModuleBuildLog`）。
  4. 修复 **D4**（相对路径化构建脚本）与 **D5**（`NR_PACING_DEFAULT_MODE=1` `EventSlots`）。
  5. 编译生成首批 B390 可运行版 `full/nrvk_bridge.dll` 与 `small/nrvk_bridge.dll`，放入独立测试 payload。
- **验收门禁 (Exit Criteria)**：
  - 跑通 `Run-B390-TestSuite.ps1 -Suite smoke`：Full 与 Small 各 7 帧均 `PASS`、`bypass=0`、`history=[0,1,1,1,1,1,1]`；
  - 跑通 `-Suite matrix -KeepFrames`（12 组×7 帧 = 84 帧）：记录 `golden_sha_match`；若有非 0 ULP 帧，用 `frame_metrics_ulp.exe` 验证必须满足 **`max_half_ulp <= 1`、`psnr_rgb_db > 55 dB`、`ssim_rgb_8x8 > 0.9999`**；
  - 跑通 `-Suite lifecycle`（6/6 PASS）与 `-Suite pacing`（120 帧 0 timeout），记录 **B390 V0（JIT 未优化）全矩阵性能基线表**。

### Phase 2：PTL AOT 正式编包与逐核 ISA 体检（Day 3 – Day 4）
- **核心任务**：
  1. 使用 `ocloc compile -file native/.spv -spirv_input -device <ptl_target>`（以及全源码 `icx-cl -fsycl-targets=spir64_gen -Xs "-device <ptl_target>"`）编译生成 `full/ptl.zebin` 与 `small/ptl.zebin`。
  2. 核查全部 40 个核的编译日志与 `.ze_info`：确认寄存器用量、spill=0、scratch=0、SLM 大小无异常；若个别核在 Xe3 上出现 spill，针对性调整编译选项或内联展开因子。
  3. 切换 `nrvk_bridge.dll` 默认走 `ptl.zebin`（`ZE_MODULE_FORMAT_NATIVE`），保留 `.spv` 兜底回退。
  4. 对比 AOT vs JIT 的首次初始化耗时、720p/1080p 帧时中位数/p99 与 84 帧数值一致性。
- **验收门禁 (Exit Criteria)**：
  - `ptl.zebin` 40/40 核 **0 spill、0 scratch**；
  - 首次初始化时间由秒级降至 **< 100 ms**；
  - `TestKit -Suite all` 全套通过（84 帧数值达标 + 6/6 生命周期 + 并发 Pacing 0 stall）。

### Phase 3：B390 UMA 带宽优化与并发 Pacing 调优（Day 5 – Day 8）
- **核心任务**：
  1. **接入并调优 C32 Striping（D6）**：在 `engine.cpp` 接通 `record_step()` 与 `NR_V08_C32_STRIPES`，实测 Full & Small 在 600p/720p/900p/1080p 下 `K=0/2/3/4/auto` 的单跑与并发（`extra=2`）帧时，选定 B390 最优默认策略。
  2. **分段热点剖析**：编译独立版 `stage2.exe` / `stage2_small.exe`（已放开 `0xB080`），采集 B390 上 14 个网络分段的精确设备中位数耗时（对齐 B580 `GPU-REPORT.md` 口径），并结合 `metric_info_PTL.tsv` 识别前 5 大耗时与带宽热点。
  3. **Pacing 与同步对比**：系统对比 `event-slots` vs `event-shared` vs `late` 的帧时、p99 与内存占用；按需原型测试 `ZE_extension_external_semaphores` GPU-to-GPU 同步。
  4. **Front/Tail 与 Prepare/Recover 专项优化**：针对实测占比高的边界核/重采样着色器实施访存优化（如 Front→Tail 历史采样复用、`PrepareY/X` 线程块调优），每次改动均做 84 帧数值门禁复验。
- **验收门禁 (Exit Criteria)**：
  - 相对 Phase 2 AOT 基线，**720p 与 `1440p->720p` 整链中位数耗时显著降低（目标降幅 >= 12%–20%）**，并发 `extra=2` 下 p99 明显收窄且 `bypass=0`；
  - 数值门禁零退化（与 B580 金标 0 ULP 或 `max_half_ulp <= 1, PSNR > 55 dB, SSIM > 0.9999`）。

### Phase 4：Xe3 微架构深度内核优化（Day 9 – Day 11，按 Phase 3 剖面数据驱动）
- **核心任务**：
  1. 针对 Phase 3 排名前 5 的热点内核（预计为 `ViT` `Dense/DenseN16/VitQkv/VitAttn`、`SpatialDeep` `GroupedFfn/HeadAttention`、`C32/C64 ResidentBody`）：
     - 调优 12 Xe-core 工作组形状以消除尾波；
     - 对比 `grf_size<128>` vs Xe3 可变 GRF；
     - 调优 LPDDR5X `prefetch_weight_*` 预取距离；
     - 评估 Spatial 冷矩阵扩展 u8 无损压缩的可行性与收益。
  2. 仅保留**实测净收益 >= 2% 且 0 精度退化**的优化项，生成最终优化版 `ptl.zebin`。
- **验收门禁 (Exit Criteria)**：
  - 每项合入优化均附前后对照基准与 84 帧 ULP 证据；
  - Full & Small 全部 40 个核 0 spill，最终 `TestKit -Suite all` 全绿。

### Phase 5：实机游戏长稳验收、产品化封装与发布（Day 12 – Day 14）
- **核心任务**：
  1. **产品化收尾（D7）**：更新 `status.json` 字段、更新 `Launcher` 识别 B390 (`0xB080`) 并给出推荐预设（Small + 540p–720p）；更新 `make_dist.py` / `Make-ReleaseZip.ps1` 支持双架构（BMG + PTL）或 B390 专版打包。
  2. **实机 DX12 游戏压测**：在 B390 上选取 2 款典型 DX12 大作（如《赛博朋克 2077》、《巫师 3 次世代》或手头已装 DX12 游戏），分别测试 Small/Full × 540p/600p/720p，连续运行 >= 20,000 帧，监控：
     - `nr_stall.log`（要求 `bypass=0 / ring_full=0 / gpu_timeout=0`）；
     - 持续功耗/温度下是否出现热节流引发的 `fence_wait > 35 ms`；
     - 叠加 XeSS / XeFG 后的帧率、1% Low 与画质主观检视（无鬼影、无色块、无闪烁）。
  3. **封板归档**：生成 `SHA256SUMS.txt`、B390 专属 `02-VERIFIED-BASELINE-B390.md` 与 `GPU-REPORT-B390.md`，产出便携包与无权重发布包。
- **验收门禁 (Exit Criteria)**：
  - 实机游戏连续运行无崩溃、无卡死、无花屏，`nr_stall.log` 零异常记录；
  - 产出完整可复现的 `Intel-NR-DX12-v0.8.2-b390` 发布包及校验清单。

---

## 六、项目进度表与里程碑排期（共 14 个工作日）

### 6.1 里程碑与 WBS 进度表

| 阶段 | 任务编号 | 任务名称 | 预计工期 | 计划排期 | 依赖 | 关键交付物 / 验收标准 |
|---|---|---|---|---|---|---|
| **Phase 0**<br>环境与基线 | T0.1 | B390 硬件探针与 TestKit 离线自检 | 0.5 天 | Day 1 上午 | — | **已完成**：`probe` 0 fail、`offline` 100% PASS |
| | T0.2 | 安装 Intel oneAPI 2026.x 并确认 `ocloc` PTL 目标名 | 0.5 天 | Day 1 下午 | — | `icx-cl`/`clang-cl`/`ocloc` 可用，确认 `-device ptl` |
| **Phase 1**<br>快速点亮 | T1.1 | 修复源码缺陷 D1–D5（`open()` 3 参、放开 `0xB080`、支持 SPIR-V、修默认 Pacing、相对路径构建脚本） | 0.5 天 | Day 2 上午 | T0.2 | `nrvk_bridge.dll` (Full/Small) 零错编出 |
| | T1.2 | **里程碑 M1**：SPIR-V JIT 首帧点亮 + `TestKit -Suite all` 全量基线采集 | 0.5 天 | Day 2 下午 | T1.1 | 84 帧数值达标、6/6 生命周期 PASS、留存 B390 V0 性能基线 |
| **Phase 2**<br>AOT 封板 | T2.1 | 生成 `full/ptl.zebin` 与 `small/ptl.zebin` 并完成 40 核 ISA/spill 体检 | 1.0 天 | Day 3 | T1.2 | 40/40 核 0 spill / 0 scratch |
| | T2.2 | **里程碑 M2**：接入 `ptl.zebin` 原生加载 + 自动 `.spv` 回退 + AOT 全套回归 | 1.0 天 | Day 4 | T2.1 | 初始化 < 100 ms，AOT `TestKit -Suite all` 全绿 |
| **Phase 3**<br>UMA 带宽优化 | T3.1 | 接入 C32 Striping（D6）并在 600p/720p/900p/1080p 开展单跑+并发 A/B 调优 | 1.5 天 | Day 5–6 上午 | T2.2 | 确定 B390 最优 `C32_STRIPES` 默认值，C32 DRAM 减负验证 |
| | T3.2 | 编译 B390 版 `stage2` 分段 profiler，采集 14 段耗时与 PTL 硬件指标 | 0.5 天 | Day 6 下午 | T2.2 | 输出 B390 逐段热点排名表（Top-5 瓶颈定位） |
| | T3.3 | Pacing 模式（`event-slots` vs `event-shared` vs `late`）及 GPU 外部信号量原型评估 | 1.0 天 | Day 7 | T3.1 | 选定 B390 最优并发同步配置（低内存 + 最低 p99） |
| | T3.4 | **里程碑 M3**：Front/Tail 边界访存与 Prepare/Recover UMA 专项优化 | 1.0 天 | Day 8 | T3.2 | 整链中位耗时下降 >= 12%–20%，84 帧门禁全过 |
| **Phase 4**<br>Xe3 深度调优 | T4.1 | Top-5 热点核 12 Xe-core 波次对齐（Workgroup 形状微调）与可变 GRF 对比 | 1.5 天 | Day 9–10 上午 | T3.2 | 仅合入净收益 >= 2% 改动，无 spill |
| | T4.2 | LPDDR5X 预取深度调优 + Spatial 冷矩阵 u8 压缩可行性验证 | 1.0 天 | Day 10 下午–11 上午 | T4.1 | 实测带宽与 SBID% 改善报告 |
| | T4.3 | **里程碑 M4**：封板优化版 `ptl.zebin` 与 `nrvk_bridge.dll` 全量回归 | 0.5 天 | Day 11 下午 | T4.2 | 最终 `TestKit -Suite all` 全绿 + 性能对照总表 |
| **Phase 5**<br>游戏验收发布 | T5.1 | 产品化收尾（D7：`status.json`、Launcher B390 预设、多架构构建打包脚本） | 1.0 天 | Day 12 | T4.3 | 产出便携包与无权重发布包 |
| | T5.2 | DX12 实机游戏长稳压测（>= 20,000 帧）与 540p–720p 甜点档位画质/帧率标定 | 1.5 天 | Day 13–14 上午 | T5.1 | `nr_stall.log` 零记录，叠加 XeSS/XeFG 稳定流畅 |
| | T5.3 | **里程碑 M5**：文档归档、SHA-256 校验封板与正式交付 | 0.5 天 | Day 14 下午 | T5.2 | `B390-v0.8.2` 正式发布包 + 验收报告 |

### 6.2 阶段推进甘特图（Mermaid）

```mermaid
flowchart LR
    P0["Phase 0 (D1)\n环境搭建 & 探针基线\n[探针/离线已完成]"] --> P1["Phase 1 (D2)\n修 D1-D5 & SPIR-V JIT 点亮\n(M1)"]
    P1 --> P2["Phase 2 (D3-D4)\nPTL AOT 编包 & 40核0-spill体检\n(M2)"]
    P2 --> P3["Phase 3 (D5-D8)\nC32 Striping / Pacing / 边界核 UMA 优化\n(M3)"]
    P3 --> P4["Phase 4 (D9-D11)\nXe3 12-core / GRF / 预取深度调优\n(M4)"]
    P4 --> P5["Phase 5 (D12-D14)\n游戏 2万帧压测 & 产品化封板\n(M5)"]
```

---

## 七、风险评估与应急预案

| 风险项 | 概率 | 影响 | 触发信号 | 缓解与回退策略 |
|---|---|---|---|---|
| **R1：Xe3 IGC 编译个别 ESIMD 核出现寄存器 spill 或指令异常** | 中 | 高 | `ocloc` 日志出现 `spill > 0` 或某核输出出现大 ULP 偏移 | 1. 优先用 `stage2.exe` 逐 ordinal（193/95 步）二分定位异常核；<br>2. 对比 `grf_size<128>` 与自动 GRF，检查 `native.hpp` 中 `norm32` / `attention_exp` 的汇编是否被错误收缩；<br>3. 必要时对单核加 `#pragma unroll 1` 控寄存器压力。 |
| **R2：PTL AOT 目标名与驱动步进不匹配导致 `zeModuleCreate(NATIVE)` 失败** | 中 | 中 | `zeModuleCreate` 返回 `ZE_RESULT_ERROR_INVALID_NATIVE_BINARY` | 运行时内置 **`ptl.zebin` 失败自动降级至 `.spv` (`ZE_MODULE_FORMAT_IL_SPIRV`)** 兜底机制，同时通过驱动内 `igc` 版本与 `ocloc -device ptl`（或 `ptl-h`）校准目标参数。 |
| **R3：游戏中 UMA 内存带宽争抢或 SoC 热节流导致 `fence_wait > 35 ms` / `ring_full`** | 高 | 高 | `nr_stall.log` 出现记录或游戏帧率剧烈波动 | 1. 强制默认 Small 模型 + `IntelInputHeight = 540~600` 降采降低带宽峰值；<br>2. 启用 C32 Striping 砍半 C32 DRAM 流量；<br>3. 切换 `NR_V08_PACING=event-shared` 降低共享内存足迹并测试 4 槽输出环。 |
| **R4：双 `0xB080` DXGI 适配器（含虚拟显示器 `OrayIddDriver`）导致 LUID 选错** | 中 | 中 | `engine_open` 找不到匹配设备或 `CreateSharedHandle` 跨适配器失败 | 严格依据游戏 `ID3D12Device::GetAdapterLuid()` 与 Level Zero `ze_device_luid_ext_properties_t` 精确比对；测试期如遇虚拟屏干扰，验证主屏/副屏切换场景。 |
| **R5：Front/Tail 或权重压缩优化引入 > 1 ULP 精度漂移** | 中 | 中 | `frame_metrics_ulp.exe` 显示 `max_half_ulp > 1` 或 `PSNR <= 55 dB` | 严守 84 帧金标回归门禁，任何破坏数值契约的激进优化必须回退或做成显式可选实验开关（默认关闭）。 |

---

## 八、立即行动项（Next Steps）

1. **安装 Intel oneAPI 2026.x DPC++/C++ Compiler**（含 `icx-cl`、`clang-cl`、`ocloc` 与 SYCL 头文件）——这是当前唯一的外部依赖缺口。
2. 确认上述方案与排期后，可立即启动 **Phase 1（修复 D1–D5 源码缺陷 + 相对路径构建脚本 + SPIR-V JIT 点亮实测）**，当天即可在当前 B390 实机上跑出第一份完整 84 帧实测成绩单！
