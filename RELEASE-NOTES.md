# Intel NR 版本说明

## [v0.9.2-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.9.2-suite)

- **修复自建 DX12 Presenter 窗口（`intel_nr_presenter.exe`）默认防录屏导致无法录屏/截图的问题**（`Intel-NR-Suite.zip`，`47` 个文件 / `46` 项清单，`6,074,990` 字节；零第三方二进制、零外部着色器、零模型权重）：
  - `intel_nr_presenter.cpp` 创建窗口与切换窗口模式时全路线默认改为 `SetWindowDisplayAffinity(hwnd, WDA_NONE)`，不再对 ReShade、Vulkan、DX9/DXVK、MPC-HC 播放器及外部捕获路线硬编码 `WDA_EXCLUDEFROMCAPTURE`，使 OBS 显示器捕获、Windows Game Bar、Intel 驱动录屏与系统截图工具开箱即可正常捕获自建 DX12 窗口（同时避免强制走 DWM 合成）；
  - 面板新增可选复选框 **「防录屏/防抓屏套娃 (`ExcludeFromCapture`)」**（默认关闭，持久化写入 `intel_nr_overlay.ini`，仅在极少数抓屏回环场景按需开启）；
  - 完整保留 `v0.9.1-suite` 全部修复（全 4 份 BMG/B390 静态 `/MT` `nrvk_bridge.dll`、《燕云十六声》`Dxgi=true` 与可选 `fakenvapi` 支持）。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `9e0d710b25df2cfba57c49b7f264a4c15c1ccf0a7f91cdfcd8a9ba2d1cf2c8df`
  - `host/intel_nr_presenter.exe`: `1ca942e4392044504a59cbf68c1259b1b7b457c7a86981c286bdcd49a7bbd29b`
  - `runtime/nrvk_bridge.dll` (BMG Full `/MT`): `25c4a44247c06231a3f471eb820efceceea7829698443e240b7102681fd10818`
  - `nr-intel/small/nrvk_bridge.dll` (BMG Small `/MT`): `5fb3f6e07653109eb2b96ede62afd7af21f9fca1a0f6a4de6efe37303087edc9`
  - `nr-intel/b390/full/nrvk_bridge.dll` (B390 Full `/MT`): `a11400444df50a79e992654128088a102e2850c503691bf367833514fd428196`
  - `nr-intel/b390/small/nrvk_bridge.dll` (B390 Small `/MT`): `d4770dcb63dd6822c106c362f1b2902424ece58de4a08132efd70e0802e7fdd3`

## [v0.9.1-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.9.1-suite)

- **全 4 份 `nrvk_bridge.dll` 统一改为静态运行库（`/MT`），根治旧版 `msvcp140.dll` ABI 秒崩**（`Intel-NR-Suite.zip`，`47` 个文件 / `46` 项清单，`6,074,571` 字节；零第三方二进制、零外部着色器、零模型权重）：
  - 将 BMG Full / Small 与 B390 Full / Small 全部 4 个 `nrvk_bridge.dll` 切换为 `/MT` 静态链接编译，彻底移除 `MSVCP140.dll`、`VCRUNTIME140.dll`、`VCRUNTIME140_1.dll` 动态依赖（仅保留 `d3d12.dll`、`bcrypt.dll`、`KERNEL32.dll`）；
  - 根治 MSVC 14.40+ `constexpr std::mutex` 在自带旧版 `msvcp140.dll`（`< 14.40`，如《燕云十六声》自带 `14.29.30135.0` 且启动器自动还原）或未更新系统 VC++ 运行库环境下的 `0xC0000005` 秒崩，无需改动任何游戏原文件；GPU kernel（`bmg.zebin` / `ptl.zebin` / `kernels.spv`）零改动；
  - **《燕云十六声》（`yysls.exe` DX12，Arc B580）实机验证**：Full 网络 NR（`1280×720 → net 1280×720 → out 1280×720`）连续运行 **13,986 帧**，`bypass=0`、`status=0`、`ring=0`、`timeout=0`、覆盖率 **100%**（`245/245`）。B390 `/MT` 已通过导出表与零 CRT 依赖静态核对（本地无 B390 实机）。
