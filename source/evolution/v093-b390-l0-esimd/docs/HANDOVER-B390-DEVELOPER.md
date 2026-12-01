# Intel NR Suite — Arc B390 (PTL / Xe3) 开发者完整交接文档

- **交接基线版本**：`v0.9.1-suite`（GitHub Tag: `v0.9.1-suite`，Commit `7202a8c`）+ 本地最新 `intel_nr_presenter` 录屏修复（`WDA_NONE` 默认允许录屏 + 面板可选 `ExcludeFromCapture`）
- **生成日期**：2026-12-01
- **适用对象**：负责 **Intel Arc B390（Panther Lake / Xe3，`PCI\VEN_8086&DEV_B0xx`）** 真机调试、问题修复与性能验证的开发者
- **基线红线**：主线冻结的 **Arc B 系列（BMG / Xe2，`0xE2xx`）** 路径必须保持零回归；B390 专属二进制与内核必须继续隔离在 `nr-intel/b390/{full,small}/`，禁止覆盖 BMG 默认资产。

---

## 1. 项目当前整体架构与版本演进

自 `v0.9.0-suite` 起，套件已完成**双主线架构收口**：

```text
                       ┌─────────────────────────────────────────────┐
                       │     Intel-NR-Manager (WPF 图形管理器)        │
                       │  Game-Scanner / Install-Routes / Diagnostics │
                       └──────────────┬──────────────────┬───────────┘
                                      │                  │
         ┌────────────────────────────▼───┐    ┌─────────▼──────────────────────────────────┐
         │  Route 1: 原生 DX12 游戏        │    │  统一 DX12 Presenter 管线                   │
         │  (OptiScaler.dll 代理注入)       │    │  (host/intel_nr_presenter.exe)              │
         │  - 赛博朋克 2077 / 燕云十六声等  │    │  承接以下全部路线：                         │
         │  - 游戏内按 Insert 调参          │    │  1) RE 引擎原生喂帧 (re-engine-presenter)    │
         │  - IntelBackend -> nrvk_bridge  │    │  2) ReShade DX10/11/12 / Vulkan / DX9(DXVK) │
         │  - SR: FSR4 XMX / XeSS 2        │    │  3) 外部捕获 (WGC / 便携 OBS 桥)            │
         │  - FG: XeFG 2x/3x/4x + XeLL     │    │  4) 内置 MPC-HC 实时视频增强播放器           │
         └────────────────────────────────┘    │  内部三段式管线：                           │
                                               │  Stage 1: nrvk_bridge.dll (Level Zero ESIMD)│
                                               │  Stage 2: Intel VSR / XeSS 2 / FSR4 XMX    │
                                               │  Stage 3: XeFG 2x/3x/4x + XeLL + 双光流     │
                                               │           (AMD Optical Flow / vort_Motion)  │
                                               └────────────────────────────────────────────┘
```

