# Intel DLSS5 NR — DX12 通用 / Intel NR Suite

[English](README.md) · [下载 v0.8.2-suite 洁净发布包](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.2-suite) · [版本说明](RELEASE-NOTES.md) · [完整优化历程 (Vulkan → ESIMD)](docs/optimization/FULL-HISTORY.md) · [套件源码说明](source/intel-nr-suite/README.md)

**[v0.8.2-suite 预发行版](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.2-suite)** 在冻结的 **v0.8.1 Arc BMG Level Zero ESIMD 基线** 与 **Arc B390 (`PCI\VEN_8086&DEV_B080`) 隔离专属后端**之上，新增 **OptiScaler 三层代理 DLL 自动探测与手动切换机制**（`Intel-NR-Suite.zip`，`42` 个文件，`4,066,459` 字节）：

- **OptiScaler 三层代理选择 + 深层 UE 扫描**：Route 1 不再写死 `dxgi.dll`，按「OptiScaler 官方 Wiki 兼容表自动提取（如 `winmm.dll` / `d3d12.dll` / `version.dll` / `winhttp.dll`）→ 本地静态 PE 导入/延迟导入与同目录冲突避让 → 默认 `dxgi.dll`」自动推荐，并在 CLI（`-ProxyDll`）与管理器界面（`代理` 下拉框）开放 7 个标准代理名自由切换；同时将 UE `*-Win64-Shipping.exe` 扫描深度扩展至 4 层，并严格保留在线反作弊高风险提醒（推荐零注入 `capture` 路线）；
- **BMG 零回归 + B390 物理隔离**：4 个 BMG 冻结二进制（`runtime/nrvk_bridge.dll`、`nr-intel/full/bmg.zebin`、`nr-intel/small/{bmg.zebin,nrvk_bridge.dll}`）与 `v0.8.0-suite` **100% 逐字节一致**；仅当自动检测到单一启用的 `PCI\VEN_8086&DEV_B080`（或用户通过 `-NrBackend b390` / 管理器下拉框显式指定）时，才部署隔离目录 `nr-intel/b390/{full,small}/{ptl.zebin,nrvk_bridge.dll}`，多 Intel 显卡混合场景默认保守回退 BMG 冻结基线；
- **纯洁净合规分发**：安装包与新增源码目录均**零第三方二进制、零外部着色器、零模型权重**（`nr-intel/*/assets/cold` 为空），外部组件全部在本地按需导入与缓存；
- **全新图形化管理器与多路由安装**：双语深色 WPF 界面 `Intel-NR-Manager.cmd`，支持本地游戏/播放器扫描、代理 DLL 与后端选择、兼容警示，以及 **Route 1 (原生 DX12)**、**Route 2 (ReShade DX10–12 / Vulkan / DX9 via DXVK + 内置增强视频播放器 MPC-HC)**、**Route 3 (OBS / WGC 外部 1:1 窗口捕获)**、安全清单卸载与本地日志打包；
- **v0.8.1 全分辨率加速与自由分辨率**：取消静态分分辨率图文件与 Vulkan SPV，改为运行期几何动态路由与自由内部高度滑块（支持原生以及任意缩放高度如 `600` / `720` / `900`），通用管线固定为 `NR → SR`。

> **验证边界说明**：本版已通过 **66 项**离线安装回归、42 文件发布门禁与 XAML 自检；Arc B580 (BMG) 侧维持已验证的 `v0.8.1` 冻结内核。**Arc B390 实机硬件运行、各类具体游戏的多代理名实机加载及可选画质开关仍待对应环境实机验证**。

---

## 安装、路由与内置播放器

1. 完整解压 `Intel-NR-Suite.zip`，安装或卸载前请先**正常退出**目标游戏或播放器。
2. 双击运行 **`Intel-NR-Manager.cmd`** 启动图形化管理器，或使用 `Install-IntelNR.ps1` 命令行（支持 `-ImportsJson <local-paths.json> -NonInteractive` 无交互导入）。
3. 依据所选路由，按提示从本地导入依赖（可按需跳过可选组件；详情见包内 `deps/README-DEPS.txt` 与 `deps/deps-sources.json`）：

