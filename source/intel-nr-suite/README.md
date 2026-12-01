# Intel NR Suite (Clean Local-Import Candidate — `v0.9.0-suite`)

[中文说明](#中文说明) | [English](#english)

---

## 中文说明

`Intel NR Suite` 是一套面向 Intel 平台（支持 NR / SR / FG）的集成与安装工具包源码目录，包含 **统一原生 DX12 Presenter (`presenter/`)**、**AMD FidelityFX Optical Flow 运动估计引导 (`guidance/`)**、**OBS/WGC 捕获接入 (`capture/`)**、**ReShade 跨 API / RE 引擎 Add-on 馈送器 (`reshade/`)**、**传统兼容宿主 (`host/OptiHost`)**、**图形化安装与保底控制管理器 (`package/source/Intel-NR-Manager.ps1`)** 以及 **洁净发布打包/校验脚本 (`package/` & `verification/`)**。

### 洁净包与不重分发策略

本目录与配套 Release ZIP **不包含任何第三方二进制文件、外部着色器或模型权重**，也不包含 NVIDIA NGX 专有头文件：
- 不含 `OptiScaler.dll`、`ReShade`、`XeSS` / `XeFG`、`FSR4`、`DXVK`、`Vulkan Loader`、`OBS`、`MPC-HC`、`REFramework` 等外部运行时；
- 不含 `nvngx_dlssnr.dll` 与模型权重（`nr-intel/full/assets/cold/` 与 `nr-intel/small/assets/cold/` 均为空）；
- 不含 `host/include/ngx/` 与 `presenter/third_party/` 下的第三方 SDK / ImGui 源码。

所有外部依赖均通过本地管理器或安装脚本按需从用户本地文件导入缓存（参见发布包中的 `deps/README-DEPS.txt` 与 `deps/deps-sources.json`）。

### 支持路由概览

| 路由 | 适用场景 | 入口 / 热键 |
| --- | --- | --- |
| **原生 DX12 (`optiscaler`)** | 原生 x64 DirectX 12 游戏（三层代理 DLL 选择） | `Insert` 打开 OptiScaler 控制面板 |
| **RE 引擎原生 (`re-engine-presenter` / `re-engine-reshade`)** | Capcom RE 引擎游戏（RE2/RE3/RE4/RE7/RE8/DMC5，原生颜色/深度/MV/抖动直连 Presenter） | `Ctrl+Insert` 打开 Presenter 面板（或在启动器「控制」页远程呼出） |
| **统一 DX12 跨 API (`reshade` / `vulkan` / `dx9`)** | DX10/11/12 ReShade、Vulkan Layer、DX9 (DXVK) 与**内置增强视频播放器**（MPC-HC + `intel_nr_presenter.exe`，默认 AMD 光流，支持与 ReShade `vort_Motion.fx` 零重启热切） | `Insert` 打开 Presenter 面板、`Home` 打开 ReShade |
| **外部捕获 (`capture`)** | 外部窗口 1:1 捕获通道（WGC 或便携 OBS Bridge，统一走 `intel_nr_presenter.exe`） | 管理器「捕获」页与「控制」页 |
| **实验 / 旧版 (`re-engine` / `*-legacy`)** | 折叠于管理器右下角「实验 / 旧版选项」，保留旧 `OptiHost` 兼容路径 | 按需勾选展开 |
| **卸载与日志 (`remove` / `logs`)** | 基于 `F/D/B/L` 安装清单安全回滚还原备份，或在本地导出诊断 ZIP / AI 排障单 | `Install-IntelNR.ps1 -Route remove` / `-Route logs` |

### 目录结构

- `presenter/`：统一原生 DX12 Presenter（`intel_nr_presenter.exe`），集成 Intel NR、Intel VSR / XeSS 2 / FSR4 XMX、XeFG 2×/3×/4×、XeLL、统一 ImGui 控制面板、WGC/OBS 捕获、热键管理与启动器 INI 热重载。
- `reshade/`：DX9/DX10/DX11/DX12/Vulkan 跨 API ReShade Add-on 馈送器、RE 引擎原生喂帧与双光流技术联动逻辑。
- `guidance/`：缺省运动矢量时的 AMD FidelityFX Optical Flow 运动/场景切换引导模块。
- `capture/`：OBS 专用桥接与 WGC 捕获节奏、重复帧检测模块。
- `host/`：保留用于实验旧版兼容的 `OptiHost` 宿主与 `OptiHostLauncher`（GPL v3，源自 MK-JH `OptiCaptureHost`）。
- `package/`：图形管理器（含「控制」保底控制页）、游戏与播放器扫描器、AI 排障单导出、CLI 安装/路由/依赖导入脚本及洁净包构建与安装冒烟测试脚本。
- `verification/`：洁净发布包校验脚本 (`Test-IntelNRSuiteRelease.ps1`) 与校验回执 (`release-receipt.json`)。

### 构建说明

构建原生模块需本地具备 **Visual Studio 2022 / Build Tools**（MSVC C++ x86/x64）、**Windows 10/11 SDK**，并自行准备第三方 SDK 头文件（未包含在本仓库中）：
- `presenter/build.ps1`：需本地提供 Dear ImGui（`presenter/third_party/imgui/`）、AMD FidelityFX SDK v2.3.0（`build-deps/ffx-sdk-v2.3.0/`）、XeSS / XeFG 头文件与 OptiScaler NR 接口头文件。
- `reshade/build.ps1`：需通过参数指定 ReShade SDK、Vulkan 头文件、Dear ImGui 与 MinHook 路径。
- `host/build.ps1`（仅实验旧版）：需本地提供 NVIDIA NGX 头文件（`host/include/ngx/`）。

---

## English

`Intel NR Suite` is a clean local-import integration and management toolkit for Intel NR, super resolution, and frame generation workflows, combining the **Unified Native DX12 Presenter (`presenter/`)**, **AMD FidelityFX Optical Flow guidance (`guidance/`)**, **OBS/WGC capture pacing (`capture/`)**, **cross-API & RE Engine ReShade add-on feeder (`reshade/`)**, **legacy `OptiHost` compatibility host (`host/`)**, **WPF graphical manager & fallback control panel (`package/source/Intel-NR-Manager.ps1`)**, and **clean release packaging & audit scripts**.

### Clean Distribution Policy

This source tree and its companion release archive **do not redistribute third-party binaries, external shaders, model weights, or proprietary SDK headers**:
- External runtimes (`OptiScaler.dll`, `ReShade`, `XeSS` / `XeFG`, `FSR4`, `DXVK`, `Vulkan Loader`, portable `OBS`, `MPC-HC`, `REFramework`) are imported locally via the manager UI or `Install-IntelNR.ps1`.
- Both `nr-intel/full/assets/cold/` and `nr-intel/small/assets/cold/` remain empty.
- Third-party headers (`host/include/ngx/`, `presenter/third_party/`, `build-deps/`) are excluded from this repository and supplied locally at build time.

### License & Third-Party Notices

- Project integration scripts and host/presenter sources are distributed under the **GNU General Public License v3.0** ([LICENSE](LICENSE)).
- Third-party attributions and license texts are documented in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt) and [host/NOTICE.md](host/NOTICE.md).
