# Intel NR Suite — Universal XMX Neural Rendering, SR & 4× FG for Intel Arc

![Intel NR Suite 16:9 Banner](docs/images/cover-intel-nr-suite-16x9.jpg)

[中文说明](README.zh-CN.md) · [Download v0.9.2-suite Clean Release](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.9.2-suite) · [Release Notes](RELEASE-NOTES.md) · [Full Optimization History (Vulkan → ESIMD)](docs/optimization/FULL-HISTORY.md) · [Suite Source Guide](source/intel-nr-suite/README.md) · [Full Source Evolution Archive](source/evolution/README.md)

**[v0.9.2-suite preview](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.9.2-suite)** unifies RE Engine, DX10/11/12 ReShade, Vulkan, DX9, external capture, and the built-in MPC-HC video player onto the native DX12 Presenter (`intel_nr_presenter.exe`), while preserving the native DX12 OptiScaler route, frozen **v0.8.1 Arc BMG baseline**, and **isolated Arc B390 (`PCI\VEN_8086&DEV_B080`) backend** (`Intel-NR-Suite.zip`, `47` files / `46` managed entries, `6,074,990` bytes — `intel_nr_presenter.exe` defaults to `WDA_NONE` for screen recording + optional `ExcludeFromCapture` toggle, all 4 `nrvk_bridge.dll` static CRT `/MT`, *Where Winds Meet* `Dxgi=true` + optional `fakenvapi`):