| 路由 | 适用场景 | 控制面板 / 入口热键 |
| --- | --- | --- |
| **Route 1 (`optiscaler`)** | 原生 x64 DirectX 12 游戏 | `Insert` 打开 OptiScaler 控制面板 |
| **Route 2 (`reshade` / `vulkan` / `dx9`)** | ReShade DX10/11/12、Vulkan Layer、DX9 (DXVK) 与**内置增强视频播放器** (MPC-HC + ReShade + `OptiHost`) | `Home` 打开 ReShade；`Insert`（播放器中亦支持 `Ctrl+Shift+F10`）打开 OptiScaler 控制面板 |
| **Route 3 (`capture`)** | 外部窗口 1:1 捕获通道（专用便携 OBS Bridge 或 WGC 回退） | `OptiHostLauncher.exe` 或 `--hwnd` / `--title` |
| **卸载与诊断 (`remove` / `logs`)** | 基于 `F/D/B/L` 安装清单安全还原备份并在本地导出诊断 ZIP | `Install-IntelNR.ps1 -Route remove` / `-Route logs` |

---

## v0.8 / v0.8.1 全分辨率 NR 实测数据（Arc B580）

以下均为同一块 **Intel Arc B580** 上 **v0.8 / v0.8.1** 宿主七帧实机 GPU 中位数计时（`D3D12 Prepare → Level Zero ESIMD AOT bmg.zebin → D3D12 Recover`，含跨 API 同步；Full 每帧 `217` 次核发射 / `37` 个核符号，Small 每帧 `107` 次核发射 / `42` 个核符号），并与 `v0.7.3` 完成 **42/42 帧**逐帧数值对照：

### 1. 全分辨率档位 GPU 耗时与画质对照（Arc B580）

| 模型与输入/网络路径 | 实测网络尺寸 | Prepare | 网络 (L0) | Recover | GPU 整链合计 | v0.8.1 vs v0.8 位级一致 | 后六帧 vs v0.7.3 最低 PSNR | 最低 SSIM |
| --- | --- | ---: | ---: | ---: | ---: | :---: | ---: | ---: |
| **Full `1280×720` 原生** | `1280×720` | `0.071 ms` | `8.735–8.858 ms` | `0.059 ms` | **`9.105–9.397 ms`** | `7/7` (`0 FP16 ULP`) | `73.784 dB` | `0.999979` |
| **Small `1280×720` 原生** | `1280×720` | `0.072 ms` | `5.076–5.092 ms` | `0.058 ms` | **`5.462–5.515 ms`** | `7/7` (`0 FP16 ULP`) | `80.915 dB` | `0.999992` |
| **Full `1920×1080` 原生** | `1920×1080` | `0.221 ms` | `18.407–18.617 ms` | `0.199 ms` | **`19.284–19.425 ms`** | `7/7` (`0 FP16 ULP`) | `74.913 dB` | `0.999981` |
| **Small `1920×1080` 原生** | `1920×1080` | `0.221 ms` | `11.076–11.123 ms` | `0.198 ms` | **`11.735–11.770 ms`** | `7/7` (`0 FP16 ULP`) | `80.854 dB` | `0.999992` |
| **Full `2560×1440` 原生** (`v0.8.1` 基线) | `2560×1440` | — | — | — | **`32.666–32.978 ms`** | `7/7` (`0 FP16 ULP`) | — | — |
| **Small `2560×1440` 原生** (`v0.8.1` 基线) | `2560×1440` | — | — | — | **`20.011–20.127 ms`** | `7/7` (`0 FP16 ULP`) | — | — |
| **Full `2560×1440 → 720p`** (`v0.8.1`) | `1280×720` | `0.466 ms` | — | `0.374 ms` | **`9.804 ms`** | `7/7` (`0 FP16 ULP`) | `77.993 dB` | `0.999988` |
| **Small `2560×1440 → 720p`** (`v0.8.1`) | `1280×720` | `0.467 ms` | — | `0.373 ms` | **`6.127 ms`** | `7/7` (`0 FP16 ULP`) | `80.310 dB` | `0.999992` |
| **Full / Small `2560×1440 → 600p`** | `1067×600` | — | — | — | 宿主通过 | `7/7` (`0 FP16 ULP`) | — | — |
| **Full / Small `2560×1440 → 900p`** | `1600×900` | — | — | — | 宿主通过 | `7/7` (`0 FP16 ULP`) | — | — |
| **Full / Small `1920×1080 → 600p`** | `1067×600` | — | — | — | 宿主通过 | `7/7` (`0 FP16 ULP`) | — | — |

