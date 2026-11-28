# Intel NR Suite (Clean Local-Import Candidate)

[中文说明](#中文说明) | [English](#english)

---

## 中文说明

`Intel NR Suite` 是一套面向 Intel 平台（支持 NR / SR / FG）的集成与安装工具包源码仓库，包含 **OptiHost 外部承载宿主**、**OBS/WGC 捕获接入**、**AMD FidelityFX Optical Flow 运动估计引导模块**、**ReShade 跨 API Add-on 馈送器**、**图形化安装与兼容性管理器 (`Intel-NR-Manager.ps1`)** 以及 **洁净发布打包/校验脚本**。

### 洁净包与不重分发策略

本仓库与配套 Release ZIP **不包含任何第三方二进制文件、外部着色器或模型权重**，也不包含 NVIDIA NGX 专有头文件：
- 不含 `OptiScaler.dll`、`ReShade`、`XeSS` / `XeFG`、`DXVK`、`Vulkan Loader`、`OBS`、`MPC-HC` 等外部运行时；
- 不含 `nvngx_dlssnr.dll` 与模型权重（`nr-intel/full/assets/cold/` 与 `nr-intel/small/assets/cold/` 均为空）；
- 不含 `host/include/ngx/` 下的 NVIDIA NGX 专有 SDK 头文件。

所有外部依赖均通过本地管理器或安装脚本按需从用户本地文件导入缓存（参见发布包中的 `deps/README-DEPS.txt` 与 `deps/deps-sources.json`）。

### 支持路由概览

| 路由 | 适用场景 | 入口 / 热键 |
| --- | --- | --- |
| **Route 1 (`optiscaler`)** | 原生 x64 DirectX 12 游戏 | `Insert` 打开 OptiScaler 控制面板 |
| **Route 2 (`reshade` / `vulkan` / `dx9`)** | ReShade DX10/11/12 注入、Vulkan Layer、DX9 (经由 DXVK) 与**内置增强视频播放器** (MPC-HC + ReShade + OptiHost) | `Home` 打开 ReShade；`Insert`（播放器中亦支持 `Ctrl+Shift+F10`）打开 OptiScaler 控制面板 |
| **Route 3 (`capture`)** | 外部窗口 1:1 捕获通道（专用便携 OBS Bridge 或 Windows Graphics Capture） | 通过 `OptiHostLauncher.exe` 或 `--hwnd` / `--title` 指定目标窗口 |
| **卸载与日志 (`remove` / `logs`)** | 基于安装清单 (`F/D/B/L`) 安全回滚还原备份，或在本地收集诊断 ZIP | `Install-IntelNR.ps1 -Route remove` / `-Route logs` |

### 仓库结构

- `host/`：OptiHost 宿主进程与 OptiHostLauncher 窗口选择器（GPL v3，源自 MK-JH `OptiCaptureHost`）。
- `capture/`：OBS 专用桥接与 WGC 捕获节奏、重复帧检测模块。
- `guidance/`：缺省运动矢量时的 AMD FidelityFX Optical Flow 运动/场景切换引导模块。
- `reshade/`：DX9/DX10/DX11/DX12/Vulkan 跨 API ReShade Add-on 馈送器及 VSR 策略辅助逻辑。
- `package/`：图形管理器 (`Intel-NR-Manager.ps1`)、游戏与播放器扫描器 (`Game-Scanner.ps1`)、CLI 安装/路由/依赖导入脚本及洁净包构建与安装冒烟测试脚本。
- `verification/`：洁净发布包校验脚本 (`Test-IntelNRSuiteRelease.ps1`) 与校验回执 (`release-receipt.json`)。

### 构建说明

本仓库源码针对 Windows x64/x86 工具链编写，构建 `OptiHost.exe` / `OptiHostLauncher.exe` 与 `intel_nr_overlay.addon64/32` 需本地具备：
1. **Visual Studio 2022 / Build Tools**（MSVC C++ x86/x64）与 **Windows 10/11 SDK**（含 `fxc.exe`、`dumpbin.exe`）。
2. **自行获取并放置外部头文件与对象**：
   - NVIDIA NGX SDK 头文件放置于 `host/include/ngx/`（构建时由 `host/build.ps1` 引用，未包含在本仓库中）；
   - AMD FidelityFX SDK v2.3.0 头文件及预编译 Optical Flow `.obj` 对象放置于 `build-deps/ffx-sdk-v2.3.0/` 与 `build-deps/optical-flow-objects/`（详见 [guidance/README.md](guidance/README.md) 与 `guidance/check-cpu.ps1`）；
   - ReShade SDK 头文件、Vulkan 头文件、Dear ImGui 与 MinHook 源码，构建 `reshade/build.ps1` 时可通过 `-ReShadeInclude`、`-VulkanInclude`、`-MinHookRoot` 参数指定路径。

> **说明**：完整 Release ZIP 中的基础预编译运行时组件（`runtime/nrvk_bridge.dll`、`nr-intel/*/bmg.zebin`、`tools/intel_nr_extract.exe`）随对应集成基线以无权重形式封存提供，不由本精简源码树单独编译生成；本候选项定位为集成分发候选，实际 GPU/游戏/播放器运行兼容性仍以本地实机验证为准。

---

## English

`Intel NR Suite` is a clean local-import integration and management toolkit for Intel NR, super resolution, and frame generation workflows, combining **OptiHost**, **OBS/WGC capture pacing**, **AMD FidelityFX Optical Flow frame guidance**, a **cross-API ReShade add-on feeder**, a **WPF graphical game/player manager (`Intel-NR-Manager.ps1`)**, and **clean release packaging & audit scripts**.

### Clean Distribution Policy

This repository and its companion release archive **do not redistribute third-party binaries, external shaders, model weights, or NVIDIA NGX proprietary headers**:
- External runtimes (`OptiScaler.dll`, `ReShade`, `XeSS` / `XeFG`, `DXVK`, `Vulkan Loader`, portable `OBS`, `MPC-HC`) must be imported locally by the user via the manager UI or `Install-IntelNR.ps1` (see `deps/README-DEPS.txt` and `deps/deps-sources.json` in the release package).
- Both `nr-intel/full/assets/cold/` and `nr-intel/small/assets/cold/` remain empty; offline weights are imported locally when needed.
- `host/include/ngx/` is excluded from this repository and must be supplied locally at build time.

### Routes

- **Route 1 (`optiscaler`)**: Native x64 DX12 setup (`Insert` opens the OptiScaler menu).
- **Route 2 (`reshade` / `vulkan` / `dx9`)**: ReShade DX10/11/12, Vulkan layer, DX9 via DXVK, plus the built-in enhanced video player (MPC-HC + ReShade + OptiHost; `Insert` or `Ctrl+Shift+F10` opens OptiScaler).
- **Route 3 (`capture`)**: Dedicated 1:1 external window capture host (`OptiHostLauncher.exe` or `--hwnd` / `--title`, portable OBS bridge or WGC).
- **Uninstall & Diagnostics (`remove` / `logs`)**: Manifest-tracked rollback (`F/D/B/L`) and local diagnostic archive export.

### Build Prerequisites

Building the native host, guidance, capture, and ReShade add-on modules requires:
- **Visual Studio 2022 / Build Tools** (MSVC x64/x86) and **Windows 10/11 SDK**.
- Locally supplied external SDKs (not committed to this repository): NVIDIA NGX headers under `host/include/ngx/`, AMD FidelityFX SDK v2.3.0 & Optical Flow `.obj` files under `build-deps/` (see [guidance/README.md](guidance/README.md)), plus ReShade SDK / Vulkan headers / ImGui / MinHook passed to `reshade/build.ps1`.

## License & Third-Party Notices

- Project host and integration scripts are distributed under the **GNU General Public License v3.0** ([LICENSE](LICENSE)).
- Third-party attributions and license texts are documented in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt) and [host/NOTICE.md](host/NOTICE.md).