- **修复《燕云十六声》（`yysls.exe` / `wwm.exe`）开箱即用 DLSS 伪装**：
  - `config/game-compat.json` 将 `yysls.exe` / `wwm.exe` 设为 `"dxgi_spoofing": "true"`，搭配 `AmdSpoofing.asi`（`Registry=true`、`User32=true`）一键解锁游戏内 DLSS / DLSS-G；`Cyberpunk2077.exe`（`dxgi_spoofing: "false"`）及其他游戏规则保持不变。
- **新增可选 `fakenvapi` 本地依赖支持**：
  - `deps/deps-sources.json`、`Import-Dependencies.ps1`、`Install-Routes.ps1` 与 `Intel-NR-Manager.ps1` 支持本地导入并自动部署可选 `fakenvapi.dll` + `fakenvapi.ini`（卸载时按清单字节级还原；干净发布包仍零第三方二进制）。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `2c8708979462dd693962105456566915ef245f4237f24f264d2f8159a5a9dbe6`
  - `runtime/nrvk_bridge.dll` (BMG Full `/MT`): `25c4a44247c06231a3f471eb820efceceea7829698443e240b7102681fd10818`
  - `nr-intel/small/nrvk_bridge.dll` (BMG Small `/MT`): `5fb3f6e07653109eb2b96ede62afd7af21f9fca1a0f6a4de6efe37303087edc9`
  - `nr-intel/b390/full/nrvk_bridge.dll` (B390 Full `/MT`): `a11400444df50a79e992654128088a102e2850c503691bf367833514fd428196`
  - `nr-intel/b390/small/nrvk_bridge.dll` (B390 Small `/MT`): `d4770dcb63dd6822c106c362f1b2902424ece58de4a08132efd70e0802e7fdd3`

## [v0.9.0-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.9.0-suite)

- **统一原生 DX12 Presenter 管线（`intel_nr_presenter.exe`）**（`Intel-NR-Suite.zip`，`47` 个文件 / `46` 项清单，`5,570,115` 字节；零第三方二进制、零外部着色器、零模型权重）：
  - 原生 DX12 游戏继续保留 `optiscaler` 主路线；RE 引擎（`re-engine-presenter` / `re-engine-reshade`）、ReShade、Vulkan、DX9/DXVK、外部捕获及内置 MPC-HC 播放器全部统一收口至单一原生 DX12 Presenter，内置 **Intel NR + Stage 2 超分（Intel VSR / XeSS 2 / FSR4 XMX）+ Stage 3 帧生成（XeFG 2×/3×/4× + XeLL）+ 统一 ImGui 控制面板**；
  - 旧版 `OptiHost.exe` 路线（`*-legacy` / `capture-legacy`）与 `re-engine`（OptiScaler 桥接）退居管理器右下角折叠项「实验 / 旧版选项」；统一管线游戏路线开放 `FSR4 XMX` 勾选框（未勾选传 `-Skip fsr4-xmx`）。
- **RE 引擎原生喂帧、4× XeFG 满血修复与面板稳定性**：
  - XeFG 在无黑边时直接使用源分辨率 MV 与深度（跳过冗余 1440p CS 对齐）；RE 喂帧采用 2-in-flight 有界背压、Present 后归还共享槽位与 `PresenterAck()` 实际序号确认，彻底消除启动卡帧与 4× 跳帧退化；
  - 面板开关前先等待 Presentation Fence 排空再暂停 XeFG 并关闭 XeLL，修复面板高频切换触发 DX12 设备丢失（RE7 实测连续 53 个开关来回零设备丢失）；
  - RE4 实测（Arc B580，`1280×720 → 2560×1440`，NR Full ON + FSR4 XMX 4.1.2X）：XeFG 2× 稳态 **109.9–110.1 FPS**（`BASE 55.0 FPS / 18.19 ms`，`resetCount=0`）、XeFG 4× 稳态 **188.5–191.6 FPS**（`BASE 47.1–47.9 FPS / 21.22 ms`，`resetCount=0`，`guides=1280x720`）。
- **双光流并存与零浪费实时热切（AMD 光流 + ReShade `vort_Motion.fx`）**：
  - 部署时两套光流资产全部就位，默认启用 **AMD 光流**（游戏端保留轻量 `DLSS5_Feed.fx` 提供真实深度，`vort_MotionEffects` 初始关闭），控制面板或启动器「控制」页热切光流时自动启停 `vort_MotionEffects`。
