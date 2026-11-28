# Intel DLSS5 NR — DX12 Universal

**[v0.8.0-suite preview](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.8.0-suite)** introduces the **Intel NR Suite** clean local-import candidate: adds the `Intel-NR-Manager.cmd` graphical game/player scanner & manager, multi-route installation/rollback (`optiscaler`, `reshade`, `vulkan`, `dx9`, `capture`), and the built-in enhanced video player (MPC-HC + ReShade + `OptiHost` with root-window focus matching and direct `Insert` / `Ctrl+Shift+F10` menu-key delivery fixes). Both the release archive and added source tree ship zero third-party binaries and zero model weights; external dependencies are imported locally at runtime. See [source/intel-nr-suite/README.md](source/intel-nr-suite/README.md).

**[v0.7.3 preview](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.7.3)** fixes the B580-only NR device check. Arc B570 has been verified in user testing. The unified installer adds a standalone **Test Offline NR** button for Full and Small.

Vulkan NR Full and Small for Intel Arc, integrated into OptiScaler. The current pre-release is **v0.7.2** and includes FSR XMX and frame generation dependencies.

[Download v0.7.2 ZIP](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/download/archive-v0.7.2-controls/Intel-NR-Unified-v0.7.2-controls.zip) · [Release notes](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/archive-v0.7.2-controls) · [中文说明](README.zh-CN.md)

## Install and uninstall

1. Fully extract the ZIP and exit the game.
2. Open **Setup.cmd** and select the game's DX12 rendering executable. Enhanced ASI is the default. Built-in spoofing is also available with the same host and models.
3. Select **Inspect & Install** and review the confirmation. For removal, use **Inspect & Uninstall** in the same window. The completion dialog shows the backup and log folder under `intel-nr-backups`.
4. Launch the game, enable upscaling and press **Insert** for the Intel NR panel.

Windows 10/11 x64 and a compatible Intel GPU driver are required. The measured platform is Arc B580. [Full installation guide](INSTALL.md)

| Game | Rendering executable |
| --- | --- |
| Where Winds Meet CN | `Engine/Binaries/Win64rh/yysls.exe` |
| Cyberpunk 2077 | `bin/x64/Cyberpunk2077.exe` |
| The Witcher 3 next-gen | `bin/x64_dx12/witcher3.exe` |

These three games were tested with the earlier host and routing. Other DX12 games can be selected. The v0.7.2 host build and installer checks passed. In-game verification of the updated controls is pending.

## NR controls

Choose Full or Small and native, 720p, 540p, 480p or 360p NR processing. The default is Full, native and Classic. Enable **Residual extrapolation**, enter a multiplier from **1 to 4** and press Enter. Fresh settings prefill 2 and start with extrapolation off. Save settings to retain both values.

The installer includes the matched host, Vulkan runtime, model assets and SR/FG dependencies. [Third-party notices](LICENSES.md)

## Versions and source

The archive contains each version's installer, matching source materials and verification status. The repository's root `Install-NR.cmd` uses the pinned v0.4.0 package.

[Iteration archive](docs/ITERATION-ARCHIVE.md) · [Source snapshots](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/tree/archive/iterations-20261107) · [v0.4.0 release](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/v0.4.0-dx12)

## Special thanks: two AMD community projects

- **[mochizuki0323 / DLSSNR-AMD (望月)](https://github.com/mochizuki0323/DLSSNR-AMD)**: model unpacking, network organization, producer/consumer layouts and input-processing reference for the Vulkan backend.
- **[TheAutomatic / dlss-5-amd-project](https://github.com/TheAutomatic/dlss-5-amd-project)**: the OptiScaler host, game input contracts, submission/resource lifetime and panel integration used as the base of this universal bridge.

Their licenses remain distinct: MIT for the Mochizuki source, GPL-3.0 for the derived OPT host, and each dependency’s own terms. This is a community project, with no AMD/Intel/NVIDIA endorsement. [Attribution](docs/optimization/AMD-ATTRIBUTION.md).

## v0.7.2 installer preview

![Bilingual installer rendered from the v0.7.2 package](docs/images/installer-v0.7.2.png)

The Witcher 3 Small, NR off and Full screenshots are from the v0.4.0 period, with frame generation disabled. [Historical comparison](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/blob/eaf0ce5acab9cc51b4e02bb06a0ac9480cab5225/README.md#the-witcher-3-comparison)

## The Witcher 3 DX12 extrapolation comparison

User-provided v0.7.2 gameplay screenshots. One layer uses 1× residual and two layers use 2× extrapolation. Each runs one NR inference. FPS overlays show instantaneous readings.

| Model | One layer (1×) | Two layers (2×) |
| --- | --- | --- |
| Full | ![Full 1×](docs/images/witcher3-v072-full-1x.png) | ![Full 2×](docs/images/witcher3-v072-full-2x.png) |
| Small | ![Small 1×](docs/images/witcher3-v072-small-1x.png) | ![Small 2×](docs/images/witcher3-v072-small-2x.png) |

## Offline validation of the models included in v0.7.2

Arc B580 at 1280×720 NR input. These are November 6 paired GPU timings against each model's own previous build.

| Model | Including history | Standard GPU interval |
| --- | --- | --- |
| Sealed Full `62d438f6` | 15.0367 → 15.0030 ms | 14.9603 → 14.9961 ms |
| Bundled Small `3b35fb14` | 10.3179 → 8.9284 ms | 10.1643 → 8.9208 ms |

The bundled Full is the older CRT compatibility build `7fc56d5a`. All 35 frames across five media cases matched the sealed build bit for bit. Separate performance measurements for the compatibility build and in-game frame rates are pending. The ZIP contains the validation reports under `VALIDATION/FP16-Next`. [v0.7.2 release](https://github.com/gggz114514-oss/intel-dlss5nr-dx12/releases/tag/archive-v0.7.2-controls)

## Development and diagnostics

[Source/build instructions](docs/DX12-DEVELOPMENT.md) · [Small GPU-hang investigation](docs/optimization/SMALL-GPU-HANG-20261103.md) · [Current packages and source](docs/ITERATION-ARCHIVE.md) · [Other-game integration](PORTING.md) · [Experiment tools](tools/experiments/README.md) · [Recovery](docs/RECOVERY.md) · [Index](docs/INDEX.md)

Run **Collect-Logs.cmd** to export diagnostics locally. Review the archive before sharing it; include GPU/driver, game, model, NR resolution and reproduction steps. No automatic upload, saves or captured frames are included.