> 注：`v0.7.3` 源码将可选高度限制为 `{0, 360, 480, 540, 720}`，故 `600p` 与 `900p` 自由高度组以 `v0.8` 数值为基线（共 `42/42` 帧逐字节一致、`0 FP16 ULP`）。

### 2. v0.8.1 缩放前后处理与整链提速（Arc B580 `1440p → 720p`）

| 模型 | 阶段 | v0.8 耗时 | v0.8.1 耗时 | 变化 |
| --- | --- | ---: | ---: | ---: |
| **Full** | Prepare | `0.767 ms` | `0.466 ms` | **`-39.3%`** |
| **Full** | Recover | `1.335 ms` | `0.374 ms` | **`-72.0%`** |
| **Full** | GPU 整链 (Chain) | `11.008 ms` | `9.804 ms` | **`-10.9%`** |
| **Small** | Prepare | `0.766 ms` | `0.467 ms` | **`-39.1%`** |
| **Small** | Recover | `1.328 ms` | `0.373 ms` | **`-71.9%`** |
| **Small** | GPU 整链 (Chain) | `7.592 ms` | `6.127 ms` | **`-19.3%`** |

### 3. 生命周期、并发步调与外部捕获实机记录（Arc B580）

- **生命周期与回归**：`6/6` 项全部通过（`Full→Small`、`Small→Full`、`Full resize 720p→540p→720p`、`Small resize`、`Replay` 与局部结构 / `1–4×` 残差外推）。
- **合成并发调度基线**（Arc B580，约 `7 ms` 场景负载，120 帧，`CPU Event + 每槽隔离`）：
  - **Small 默认候选**：无额外提交 **`79.54 FPS`**（均值 `12.572 ms`，`p95 12.809 ms`，`p99 12.941 ms`）；2 次 UI 额外提交 **`76.86 FPS`**（均值 `13.011 ms`，`p95 13.348 ms`，`p99 13.449 ms`，最大 gate `39.791 ms`，`>100 ms` 尖峰 `0` 次，无绕过）。
  - **Full**：无额外提交 **`60.61 FPS`**（均值 `16.499 ms`）；2 次 UI 额外提交 **`60.34 FPS`**（均值 `16.572 ms`，`>100 ms` 尖峰 `0` 次）。
  - *范围说明：上述并发步调为离线合成场景负载，不含实际交换链 Present、XeFG 或具体游戏内景。*
- **外部捕获首轮实机验证**（Arc B580，驱动 `32.0.101.9150`，`1280×720 @ 30 FPS SDR`，定制 OptiScaler + `310.8.0.0 Full` + XeFG）：
  - 修复 keyed-mutex 共享纹理后，**WGC** 直接捕获稳定出帧约 `30 FPS`（5 秒稳定段 `300` 次 DXGI 呈现，退出码 `0`），`Insert` 菜单、NR Full 与 XeFG 均确认运行；**OBS** 在测试源从 `1280×720` 缩至 `960×540` 后自动触发 WGC 回退并重建 AMD 光流输入（退出码 `0`）。
- **尚待实机验证项**：具体 DX12 游戏内的实机帧率/画质表现、ReShade 多 API 跨进程路径、Vulkan Layer 实机加载及内置视频播放器实机呼出控制面板等仍待对应环境复验。