- **启动器「控制」保底面板 + 内置 MPC-HC 迁移与长路径权重修复**：
  - 管理器左侧新增「控制」页，支持枚举运行中 `intel_nr_presenter.exe` PID 与离线配置，一键远程呼出游戏内面板或原子热重载 `intel_nr_overlay.ini`；
  - 内置 MPC-HC 自动从旧 `OptiHost` 迁移至 `intel_nr_presenter.exe` + AMD 光流（0 个 ReShade 着色器秒开），并统一为 NR manifest 传入 `\\?\` 扩展路径修复 >260 字符权重加载失败（150/150 全量可读；实机日志确认 NR Full + FSR 4.1.2X Lite Skip `1920×1080 → 2560×1440` + XeFG 2× `guide=AMD` 约 `30 → 60 FPS` 同开通过）。
- **保留 BMG `v0.8.1` 冻结零回归与 B390 隔离后端**：4 个 BMG 冻结二进制与 6 个 B390 隔离资产均 100% 逐字节未变。
- **门禁与自测**：`Test-IntelNRSuiteRelease.ps1 -Archive` **47 文件**全过（`ArchiveChecked=True`、`ForbiddenSourceMatches=0`、`ReleasePowerShellAstErrors=0`）、`-SelfTestXaml` 通过、离线双光流/播放器迁移/旧版卸载还原全过。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `eadcb9773c562418f05006804da659211a1e271bad7c24213351c0535914e6bb`
  - `host/intel_nr_presenter.exe`: `291e89f45807269a0e80fb21f3f984e55412b0a1f11a442284ae14cb9890b1d4`
  - `reshade/intel_nr_overlay.addon64`: `5486b14fe322ccfe4b6ad0c82e73f27b303f139dd5b18404cf187b47ab0e5531`
  - `reshade/intel_nr_overlay.addon32`: `7d29b7ec638d3d6e8447696b18bde019f715261022f9381027ba463d18b9c7fa`

## [v0.8.2-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.2-suite)

- **新增 OptiScaler 三层代理 DLL 自动探测与手动选择**（`Intel-NR-Suite.zip`，`42` 个文件 / `41` 项清单，`4,066,459` 字节）：
  - **第一层（官方 Wiki 规则自动解析）**：同步 OptiScaler 官方 `Compatibility-List.md` 时自动提取 Notes 指定的标准代理名（`dxgi.dll`、`winmm.dll`、`d3d12.dll`、`version.dll`、`winhttp.dll`、`dbghelp.dll`、`wininet.dll`）与渲染 EXE 提示；
  - **第二层（本地静态 PE 探测 + 冲突避让）**：纯静态读取 PE 导入表、延迟导入表与同目录依赖（不加载 DLL、不启动游戏），自动避开同目录非 OptiScaler 同名代理冲突；
  - **第三层（CLI / GUI 手动自选）**：CLI 新增 `-ProxyDll auto|dxgi.dll|winmm.dll|d3d12.dll|version.dll|winhttp.dll|dbghelp.dll|wininet.dll`（UAC 提权透传），GUI 在 `optiscaler` 路线下新增代理 DLL 下拉框并在选中行显示目标路径与推荐代理；
  - `Find-GameMainExe` 扫描深度扩展至 `4` 层以覆盖深层 UE `*\Client\Binaries\Win64\*-Win64-Shipping.exe`；`intel-nr-install.json` 记录 `proxy` 与 `proxy_source`，卸载仍按 `F/D/B/L` 清单逐字节还原。保留在线反作弊高风险确认与零注入 `capture` 推荐。
- **保留 `v0.8.1-suite` B390 隔离后端与 BMG 冻结基线**：4 个 BMG 冻结二进制与 4 个 B390 隔离二进制 SHA256 均逐字节不变。
- **离线门禁**：`Test-Installer.ps1` **66/66** 通过、`Test-IntelNRSuiteRelease.ps1` **42 文件**全过（`ForbiddenSourceMatches=0`）、`-SelfTestXaml` 通过。**B390 实机硬件与具体游戏的多代理名实机加载仍待对应环境验证**。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `641a601d07b7eb841076d412c20c7eb2f6b2d3277e4cce55574c1365e2f66b5e`
  - `host/OptiHost.exe`: `db39b09584476fce965bb92adc8f2e7fb51eee2503db941ccfb48b5df70ac8d4`

## [v0.8.1-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.1-suite)

- **新增 Arc B390 (`PCI\VEN_8086&DEV_B080`, Panther Lake / Xe3) 隔离专属后端路由**：
  - 发布洁净包 `Intel-NR-Suite.zip`（`42` 个文件 / `41` 项清单，`4,132,956` 字节；零第三方二进制、零外部着色器、零模型权重）；
  - 在包内新增隔离目录 `nr-intel/b390/{full,small}/{ptl.zebin,nrvk_bridge.dll}`，共享原有 `manifest/*` 与 `assets/cold/` 权重提取缓存；
  - CLI (`Install-IntelNR.ps1 -NrBackend auto|default|b390`)、UAC 提权与 GUI (`Intel-NR-Manager.ps1`) 共用同一后端选择规则：仅检测到单一启用的 `PCI\VEN_8086&DEV_B080` 且 4 文件齐全时自动切换 B390，混合多 Intel PCI 适配器默认保守回退 BMG 冻结基线；
  - **BMG 零回归保证**：`runtime/nrvk_bridge.dll`、`nr-intel/full/bmg.zebin`、`nr-intel/small/{bmg.zebin,nrvk_bridge.dll}` 与 `v0.8.0-suite` **100% 逐字节一致**。
- **B580 43 组 A-B-B-A 拆项复验结论**：经本机 Arc B580 实测，B390 的 L0 Immediate 调度与 `swizzle_mn<4>` 在 B580 上未带来正收益（原生 1440p 回退 `-0.90%~-1.07%`），故 BMG 主线明确维持 `v0.8.1` 冻结基线；补充测量 B580 原生 `2560×1440` 基线耗时（Full `32.666–32.978 ms`、Small `20.011–20.127 ms`）。
- **门禁验证**：`Test-Installer.ps1` **60/60** 通过、`Test-IntelNRSuiteRelease.ps1` **42 文件**全过（`ForbiddenSourceMatches=0`）、`-SelfTestXaml` 通过。**B390 真机硬件运行与真实游戏仍待验证**。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `349b7b30452318219642a089dbb931a0ee8e3514db8535a6474ba65b8a243a2d`
  - `host/OptiHost.exe`: `db39b09584476fce965bb92adc8f2e7fb51eee2503db941ccfb48b5df70ac8d4`

## [v0.8.0-suite](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.0-suite)

- 发布基于 **v0.8 / v0.8.1 Arc BMG Level Zero ESIMD 后端**的 **Intel NR Suite** 纯洁净集成分发候选包（`Intel-NR-Suite.zip`，`38` 个文件，`2,248,832` 字节；零第三方二进制、零外部着色器、零模型权重，本地按需导入依赖）。**Arc B390 (`Xe3 / PTL`)** 后端适配计划于下一阶段合入。
- 新增双语深色图形管理器 [Intel-NR-Manager.cmd](source/intel-nr-suite/package/source/Intel-NR-Manager.cmd)，支持本地游戏/播放器扫描、多路由安装（Route 1 Native DX12 / Route 2 ReShade DX10–12·Vulkan·DX9 via DXVK + 内置增强视频播放器 / Route 3 OBS·WGC 外部 1:1 捕获）、清单安全卸载与诊断 ZIP 导出。
- 修复内置增强视频播放器（MPC-HC + ReShade + `OptiHost`）的顶层窗口焦点匹配与 `Insert` / `Ctrl+Shift+F10` 控制面板热键投递问题，支持共享读取 `OptiHost.log`、自动同步 `OptiHost.exe` 及 `Game-Scanner.ps1` `App Paths` 路径解析修复。
- **v0.8 / v0.8.1 Arc B580 全分辨率实测数据（7 帧 GPU 中位数）**：
  - `Full 1280×720 原生`: GPU 整链 `9.105–9.397 ms`（网络 `8.735–8.858 ms`），vs `v0.7.3` 最低 PSNR `73.784 dB` / SSIM `0.999979`；
  - `Small 1280×720 原生`: GPU 整链 `5.462–5.515 ms`（网络 `5.076–5.092 ms`），最低 PSNR `80.915 dB` / SSIM `0.999992`；
  - `Full 1920×1080 原生`: GPU 整链 `19.284–19.425 ms`（网络 `18.407–18.617 ms`），最低 PSNR `74.913 dB` / SSIM `0.999981`；
  - `Small 1920×1080 原生`: GPU 整链 `11.735–11.770 ms`（网络 `11.076–11.123 ms`），最低 PSNR `80.854 dB` / SSIM `0.999992`；
  - `2560×1440 → 720p`（`v0.8.1` 缩放前后处理提速）：Prepare `-39%` / Recover `-72%`，GPU 整链 `11.008 → 9.804 ms`（Full，`-10.9%`）/ `7.592 → 6.127 ms`（Small，`-19.3%`）；
  - `v0.8.1` 全矩阵（含 `1440p→600/900`、`1080p→600` 自由高度）：`42/42` 帧与 `v0.8` 逐字节一致（`0 FP16 ULP`），生命周期 `6/6` 通过；合成并发步调 Small `79.54 / 76.86 FPS`、Full `60.61 / 60.34 FPS`（`>100 ms` 尖峰 `0` 次）。
- SHA256 校验：
  - `Intel-NR-Suite.zip`: `5eb3f8252badccd7775eb829aff564d9c689270057c89c9cac48c21e0517a7d1`
  - `Intel-NR-Suite/host/OptiHost.exe`: `db39b09584476fce965bb92adc8f2e7fb51eee2503db941ccfb48b5df70ac8d4`

## [v0.7.3](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.7.3)

- 修复 Full 和 Small 的 B580 型号限制导致其他兼容 Intel 显卡无法运行的问题。Arc B570 已验证。
- 新增独立的离线试跑按钮，安装前仍自动检查两套模型。
- Removed the B580-only device check from Full and Small. Arc B570 has been verified.
- Added a standalone offline NR test. Both models are still tested before installation.

近期 12 个预发行版本的逐版变更、验收状态与下载入口见 [迭代归档](docs/ITERATION-ARCHIVE.md)。每版源码目录也有独立的 `RELEASE-NOTES.md`。[源码归档](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/tree/archive/iterations-20261107)

## v0.4.0 — Intel NR DX12 Universal

## Download / 下载

Download **Intel-NR-DX12-20261104.zip**, extract everything, run **Install.cmd**, select your game's EXE. No Python, Visual Studio, Vulkan SDK or preinstalled OPT required. Source users can run **Install-NR.cmd** to download and hash-check this same bundle.

下载完整安装包并解压，运行 Install.cmd。支持安装入口：赛博朋克 2077、巫师三 DX12、死亡搁浅导演剪辑版。卸载用 Uninstall.cmd，日志用 Collect-Logs.cmd。请保留安装记录和备份，勿手动删除游戏原生 FidelityFX DLL。

## Changes

- Optimized Full and Small with variable native resolution and 720/540/480/360p processing choices.
- OptiScaler integrated menu and universal DX12 input bridge; matched host/runtime/shader.
- Small 4–64 KiB buffer alignment stability fix; complete investigation published.
- Natural tone LUT correction and continuous style strength; Classic/Natural/Cinematic retained.
- Full/native/Classic defaults; per-process NVIDIA DXGI/Streamline spoofing + XeFG, with Death Stranding's upscaler FG input handled by the installer. Existing preferences preserved.
- Verified backups, native FidelityFX restoration on uninstall, VC++ prerequisite handling and log export.
- Three original Witcher screenshots on the homepage, Small / NR off / Full, all without FG.

## Special thanks / 特别鸣谢

**mochizuki0323 / DLSSNR-AMD (望月)** — MIT, network organization and producer-consumer layouts. **TheAutomatic / dlss-5-amd-project** — GPL-3.0, OptiScaler host and universal game integration. Full notices and source links are retained in the ZIP and repository.

## Validation scope

This release packages the already game-tested DLLs, shader and model assets; it does not replace them with untested rebuilds. Package hashes, installer tests and source checks are documented in the repository. Full ~17.45 ms and Small ~9.98 ms are historical B580/720p network timings.

See INSTALL.md for use, LICENSES.md for licenses and docs/optimization/SMALL-GPU-HANG-20261103.md for stability evidence and costs.

### 2026-11-04 installer update

Removed the three-game EXE whitelist. Other games use the generic DX12 (`dxgi.dll`) profile; the tested Cyberpunk, Witcher and Death Stranding profiles are retained. Generic profiles start with frame generation disabled and upscaler FG input. Install, log collection and uninstall accept the selected EXE. Six installer tests passed; all 392 payload files remain unchanged.