- **Unified Native DX12 Presenter (`intel_nr_presenter.exe`)**: Native DX12 games retain the `optiscaler` route (with 3-tier proxy DLL detection & depth-4 UE discovery). All other primary routes (`re-engine-presenter`, `re-engine-reshade`, `reshade`, `vulkan`, `dx9`, external capture, and built-in MPC-HC) unify onto one native DX12 Presenter combining **Intel NR + Stage 2 SR (Intel VSR / XeSS 2 / FSR4 XMX) + Stage 3 FG (XeFG 2×/3×/4× + XeLL) + unified ImGui panel**. Legacy `OptiHost.exe` and RE-Opti routes fold cleanly under the Manager's experimental toggle.
- **RE Engine Native Feed & 2×/4× XeFG Fixes**: `re-engine-presenter` is the recommended route for RE2 / RE3 / RE4 / RE7 / RE8 / DMC5. XeFG now consumes native render-resolution motion vectors and depth when unletterboxed (skipping redundant 1440p alignment CS), paired with 2-in-flight bounded backpressure and `PresenterAck()` actual-sequence tracking to eliminate startup stalls and 4× frame-drop degradation; panel toggles drain the presentation fence before pausing XeFG/XeLL (53 consecutive toggle cycles in RE7 with zero DX12 device loss).
- **Dual Optical Flow Hot-Switching (AMD + ReShade `vort_Motion.fx`)**: Both optical-flow assets are deployed when cached; **AMD Optical Flow** starts by default (`vort_MotionEffects` disabled, lightweight `DLSS5_Feed.fx` retained for real game depth) and switching modes in the in-game panel or Manager "Control" page automatically toggles `vort_MotionEffects` live with zero restart or dual-flow waste.
- **Manager Fallback "Control" Page + MPC-HC Migration & Long-Path Fix**: The new "Control" page enumerates running `intel_nr_presenter.exe` PIDs and offline configs to remotely pop open the in-game panel or atomically hot-reload `intel_nr_overlay.ini`. Built-in MPC-HC auto-migrates from legacy `OptiHost` to `intel_nr_presenter.exe` + AMD OF (0 active shaders at startup) and fixes >260-char Windows weight paths via `\\?\` extended prefixes (150/150 weights readable).
- **BMG Zero-Regression + Isolated B390 + Clean Distribution**: All 4 frozen BMG binaries and 6 isolated B390 assets remain **100% byte-identical**. Zero third-party binaries, external shaders, or model weights are bundled (`nr-intel/*/assets/cold` stay empty); manifest-tracked rollback (`F/D/B/L`) and AI diagnostic report export are included.

> **Validation Scope**: Passed 47-file clean release gate (`ArchiveChecked=True`, `ForbiddenSourceMatches=0`), `-SelfTestXaml`, and offline regression tests. Live **Arc B580** tests confirmed **RE4 (`1280×720 → 2560×1440`, NR Full + FSR4 XMX 4.1.2X) XeFG 2× at `109.9–110.1 FPS` (`BASE 55.0 FPS / 18.19 ms`, `resetCount=0`) and XeFG 4× at `188.5–191.6 FPS` (`BASE 47.1–47.9 FPS / 21.22 ms`, `resetCount=0`, `guides=1280x720`)**, **53 consecutive RE7 panel toggle cycles with zero device loss**, and **MPC-HC live playback with NR Full + FSR 4.1.2X Lite Skip + XeFG 2× (`guide=AMD`, ~`30 → 60 FPS`)**. **Live Arc B390 hardware execution and anti-cheat online games remain outside live coverage (prefer zero-injection capture for anti-cheat titles)**.

---

## Install, Routes & Built-in Video Player

1. Extract `Intel-NR-Suite.zip` completely and exit target games/players normally before installing or uninstalling.
2. Launch **`Intel-NR-Manager.cmd`** for the graphical manager, or invoke `Install-IntelNR.ps1` directly (`-ImportsJson <local-paths.json> -NonInteractive` supported).
3. Import local dependencies as prompted for the chosen route (each import can be skipped; see `deps/README-DEPS.txt` and `deps/deps-sources.json` inside the ZIP):

| Route | Target Scenario | Menu / Entry Point |
| --- | --- | --- |
| **Native DX12 (`optiscaler`)** | Native x64 DirectX 12 games (3-tier proxy DLL selector) | `Insert` opens OptiScaler menu |
| **RE Engine Native (`re-engine-presenter` / `re-engine-reshade`)** | Capcom RE Engine games (RE2/RE3/RE4/RE7/RE8/DMC5 with native color/depth/MV/jitter) | `Ctrl+Insert` opens Presenter panel (or remotely from Manager "Control" page) |
| **Unified DX12 Cross-API (`reshade` / `vulkan` / `dx9`)** | Non-native DX10/11/12, Vulkan Layer, DX9 via DXVK, plus **built-in enhanced video player** (MPC-HC + `intel_nr_presenter.exe`) | `Insert` opens Presenter panel, `Home` opens ReShade; hot-switch AMD / ReShade OF live |
| **External Capture (`capture`)** | 1:1 external window capture (WGC or portable OBS bridge via `intel_nr_presenter.exe`) | Launched from Manager "Capture" page with resizable overlay window & live control |
| **Experimental / Legacy (`re-engine` / `*-legacy`)** | Collapsed under Manager "Experimental / Legacy" for legacy `OptiHost` fallback | Enable toggle when needed |
| **Uninstall & Diagnostics (`remove` / `logs`)** | Manifest-tracked (`F/D/B/L`) safe restore and local diagnostic ZIP / AI report export | `Install-IntelNR.ps1 -Route remove` / `-Route logs` |

---

## v0.8 / v0.8.1 Full-Resolution NR Measurements (Arc B580)

All measurements below were captured on **Intel Arc B580** across **7 frames (GPU median)** through the `D3D12 Prepare → Level Zero ESIMD AOT bmg.zebin → D3D12 Recover` pipeline (including cross-API sync; Full runs `217` kernel dispatches / `37` symbols per frame, Small runs `107` dispatches / `42` symbols) and frame-compared against `v0.7.3` (**42/42 frames**):

### 1. Full-Resolution GPU Timings & Numerical Fidelity (Arc B580)

| Model & Input Path | Measured Network Size | Prepare | Network (L0) | Recover | Total GPU Chain | v0.8.1 vs v0.8 Bit-Exact | Min PSNR vs v0.7.3 | Min SSIM |
| --- | --- | ---: | ---: | ---: | ---: | :---: | ---: | ---: |
| **Full `1280×720` Native** | `1280×720` | `0.071 ms` | `8.735–8.858 ms` | `0.059 ms` | **`9.105–9.397 ms`** | `7/7` (`0 FP16 ULP`) | `73.784 dB` | `0.999979` |
| **Small `1280×720` Native** | `1280×720` | `0.072 ms` | `5.076–5.092 ms` | `0.058 ms` | **`5.462–5.515 ms`** | `7/7` (`0 FP16 ULP`) | `80.915 dB` | `0.999992` |
| **Full `1920×1080` Native** | `1920×1080` | `0.221 ms` | `18.407–18.617 ms` | `0.199 ms` | **`19.284–19.425 ms`** | `7/7` (`0 FP16 ULP`) | `74.913 dB` | `0.999981` |
| **Small `1920×1080` Native** | `1920×1080` | `0.221 ms` | `11.076–11.123 ms` | `0.198 ms` | **`11.735–11.770 ms`** | `7/7` (`0 FP16 ULP`) | `80.854 dB` | `0.999992` |
| **Full `2560×1440` Native** (`v0.8.1` baseline) | `2560×1440` | — | — | — | **`32.666–32.978 ms`** | `7/7` (`0 FP16 ULP`) | — | — |
| **Small `2560×1440` Native** (`v0.8.1` baseline) | `2560×1440` | — | — | — | **`20.011–20.127 ms`** | `7/7` (`0 FP16 ULP`) | — | — |
| **Full `2560×1440 → 720p`** (`v0.8.1`) | `1280×720` | `0.466 ms` | — | `0.374 ms` | **`9.804 ms`** | `7/7` (`0 FP16 ULP`) | `77.993 dB` | `0.999988` |
| **Small `2560×1440 → 720p`** (`v0.8.1`) | `1280×720` | `0.467 ms` | — | `0.373 ms` | **`6.127 ms`** | `7/7` (`0 FP16 ULP`) | `80.310 dB` | `0.999992` |
| **Full / Small `2560×1440 → 600p`** | `1067×600` | — | — | — | Host passed | `7/7` (`0 FP16 ULP`) | — | — |
| **Full / Small `2560×1440 → 900p`** | `1600×900` | — | — | — | Host passed | `7/7` (`0 FP16 ULP`) | — | — |
| **Full / Small `1920×1080 → 600p`** | `1067×600` | — | — | — | Host passed | `7/7` (`0 FP16 ULP`) | — | — |

> Note: `v0.7.3` restricted selectable heights to `{0, 360, 480, 540, 720}`, so `600p` and `900p` free-height cases were bit-verified against `v0.8` (`42/42` frames exact, `0 FP16 ULP`).

### 2. v0.8.1 Scale Shader & Chain Speedup (Arc B580 `1440p → 720p`)

| Model | Stage | v0.8 ms | v0.8.1 ms | Delta |
| --- | --- | ---: | ---: | ---: |
| **Full** | Prepare | `0.767` | `0.466` | **`-39.3%`** |
| **Full** | Recover | `1.335` | `0.374` | **`-72.0%`** |
| **Full** | Total GPU Chain | `11.008` | `9.804` | **`-10.9%`** |
| **Small** | Prepare | `0.766` | `0.467` | **`-39.1%`** |
| **Small** | Recover | `1.328` | `0.373` | **`-71.9%`** |
| **Small** | Total GPU Chain | `7.592` | `6.127` | **`-19.3%`** |

### 3. Lifecycle, Pacing & Live Capture Checks (Arc B580)

- **Lifecycle Matrix**: `6/6` passed (`Full→Small`, `Small→Full`, `Full resize 720p→540p→720p`, `Small resize`, command-list replay, local structure & `1–4×` residual extrapolation).
- **Synthetic Concurrent Pacing** (Arc B580, ~`7 ms` scene load, 120 frames, `CPU Event + per-slot buffer isolation`):
  - **Small (default candidate)**: **`79.54 FPS`** (`12.572 ms` avg, `p95 12.809 ms`, `p99 12.941 ms`, 0 UI extra) / **`76.86 FPS`** (`13.011 ms` avg, `p95 13.348 ms`, `p99 13.449 ms`, 2 UI extra), max gate `39.791 ms`, `0` spikes `>100 ms`, `0` bypasses.
  - **Full**: **`60.61 FPS`** (`16.499 ms` avg, 0 UI extra) / **`60.34 FPS`** (`16.572 ms` avg, 2 UI extra), `0` spikes `>100 ms`.
  - *Scope note: Synthetic workloads exclude live swapchain Present, XeFG, and game scenes.*
- **First-Round External Capture Live Check** (Arc B580, driver `32.0.101.9150`, `1280×720 @ 30 FPS SDR`, custom OptiScaler + `310.8.0.0 Full` + XeFG):
  - **WGC** keyed-mutex fix sustained ~`30 FPS` output (`300` DXGI presents over a 5 s steady window, exit code `0`) with `Insert` menu, NR Full, and XeFG active; **OBS** capture automatically fell back to WGC when resized from `1280×720` to `960×540` with AMD Optical Flow rebuild (exit code `0`).
- **Remaining Validation**: Full in-game DX12 gameplay benchmarks with the latest suite, ReShade cross-API paths, Vulkan Layer live runs, and live player hotkey testing remain to be verified locally after importing dependencies.

---

## NR Controls & Tested Game References

- Supports **Full** (`310.8.0.0` / `310.9.16.0`) and **Small** (`310.9.16.0`), native or free-height internal processing (`NR → SR`), Classic/Natural/Cinematic styles, and **1–4× residual extrapolation**.

Reference DX12 rendering executables tested in earlier `v0.7.3` / `v0.4.0` releases ([full guide](INSTALL.md)):

| Game | Rendering Executable |
| --- | --- |
| Where Winds Meet CN | `Engine/Binaries/Win64rh/yysls.exe` |
| Cyberpunk 2077 | `bin/x64/Cyberpunk2077.exe` |
| The Witcher 3 next-gen | `bin/x64_dx12/witcher3.exe` |

---

## Special Thanks, References & Dependencies

This project stands on the shoulders of many open-source projects, authors, and community creators. We gratefully acknowledge every upstream reference, dependency, and contributor below:

### Community Creators & Special Thanks
- **Bilibili creators 「未完灬丶待續」 and 「政宗SAMA」**: Special thanks for community testing, technical inspiration, workflow validation, and sharing feedback.
- **nitec — FSR4 INT8 - XMX Edition** (OptiScaler Discord `support` section): Special thanks to original author **nitec** for the Intel Arc XMX FSR 4 INT8 build (not redistributed in clean releases; obtain from the original thread and import locally).
- **Community Arc B390 (`Xe3 / PTL`) contributors**: Thanks for Arc B390 hardware kernel bring-up and verification.

### DLSS 5 Neural Rendering & OptiScaler Host Core References
- **[mochizuki0323 (Mochizuki / 望月) — DLSSNR-AMD](https://github.com/mochizuki0323/DLSSNR-AMD)** (MIT): Core architectural reference for model extraction/unpacking, Swin/Attention/FFN/DS/UPS network organization, and producer-consumer tensor layouts.
- **[TheAutomatic — dlss-5-amd-project](https://github.com/TheAutomatic/dlss-5-amd-project)** (GPL-3.0; upstream chain also credits **OptiScaler**, **Dagherbou**, **wilsjo2**, **MatheusGViana**, and **neural-amd-opti**): Base for the DX12 universal bridge host, input contracts, resource lifecycle, queue submission, and in-game menu.
- **[lmxxf (Kien) — dlss5-on-amd-9070xt-porting](https://github.com/lmxxf/dlss5-on-amd-9070xt-porting)** (MIT): Reference for multi-pass history handling, input/output codec design, and native rendering path exploration.
- **[cdozdil & OptiScaler Team — OptiScaler](https://github.com/optiscaler/OptiScaler)** (GPL-3.0): Native DX12 upscaler/FG middleware foundation and Wiki game compatibility knowledge base.
- **[janblade — OptiScaler-F5-DLSSNR-Multipass](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass)** (GPL-3.0): Upstream OptiScaler DLSS NR Multipass fork reference.
- **[FakeMichau & OptiScaler Team — fakenvapi](https://github.com/optiscaler/fakenvapi)** (MIT): Optional NVAPI / Reflex emulation companion for non-NVIDIA GPUs (Intel Arc / AMD).
- **[Overclockers — OptiScaler-Releases (`amd_spoofing_enhance_0.0.1` / `AmdSpoofing.asi`)](https://github.com/Overclockers/OptiScaler-Releases/releases/tag/amd_spoofing_enhance_0.0.1)**: Enhanced Registry / User32 / SetupDi / D3DKMT GPU spoofing ASI plugin base (adapted locally for Intel `0x8086` source vendor).
- **[Nukem9 — dlssg-to-fsr3](https://github.com/Nukem9/dlssg-to-fsr3)** (GPL-3.0): Community DLSS-G frame generation replacement ecosystem reference.

### Unified DX12 Presenter, Capture, ReShade & UI Stack
- **[MK-JH (`tegraultra`) — OptiCaptureHost](https://github.com/tegraultra/OptiCaptureHost)** (GPL-3.0): External host and cross-process frame consumer foundation.
- **[Blinue — Magpie](https://github.com/Blinue/Magpie)** & **[SAOG0721 — Magpie Experimental](https://github.com/SAOG0721/Magpie)** (GPL-3.0): Window capture pacing, duplicate-frame detection, and guidance pipeline design references.
- **[Patrick Mours (`crosire`) — ReShade](https://github.com/crosire/reshade)** (BSD-3-Clause) & **[crosire/reshade-shaders](https://github.com/crosire/reshade-shaders)**: Cross-API (DX9/10/11/12/Vulkan) Add-on SDK API and common shader ecosystem.
- **[Omar Cornut (`ocornut`) — Dear ImGui](https://github.com/ocornut/imgui)** (MIT): In-game real-time control panel and telemetry HUD inside the unified native DX12 Presenter.
- **[Tsuda Kageyu — MinHook](https://github.com/TsudaKageyu/minhook)** (including HDE32/64 by **Vyacheslav Patkov**, BSD-2-Clause): Lightweight x64/x86 API hooking library.
- **[vortigern11 — vort_Shaders (`vort_Motion.fx`)](https://github.com/vortigern11/vort_Shaders)**: ReShade optical flow motion-vector shader, paired with AMD Optical Flow for live dual optical-flow switching.
- **[4lex4nder — ReshadeEffectShaderToggler (REST)](https://github.com/4lex4nder/ReshadeEffectShaderToggler)** & **[Frans Bouma (`FransBouma`) — ShaderToggler](https://github.com/FransBouma/ShaderToggler)**: Optional HUD/UI masking add-on ecosystem.
- **[GitHub Primer — Octicons](https://primer.style/foundations/icons)** (MIT): Launcher UI icon mark.

### RE Engine Native Integration Ecosystem
- **[praydog — REFramework](https://github.com/praydog/REFramework)** & **[TheRazerMD — REFramework (`pd-upscaler`)](https://github.com/TheRazerMD/REFramework)** (MIT): Native color, depth, motion-vector, and jitter feed for RE2 / RE3 / RE4 / RE7 / RE8 / DMC5.
- **[PureDark — UpscalerBasePlugin (`PDPerfPlugin.dll`)](https://www.nexusmods.com/site/mods/502)**: TemporalUpscaler bridge compatibility ecosystem for Capcom RE Engine titles.

### Low-Level Graphics, Upscaling / FG SDKs, Translation & Media Tools
- **[Intel — XeSS / XeFG / XeLL SDK](https://github.com/intel/xess)** (Intel Simplified Software License) & **[oneAPI Level Zero](https://github.com/oneapi-src/level-zero)** / **Intel oneAPI DPC++ ESIMD / IGC**: XeSS 2 SR, XeFG 2×/3×/4× FG, XeLL low-latency, Intel VSR, and Level Zero ESIMD AOT runtime stack.
- **[AMD GPUOpen — FidelityFX SDK v2.3.0](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)** (MIT): AMD FidelityFX Optical Flow guidance and FSR 1/3/4 SDK headers & interfaces.
- **[NVIDIA — DLSS](https://github.com/NVIDIA/DLSS)** & **[NVIDIAGameWorks — Streamline](https://github.com/NVIDIAGameWorks/Streamline)** (NVIDIA RTX SDK License / MIT): DLSS & Streamline interface contracts and model container specifications (no NVIDIA binaries or model weights are redistributed in the clean release).
- **[doitsujin (Philip Rebohle) — DXVK](https://github.com/doitsujin/dxvk)** (Zlib): DirectX 9 to Vulkan translation for the unified DX12 pipeline.
- **[Khronos Group — Vulkan-Loader](https://github.com/KhronosGroup/Vulkan-Loader)** & **[Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers)** (Apache-2.0): Process-local Vulkan layer loading and headers.
- **[OBS Project — OBS Studio](https://github.com/obsproject/obs-studio)** (GPL-2.0) & **[gggz114514-oss — XeSS-Realtime-Toolbox](https://github.com/gggz114514-oss/XeSS-Realtime-Toolbox)**: Dedicated portable OBS capture bridge (`xess-obs-bridge.dll`).
- **[clsid2 — MPC-HC](https://github.com/clsid2/mpc-hc)** (GPL-3.0): Built-in enhanced video player base.

See [LICENSES.md](LICENSES.md), [source/intel-nr-suite/THIRD-PARTY-NOTICES.txt](source/intel-nr-suite/THIRD-PARTY-NOTICES.txt), and [AMD Attribution](docs/optimization/AMD-ATTRIBUTION.md) for full license boundaries. Community projects are independent and not affiliated with or endorsed by hardware vendors; clean releases do not redistribute third-party binaries, external shaders, or model weights.

---
## Earlier Releases & Historical Screenshots (v0.7.x / v0.4.0)

- Release history: [v0.7.3 preview](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.7.3) · [v0.7.2 release](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/archive-v0.7.2-controls) · [v0.4.0 release](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.4.0-dx12) · [Iteration archive](docs/ITERATION-ARCHIVE.md) · [Source snapshots](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/tree/archive/iterations-20261107)

### Historical v0.7.2 Installer & Witcher 3 Extrapolation Previews

![Bilingual installer rendered from the v0.7.2 package](docs/images/installer-v0.7.2.png)

| Model | One layer (1×) | Two layers (2×) |
| --- | --- | --- |
| Full | ![Full 1×](docs/images/witcher3-v072-full-1x.png) | ![Full 2×](docs/images/witcher3-v072-full-2x.png) |
| Small | ![Small 1×](docs/images/witcher3-v072-small-1x.png) | ![Small 2×](docs/images/witcher3-v072-small-2x.png) |

---

## Development & Diagnostics

- [Full Optimization History (Vulkan → ESIMD)](docs/optimization/FULL-HISTORY.md) · [Intel NR Suite Source & Build Guide](source/intel-nr-suite/README.md) · [DX12 Host Source & Build](docs/DX12-DEVELOPMENT.md) · [Small GPU-hang Investigation](docs/optimization/SMALL-GPU-HANG-20261103.md) · [Iteration Archive](docs/ITERATION-ARCHIVE.md) · [Porting](PORTING.md) · [Recovery](docs/RECOVERY.md) · [Index](docs/INDEX.md)

Use the diagnostic ZIP export route (or legacy `Collect-Logs.cmd`) to collect logs locally for troubleshooting. Logs are never uploaded automatically and contain no game saves or captured frames.