### 近期关键版本变更（B390 开发者必知）
1. **`v0.9.0-suite`（统一 DX12 Presenter 大版本）**：
   - 将所有非原生超分游戏与视频播放器统一到自建 `intel_nr_presenter.exe`（原 `OptiHost.exe` 退居实验/旧版折叠项）；
   - 新增 RE 引擎 2-in-flight 有界背压 + `PresenterAck()` 实际序号确认、双光流热切换（默认 AMD 光流）、管理器左侧「控制」保底页，以及 `intel_nr_presenter.cpp` 为 `manifestDir` 自动添加 `\\?\` 扩展路径前缀（修复 >260 字符权重加载失败）。
2. **`v0.9.1-suite`（静态 CRT `/MT` 根治崩溃 + 燕云修复）**：
   - **全部 4 份 `nrvk_bridge.dll`（BMG Full/Small + B390 Full/Small）统一改为 `/MT` 静态链接**（移除 `MSVCP140.dll` / `VCRUNTIME140.dll` / `VCRUNTIME140_1.dll` 动态依赖），根治微软 VS 2022 14.40+ `constexpr std::mutex` 在游戏自带旧版 `msvcp140.dll`（如 `< 14.40`）或旧系统 VC++ 运行库下的首帧 `0xC0000005` 崩溃；
   - `config/game-compat.json` 将 `yysls.exe` / `wwm.exe` 改为 `dxgi_spoofing: "true"`；
   - 新增可选本地依赖 `fakenvapi`（`fakenvapi.dll` + `fakenvapi.ini`）。
3. **本源码包内已包含的最新未发版修复（`suite/presenter/src/`）**：
   - `intel_nr_presenter.cpp` + `overlay_panel.h`：全路线默认设置 `SetWindowDisplayAffinity(hwnd, WDA_NONE)` 解除防录屏，并在面板新增可选「防录屏/防抓屏套娃 (`ExcludeFromCapture`)」复选框（默认 `0`）。

---

## 2. B390 (`0x8086:0xB0xx`) 在主套件中的完整接入与隔离路由清单

### 2.1 包内物理隔离目录布局
发行包 `Intel-NR-Suite.zip` 内 B390 与 BMG 共享 `manifest/` 与用户离线提取的 `assets/cold/` 权重（8 个 manifest 元数据逐字节一致），仅内核与桥接 DLL 物理隔离：

| 包内路径 | 归属 | 说明 |
| --- | --- | --- |
| `runtime/nrvk_bridge.dll` | BMG Full | 冻结默认路径（`/MT`） |
| `nr-intel/small/nrvk_bridge.dll` | BMG Small | 冻结默认路径（`/MT`） |
| `nr-intel/{full,small}/bmg.zebin` | BMG 内核 | 冻结默认路径 |
| `nr-intel/{full,small}/manifest/*` | **BMG / B390 共享** | 8 个元数据文件逐字节通用 |
| `nr-intel/{full,small}/assets/cold/` | **BMG / B390 共享** | 用户本地 `intel_nr_extract.exe` 提取写入 |
| `nr-intel/b390/full/nrvk_bridge.dll` | **B390 隔离 Full** | `v0.9.3` 源码 `/MT` 重编 |
| `nr-intel/b390/full/ptl.zebin` | **B390 隔离 Full** | 原样保留 `v0.9.3` PTL AOT 镜像 |
| `nr-intel/b390/full/kernels.spv` | **B390 隔离 Full** | 原样保留 `v0.9.3` SPIR-V 回退镜像 |
| `nr-intel/b390/small/nrvk_bridge.dll` | **B390 隔离 Small** | `v0.9.3` 源码 `/MT` 重编 |
| `nr-intel/b390/small/ptl.zebin` | **B390 隔离 Small** | 原样保留 `v0.9.3` PTL AOT 镜像 |
| `nr-intel/b390/small/kernels.spv` | **B390 隔离 Small** | 原样保留 `v0.9.3` SPIR-V 回退镜像 |

### 2.2 硬件探测与路由决策代码位置
1. **探测函数**：`suite/package/source/Game-Scanner.ps1` `Resolve-NrBackendProfile`（L1158–1183）
   - 枚举 `Win32_VideoController` 中 `ConfigManagerErrorCode -eq 0` 且 `PNPDeviceID -match '^PCI\\VEN_8086&DEV_'` 的 Intel 显卡；
   - 匹配正则：`^PCI\\VEN_8086&DEV_B0[0-9A-F]{2}(?:&|$)`（覆盖整个 Panther Lake `0xB0xx` 家族）；
   - **重要边界**：如果机器上同时存在 `DEV_B0xx` 和**其他非 `B0xx` Intel PCI GPU**（例如笔记本接了 BMG eGPU），`auto` 模式会回退 `'default'`；此时需在管理器下拉框或 CLI 显式指定 `-NrBackend b390`。
   - 若包内 `nr-intel/b390/{full,small}/{ptl.zebin,nrvk_bridge.dll}` 任意缺失，自动回退 `'default'`。
2. **4 处部署点精确位置**：
   - **Route 1 (`optiscaler`) 与旧版路线**：`suite/package/source/Install-Routes.ps1` `Put-ProcessingRuntime`（当 `$resolvedNrBackend -eq 'b390'` 时，将 `nr-intel/b390/full/nrvk_bridge.dll` 部署到目标根 `nrvk_bridge.dll` 与 `nr-intel/full/nrvk_bridge.dll`，将 `ptl.zebin` + `kernels.spv` + `nrvk_bridge.dll` 部署到 `nr-intel/{full,small}/`，**不部署 `bmg.zebin`**）；
   - **统一 DX12 Presenter 路线（RE / ReShade / Vulkan / DX9）**：`suite/package/source/Install-Routes.ps1` `Put-NativePresenterRuntime`（L535–566），执行同样 B390 映射；
   - **外部捕获运行时（`capture-runtime/`）**：`suite/package/source/Intel-NR-Manager.ps1`（L2339–2360），按 `$Backend -eq 'b390'` 同步 `ptl.zebin` / `kernels.spv` / `nrvk_bridge.dll` 并清理非激活 `bmg.zebin`；
   - **安装状态记录**：目标目录 `intel-nr-install.json` 中写入 `"nr_backend": "b390"`（或 `"default"`）。
3. **运行时加载链**：
   - **OptiScaler 侧**：检查根目录 `<target>\nrvk_bridge.dll`，优先加载 `<target>\nr-intel\{full|small}\nrvk_bridge.dll`（缺失则退回根目录），传入 `manifest_dir = <target>\nr-intel\{full|small}\manifest`。
   - **Presenter 侧**（`suite/presenter/src/intel_nr_presenter.cpp` L2505–2573）：优先 `LoadLibraryExW(exeDir / "nr-intel" / {full|small} / "nrvk_bridge.dll")`，缺失则退回 `exeDir / "nrvk_bridge.dll"`，随后对 `manifest` 目录自动加 `\\?\` 前缀并调用 `NRVK_AttachToBridge`。
   - **Bridge 侧**（`b390-sourcekit/bridge-v081/engine.cpp` L104–166）：
     - `family = gpu.device_id() & 0xff00u`；`0xB000` 判定 `is_ptl = true`；
     - 优先加载 `root / "ptl.zebin"`（`ZE_MODULE_FORMAT_NATIVE`），失败自动回退 `root / "kernels.spv"`（`ZE_MODULE_FORMAT_IL_SPIRV`）；
     - `is_ptl` 下默认开启 `in_order = true`（`ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY | ZE_COMMAND_LIST_FLAG_IN_ORDER`）。

---

## 3. `v0.9.1-suite` 对 B390 二进制的精确改动与实测边界（关键！）

### 3.1 改了什么、没改什么
- **改动**：在 `v0.9.1-suite` 中，因发现游戏目录自带旧版 `msvcp140.dll`（`< 14.40`）会导致 `/MD` 编译的 `nrvk_bridge.dll` 在首个 `std::mutex` 锁上立刻空指针崩溃 `0xC0000005`，我们将 B390 的 `full` 和 `small` 两个 `nrvk_bridge.dll` 基于 `Intel-NR-v0.9.3-B390-SourceKit\bridge-v081\` 原样源码改为 **`/MT` 静态 CRT 重编**（使用本机 `Intel oneAPI 2026.1 clang-cl.exe` + `MSVC 14.44 cl.exe/link.exe` + `Windows SDK 10.0.26100.0`）。
- **未改动**：
  - `ptl.zebin`（Full / Small）**100% 逐字节原样保留**；
  - `kernels.spv`（Full / Small）**100% 逐字节原样保留**；
  - `b390-sourcekit` 内部 C++/ESIMD 源码 **0 行修改**。
- **诚实声明实测边界**：
  - BMG `/MT` 已在 Arc B580 真机（《燕云十六声》DX12，13,986 帧 `bypass=0, status=0`）完整实测通过；
  - **B390 `/MT` 因我方无 B390 硬件，仅完成了 `dumpbin /dependents /exports` 静态校验（零 `MSVCP`/`VCRUNTIME` 依赖 + 5 个导出符号完全对齐），未在 B390 真机上跑过！**

### 3.2 新旧 B390 二进制 SHA256 对照表（用于快速 A/B 定位）

| 文件 | `v0.9.0-suite`（原版 `v0.9.3` `/MD`） | `v0.9.1-suite`（静态 CRT `/MT` 重编） |
| --- | --- | --- |
| `nr-intel/b390/full/nrvk_bridge.dll` | `657,408 B` / `b602d5709b55a20507040e3e77d33501a486fc04a812103647d52c2e04c08c3f` | `946,688 B` / `a11400444df50a79e992654128088a102e2850c503691bf367833514fd428196` |
| `nr-intel/b390/small/nrvk_bridge.dll` | `681,472 B` / `1c09ffbe26517f99ea6754332020c3e1db6d06fcabbec430d181d89393bef8b8` | `977,920 B` / `d4770dcb63dd6822c106c362f1b2902424ece58de4a08132efd70e0802e7fdd3` |
| `nr-intel/b390/full/ptl.zebin` | `2,899,904 B` / `36ad58bcde711bd7e5dd0b8dcc77cd3568dd1067eabbe6d1a7d52dd47cce6b51` | **未变（完全相同）** |
| `nr-intel/b390/small/ptl.zebin` | `2,735,864 B` / `263895e111183377994f7e283e3eb0ae0b849c95cb96be79c0c3c0e0064fe2eb` | **未变（完全相同）** |
| `nr-intel/b390/full/kernels.spv` | `1,255,836 B` / `66f7d7e7326bec0b4aa291bff75a6b2862a6747a9caedf6f9b844e4edf24114c` | **未变（完全相同）** |
| `nr-intel/b390/small/kernels.spv` | `1,134,460 B` / `fb75006151dcc5324e6d649a897238edfb007d4adaa404a5d45a418a6b8f0de9` | **未变（完全相同）** |

> **关键编译细节提示**：`v0.9.1` 重编 B390 `/MT` 时，`clang-cl` 对 `engine.cpp` 打出了一条 `#pragma message` 提示（SYCL 头文件例行提示 `/MD`，但 `engine.cpp` 实际不链接 `sycl.dll`），链接阶段排除了 `libmmt.lib` / `svml_dispmt.lib` / `libircmt.lib`。如果 B390 真机在 `v0.9.1` 出现异常而 `v0.9.0` 正常，**第一时间做 `/MT` vs 原版 `/MD` A/B 测试**（或用 `/MD /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` 对照验证！）。

---

## 4. B390 真机问题快速排查 SOP（按优先级）

### 第 1 步：采集完整现场诊断包
- 在 `Intel-NR-Manager` 点击导出诊断，或直接运行 `Export-AiDiagnostics.ps1 -Target "<游戏exe路径>"`。
- 重点核对 4 份文件：
  1. `<目标目录>\intel-nr-install.json`：确认 `"nr_backend": "b390"`；
  2. `<目标目录>\nr-intel\full\`：确认存在 `ptl.zebin`、`kernels.spv`、`nrvk_bridge.dll`、`manifest\*`、`assets\cold\*.bin`（Full 应为 150 个 `.bin`，Small 为 146 个 `.bin`），且**不存在残留 `bmg.zebin`**；
  3. `%TEMP%\IntelNR\native_status_<pid>.json`（或 `<目标目录>\nr-intel\status.json`）：检查 `init_state`、`last_status`、`processed_count`、`profile`（应为 `"level-zero-ptl"`）、`gpu_ms`、`first_wait_failure`；
  4. Route 1 看 `<目标目录>\OptiScaler.log`；Presenter 路线看 `<目标目录>\Intel-NR-Suite\intel_nr_overlay.log`（或 `capture-runtime\intel_nr_overlay.log`）。

### 第 2 步：核对 PCI Device ID 与多卡适配
- 运行：
  ```powershell
  Get-CimInstance Win32_VideoController | Select-Object Name, PNPDeviceID, ConfigManagerErrorCode, DriverVersion
  ```
- **检查点 A（路由误判）**：确认 `PNPDeviceID` 是否匹配 `PCI\VEN_8086&DEV_B0xx`。如果机器同时插了另一块 Intel PCI 显卡，`Resolve-NrBackendProfile` 默认会退回 `default`（BMG），需手动选 `b390` 或修改 `Game-Scanner.ps1` L1181 逻辑。
- **检查点 B（Presenter 选卡）**：`suite/presenter/src/intel_nr_presenter.cpp` L2005 当前遍历 DXGI 适配器并选中**第一个 `VendorId == 0x8086` 适配器**。如果 B390 平台为多 Intel GPU 环境，需确认 DXGI 与 Level Zero (`zeDeviceGet`) 选到同一块设备（核对日志 `Selected adapter vendor=0x8086 device=0x...` 与 `[nrvk-l0] device_id=0x...`）。

### 第 3 步：A/B 二分 `/MT` 重编 vs 原版 `v0.9.3` `/MD`
- 若怀疑是 `v0.9.1` `/MT` 重编引起：
  1. 将目标目录下的 `nrvk_bridge.dll` 与 `nr-intel\{full,small}\nrvk_bridge.dll` 临时替换为 `v0.9.0-suite`（原版 `v0.9.3` `/MD`）对比；
  2. 如果原版 `/MD` 正常而 `/MT` 异常，改用 `cl /MD /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR`（保留 `/MD` 但修复旧版 `msvcp140.dll` 的 `_Mtx_init_in_situ` ABI 崩溃）验证，并在 `dumpbin /imports` 确认同时包含 `_Mtx_lock` 与 `_Mtx_init_in_situ`。

### 第 4 步：内核镜像与 Level Zero 调度开关二分（`v0.9.3` 内置环境变量）
按顺序逐项设置环境变量重启目标进程定位：

| 环境变量 | 排查目标 | 说明 |
| --- | --- | --- |
| `NR_V08_FORCE_SPIRV=1` | `ptl.zebin` AOT 与当前驱动/步进不兼容 | 强制优先 JIT 加载 `kernels.spv`（驱动 `< 32.0.101.9175` 或不同 PTL stepping 时重点测） |
| `NR_V08_GPU_SYNC=0` | 跨 API D3D12↔L0 外部信号量竞态 / 死锁 | 退回 `CPU Event + EventSlots` 稳定路径 |
| `NR_V08_L0_IMM=0` | Immediate CommandList (`IN_ORDER`) WDDM Hang / 掉帧 | 退回常规 `zeCommandQueueExecuteCommandLists` |
| `NR_V08_IN_ORDER=0` | `ZE_COMMAND_LIST_FLAG_IN_ORDER` 屏障省略异常 | 恢复显式屏障（排查画面撕裂/花屏/挂起） |
| `NR_V08_L0_RESIDENT=0` | `zeContextMakeMemoryResident` UMA 内存压力 | 排查集成显存 UMA 下内存驻留异常 |
| `NR_V08_L0_COMPRESS=0` | CCS 压缩挂起 | 默认已为 `0`，确保未被外部环境变量覆盖 |
| `NR_V08_KERNEL_IMAGE=<path>` | 显式指定测试内核 | 单步测试新编 `ptl.zebin` / `kernels.spv` |

### 第 5 步：Presenter 统一管线特有排查点（若问题仅在非 Route 1 路线出现）
1. **长路径 `\\?\` 兼容性**：`intel_nr_presenter.cpp` L2536–2538 会自动为传给 `NRVK_AttachToBridge` 的 `manifestDir` 加 `\\?\` 前缀。排查 `b390-sourcekit/bridge-v081/processor.cpp` 中 `select_foveated` / `select_ini_or_env_flag` / `verify_model` 在长路径或含中文路径下是否有打开失败（`rc != 0`）。
2. **Stage 2 超分（FSR 4 XMX / XeSS 2 / Intel VSR）**：
   - 检查 `intel_nr_overlay.log` 中 `upscaler_fsr.cpp`、`upscaler_xess.cpp`、`upscaler_vsr.cpp` 初始化日志；
   - 注意确认 `amd_fidelityfx_upscaler_dx12.dll`（FSR 4 XMX）在 Xe3 / PTL 上的着色器/WMMA 兼容性；若 FSR4 异常，可先切 `XeSS 2` 或 `Intel VSR` 隔离验证 Stage 1 NR 本身是否正常。
3. **Stage 3 帧生成（XeFG 2×/3×/4× + 双光流）**：
   - 检查 `amd_guidance.cpp`（AMD Optical Flow）与 `XeFG` 初始化日志；若 AMD 光流在 B390 驱动上有异常，可在面板热切至 ReShade `vort_Motion.fx` 光流对比。
4. **录屏与窗口可见性**：
   - 本源码包内的 `suite/presenter/src/intel_nr_presenter.cpp` 已将默认显示亲和度改为 `WDA_NONE`（解决之前非 RE 路线录屏隐身/黑屏问题）。

---

## 5. 本交接包目录结构与一键从源码编译指南

```text
B390-Developer-Handover-v0.9.1/
├── HANDOVER-B390-DEVELOPER.md               # 本文档（总交接手册）
├── docs/
│   ├── 01-B390-ISOLATED-ROUTING-DESIGN.md   # B390 隔离路由设计、ABI/导入表审计报告
│   ├── 02-B390-LOSSLESS-DIFF-AND-BMG-TESTPLAN.md  # v0.9.3 vs v0.8.1 逐函数 Diff 审计
│   └── RELEASE-NOTES-v0.9.1.md              # v0.9.1-suite 发布说明
├── b390-sourcekit/                          # 完整 Intel-NR-v0.9.3-B390-SourceKit 源码
│   ├── bridge-v081/                         # engine.cpp, processor.cpp, generated/, compiled-shaders/
│   │   ├── build-engine.cmd                 # 原版 /MD 构建 engine.obj
│   │   ├── build-bridge.cmd                 # 原版 /MD 构建 nrvk_bridge.dll
│   │   └── build-b390-mt-template.cmd       # 本次 /MT 静态 CRT 构建参考脚本（相对路径，无硬编码）
│   ├── esimd-kernels/                       # ESIMD 内核源码 (full/small/common)
│   ├── extractor-v081/                      # 权重离线提取器源码
│   ├── manifests/                           # 模型元数据清单
│   ├── optiscaler-overlay-v081/             # OptiScaler IntelBackend 覆盖源码
│   └── scripts/                             # AOT 重编与 B390 测试脚本
└── suite/                                   # 主套件全套源码（同步至 v0.9.1 + WDA_NONE 录屏修复）
    ├── presenter/                           # intel_nr_presenter.exe 源码 (build.ps1 + src/)
    ├── reshade/                             # intel_nr_overlay.addon64/32 源码 (build.ps1 + src/ + templates/)
    ├── guidance/                            # AMD 光流引导模块源码 (src/amd_guidance.cpp)
    ├── capture/                             # WGC + OBS 外部捕获库源码 (build.ps1 + src/ + include/)
    ├── host/                                # 旧版 OptiHost / OptiHostLauncher 源码 (src/ + include/)
    ├── package/                             # Build-IntelNRSuite.ps1, Test-Installer.ps1, source/*.ps1 & config/
    └── verification/                        # Test-IntelNRSuiteRelease.ps1 发布门禁脚本
```

### 5.1 推荐工具链环境
- **Visual Studio 2022 Build Tools**（MSVC x64 14.4x）+ **Windows 10/11 SDK**（`10.0.26100.0`）
- **Intel oneAPI Base / DPC++ Toolkit**（`2026.1` 或 `2025.x`，提供 `clang-cl.exe` 与 SYCL/ESIMD 头文件，仅构建 `b390-sourcekit` 需要）
- **Vulkan SDK**（提供 `vulkan/vulkan.h`，仅构建 `engine.cpp` 与 `reshade` 需要）

### 5.2 各模块编译方式
1. **编译 B390 `nrvk_bridge.dll`（Full / Small）**：
   - 静态 CRT `/MT` 版（推荐，免受游戏目录旧 `msvcp140.dll` 影响）：
     ```cmd
     cd b390-sourcekit\bridge-v081
     build-b390-mt-template.cmd full
     build-b390-mt-template.cmd small
     ```
   - 如需原版 `/MD` A/B 对比（或加 `/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR`）：
     ```cmd
     cd b390-sourcekit\bridge-v081
     build-engine.cmd full && build-bridge.cmd full
     build-engine.cmd small && build-bridge.cmd small
     ```
   - 重编 AOT 内核（`ptl.zebin` / `kernels.spv`）：参见 `b390-sourcekit\scripts\Rebuild-AOT-Model.ps1`。
2. **编译 `intel_nr_presenter.exe`**（已含 `WDA_NONE` 录屏修复）：
   - 需先具备 `suite/capture/build/capture.lib`（运行 `suite/capture/build.ps1`）、`ImGui` 源码、FidelityFX SDK 头文件与预编 Optical Flow `.obj`、以及 XeSS/OptiScaler 头文件（具体 include 路径见 `suite/presenter/build.ps1` L24–40，按本地路径调整即可）。
3. **测试安装器与 B390 路由**：
   - `suite/package/source/Install-IntelNR.ps1 -Target <game.exe> -Route optiscaler -NrBackend b390`
   - 完整发版包请直接从 GitHub Release 下载 `v0.9.1-suite` 的 `Intel-NR-Suite.zip`（本源码交接包不含任何预编译二进制或第三方权重）。

---

## 6. 回传主线合并的交付规范

当 B390 问题在真机定位并修复后，请按以下清单回传，以便我方零风险合入主套件：

1. **产物清单**：
   - 更新后的 `nr-intel/b390/{full,small}/{nrvk_bridge.dll, ptl.zebin, kernels.spv}`（如仅改 bridge 或仅改内核，注明未变项）；
   - 如改动了 `suite/` 下公共脚本或 `presenter/src/`，提供 `git diff` / 改动文件清单及原因说明；
   - 附带 `SHA256SUMS.txt`。
2. **必须通过的静态检查**：
   - `dumpbin /exports nrvk_bridge.dll`：保持 5 个标准 C 导出符号（`NRVK_AttachToBridge`、`NRVK_ComponentSelfTest`、`NRVK_DiagSetState`、`NRVK_PreparedGpuOrderedV1`、`NRVK_Shutdown`）；
   - `dumpbin /dependents nrvk_bridge.dll`：若用 `/MT`，确认无 `MSVCP140.dll` / `VCRUNTIME140.dll`；若用 `/MD`，必须定义 `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` 并用 `dumpbin /imports` 确认包含 `_Mtx_init_in_situ`；
   - 所有新增/修改的 `.ps1`/`.ini` 不得包含硬编码盘符路径或固定显卡型号字面量。
3. **真机验收收据**：
   - B390 硬件型号 + 完整 `PNPDeviceID` + Intel 驱动版本；
   - 至少 1 份 `native_status_<pid>.json`（含 `profile: "level-zero-ptl"`、`last_status: 0`、`processed_count > 0`、`gpu_ms`）及对应 `OptiScaler.log` / `intel_nr_overlay.log` 关键片段。