---

## NR 控件与模型说明

- 可选 **Full**（`310.8.0.0` 或 `310.9.16.0`）与 **Small**（`310.9.16.0`），支持原生分辨率及自由内部高度设置，通用顺序固定为 `NR → SR`。
- 保留经典 / 自然 / 电影风格、局部参数调节及 **1–4× 残差外推**。

此前 `v0.7.3` 及更早版本已测试以下 DX12 游戏渲染程序示例：[完整历史安装指南](INSTALL.md)

| 游戏 | 常见渲染程序 |
| --- | --- |
| 燕云国服 | `Engine/Binaries/Win64rh/yysls.exe` |
| 赛博朋克 2077 | `bin/x64/Cyberpunk2077.exe` |
| 巫师三次世代版 | `bin/x64_dx12/witcher3.exe` |

---

## 特别鸣谢与许可边界

- **[望月 / mochizuki0323 — DLSSNR-AMD](https://github.com/mochizuki0323/DLSSNR-AMD)**：模型解包、网络组织、生产消费布局与输入处理基础（MIT）。
- **[TheAutomatic — dlss-5-amd-project](https://github.com/TheAutomatic/dlss-5-amd-project)**：OPT 通用宿主、输入合同与面板集成基础（GPL-3.0）。
- **Intel NR Suite 额外集成开源基础**（`source/intel-nr-suite/`）：`OptiCaptureHost`（MK-JH，GPL-3.0）、`Magpie / Magpie Experimental` 捕获节奏与引导逻辑（GPL-3.0）、`ReShade SDK`（BSD-3-Clause）、`AMD FidelityFX Optical Flow v2.3.0`（MIT）、`MinHook`（BSD-2-Clause）。

详见 [LICENSES.md](LICENSES.md)、[source/intel-nr-suite/THIRD-PARTY-NOTICES.txt](source/intel-nr-suite/THIRD-PARTY-NOTICES.txt) 与 [致谢说明](docs/optimization/AMD-ATTRIBUTION.md)。社区项目与对应上游官方无隶属或背书关系。

---

## 历史版本归档与实机对比图（v0.7.x / v0.4.0）

- 早期版本索引：[v0.7.3 预发行版](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.7.3) · [v0.7.2 发布页](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/archive-v0.7.2-controls) · [v0.4.0 发布页](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.4.0-dx12) · [迭代归档](docs/ITERATION-ARCHIVE.md) · [源码归档](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/tree/archive/iterations-20261107)

### 历史版本安装器与《巫师 3》外推对比图（摄于 v0.7.2）

![从 v0.7.2 安装包渲染的双语界面](docs/images/installer-v0.7.2.png)

| 模型 | 一层（1×） | 两层（2×） |
| --- | --- | --- |
| Full | ![Full 1×](docs/images/witcher3-v072-full-1x.png) | ![Full 2×](docs/images/witcher3-v072-full-2x.png) |
| Small | ![Small 1×](docs/images/witcher3-v072-small-1x.png) | ![Small 2×](docs/images/witcher3-v072-small-2x.png) |

---

## 开发、排障与恢复

- [完整优化历程 (Vulkan → ESIMD)](docs/optimization/FULL-HISTORY.md) · [Intel NR Suite 源码与构建说明](source/intel-nr-suite/README.md) · [DX12 宿主源码与上游构建](docs/DX12-DEVELOPMENT.md) · [Small 挂死排查笔记](docs/optimization/SMALL-GPU-HANG-20261103.md) · [版本归档](docs/ITERATION-ARCHIVE.md) · [其他游戏移植](PORTING.md) · [恢复说明](docs/RECOVERY.md) · [文档索引](docs/INDEX.md)

故障排查时可在套件内运行日志导出路由（或旧包 `Collect-Logs.cmd`）在本地生成诊断 ZIP。日志不会自动上传，不含游戏存档或捕获帧；反馈时请附显卡型号、驱动版本、目标应用、模型档位、NR 分辨率与复现步骤。
