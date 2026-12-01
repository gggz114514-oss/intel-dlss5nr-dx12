# Licenses, provenance and special thanks

## Two AMD community projects that made this work possible

### Mochizuki / 望月 — DLSSNR-AMD

[mochizuki0323/DLSSNR-AMD](https://github.com/mochizuki0323/DLSSNR-AMD), **MIT**, Copyright (c) 2026 mochizuki0323. This is a community project, not an AMD vendor SDK.

The Vulkan backend substantially references its model extraction and unpacking, network structure, attention/FFN/DS/UPS organization, producer-consumer layouts and input processing. The original MIT notice is retained in the root license and `third_party/dlssnr_amd_model_tools/LICENSE`. Tool/profile provenance is in `third_party/dlssnr_amd_model_tools/PROVENANCE.json`; it does not imply every later shader experiment came from the same tool snapshot.

### Intel NR Suite (`source/intel-nr-suite/`)

`source/intel-nr-suite/` contains the standalone clean local-import integration suite (`presenter/`, `host/`, `capture/`, `guidance/`, `reshade/`, `package/`, `verification/`). Its host, capture, and guidance modules derive from **OptiCaptureHost** (MK-JH / tegraultra), **Magpie** (Blinue), **Magpie Experimental** (SAOG0721), and related integration code under **GNU GPL-3.0** ([source/intel-nr-suite/LICENSE](source/intel-nr-suite/LICENSE)), alongside **Dear ImGui** (Omar Cornut, MIT), **ReShade SDK** headers/interfaces (Patrick Mours / crosire, BSD-3-Clause), **AMD FidelityFX Optical Flow v2.3.0** (MIT), and **MinHook** (Tsuda Kageyu / HDE by Vyacheslav Patkov, BSD-2-Clause). Full third-party attributions and license texts are in [source/intel-nr-suite/THIRD-PARTY-NOTICES.txt](source/intel-nr-suite/THIRD-PARTY-NOTICES.txt) and [source/intel-nr-suite/host/NOTICE.md](source/intel-nr-suite/host/NOTICE.md). Proprietary NVIDIA NGX SDK headers (`host/include/ngx/`), third-party build SDKs (`presenter/third_party/`, `build-deps/`), and all external binaries/shaders/model weights are excluded from Git and supplied locally by the user.

### Additional Ecosystem Projects & Community Credits (Local-Import / Reference Only — Not Redistributed in Git or Clean ZIP)

The clean release references or integrates with — and gratefully credits — the following independently obtained community, creator, and vendor projects:
- **nitec — FSR4 INT8 - XMX Edition** (OptiScaler Discord `support` section), **Bilibili creators 「未完灬丶待續」 & 「政宗SAMA」**, and community **Arc B390 (`Xe3 / PTL`)** contributors.
- **[cdozdil & OptiScaler Team — OptiScaler](https://github.com/optiscaler/OptiScaler)** (GPL-3.0), **[janblade/OptiScaler-F5-DLSSNR-Multipass](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass)** (GPL-3.0), **[lmxxf (Kien) / dlss5-on-amd-9070xt-porting](https://github.com/lmxxf/dlss5-on-amd-9070xt-porting)** (MIT), **[FakeMichau & OptiScaler Team — fakenvapi](https://github.com/optiscaler/fakenvapi)** (MIT), **[Overclockers/OptiScaler-Releases (`amd_spoofing_enhance_0.0.1`)](https://github.com/Overclockers/OptiScaler-Releases/releases/tag/amd_spoofing_enhance_0.0.1)**, and **[Nukem9/dlssg-to-fsr3](https://github.com/Nukem9/dlssg-to-fsr3)** (GPL-3.0).
- **[praydog/REFramework](https://github.com/praydog/REFramework)** & **[TheRazerMD/REFramework](https://github.com/TheRazerMD/REFramework)** (`pd-upscaler`, MIT) and **[PureDark UpscalerBasePlugin](https://www.nexusmods.com/site/mods/502)** — Capcom RE Engine native color/depth/MV/jitter integration.
- **[vortigern11/vort_Shaders](https://github.com/vortigern11/vort_Shaders)** (`vort_Motion.fx`), **[crosire/reshade-shaders](https://github.com/crosire/reshade-shaders)**, **[4lex4nder/ReshadeEffectShaderToggler (REST)](https://github.com/4lex4nder/ReshadeEffectShaderToggler)**, and **[FransBouma/ShaderToggler](https://github.com/FransBouma/ShaderToggler)** — ReShade optical flow and HUD masking ecosystem.
- **[Intel XeSS / XeFG / XeLL SDK](https://github.com/intel/xess)**, **[oneAPI Level Zero](https://github.com/oneapi-src/level-zero)**, **[AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)** (MIT), **[NVIDIA/DLSS](https://github.com/NVIDIA/DLSS)**, **[NVIDIAGameWorks/Streamline](https://github.com/NVIDIAGameWorks/Streamline)** (MIT), **[doitsujin/dxvk](https://github.com/doitsujin/dxvk)** (Zlib), **[KhronosGroup/Vulkan-Loader](https://github.com/KhronosGroup/Vulkan-Loader)** & **[Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers)** (Apache-2.0), **[OBS Studio](https://github.com/obsproject/obs-studio)** (GPL-2.0), **[gggz114514-oss/XeSS-Realtime-Toolbox](https://github.com/gggz114514-oss/XeSS-Realtime-Toolbox)**, **[clsid2/mpc-hc](https://github.com/clsid2/mpc-hc)** (GPL-3.0), and **[GitHub Primer Octicons](https://primer.style/foundations/icons)** (MIT).
### TheAutomatic — dlss-5-amd-project

[TheAutomatic/dlss-5-amd-project](https://github.com/TheAutomatic/dlss-5-amd-project), **GPL-3.0** host and adapters. The Intel OPT integration is a derivative of this project, pinned to `dd542eb28006a27cba37ba86c37dbd022bdba9a5`.

Its host, menu, input contracts, queue/submission and resource retirement work form the base for the universal bridge. Modified source is in `source/optiscaler-overlay`; the exact unchanged source is restored from the pinned upstream commit. The overlay includes the full GPL and unchanged upstream NOTICE. The upstream chain also credits OptiScaler, Dagherbou, wilsjo2, MatheusGViana and neural-amd-opti; those credits remain intact.

## Scope of the root MIT license

The root MIT license covers the project contributions designated as MIT and retains Mochizuki's copyright. **It does not override GPL-3.0 for the derived OptiScaler host**, other third-party notices, or model/library terms.

The compiled host in the release is accompanied by its GPL source overlay, pinned base and build instructions. The release ZIP includes SOURCE-LICENSES with the project MIT license, upstream GPL, NOTICE and source links; dependency notices are under payload/Licenses.

## Model data and external libraries

NVIDIA model data, Intel/AMD super-resolution and frame-generation libraries, FSR XMX, Microsoft runtime/compiler components and other dependencies retain their respective licenses. The project MIT license does not relicense these binaries or grant model rights. The complete user installation bundle is a Release asset; model data and compiled libraries are not committed to Git history. Keep all supplied notices when repackaging and consult the applicable upstream terms for each component.

Khronos headers/glslang and the build SDKs remain external development dependencies. Microsoft VC++ prerequisites are downloaded from Microsoft and signature-verified when needed.

## Screenshots

The ten user-supplied PNGs in docs/images are documentation illustrations. Game and third-party visual rights remain with their owners. Captured inputs, private logs, GPU dumps and local test outputs are not published in the source repository.

No vendor endorsement is asserted. [Detailed migration boundaries](docs/optimization/AMD-ATTRIBUTION.md).
