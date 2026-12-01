# Intel NR DX12 `v0.9.3` for Arc B390 (`0x8086:0xB080`, Panther Lake / Xe3)

> **Build ID**: `intel-nr-dx12-v0.9.3-b390` (B390/PTL ESIMD AOT), `intel-nr-dx12-v0.9.3-bmg` (BMG), `intel-nr-dx12-v0.9.3-xe` (Xe)
> **目标**：在不改变 **100% 无损逐位等价精度**（vs `v0.9.2` / `v0.8.7`）的前提下，解决 Level Zero + DX12 并发调度挂起并提升并发步调吞吐，同时叠加经过严格 A-B-B-A 消融验证的自适应 2D Workgroup Swizzle。

---

## 一、相对 `v0.9.2` 的核心改动（保留项）

1. **Level Zero 运行时默认调度与双路同步修复** (`bridge-v081/engine.cpp`, `stage2.cpp`, `recorded_stage2.hpp`, `frozen_runner.inc`)
   - 默认启用安全并发组合：`NR_V08_L0_RESIDENT=1`、`NR_V08_L0_IMM=1`（Immediate CommandList）。
   - 关闭已实测会在 `extra=2` DX12 并发压力下触发 WDDM Hang / 25s 超时的特性：`NR_V08_L0_COMPRESS=0`、`NR_V08_L0_HIGH_PRIO=0`（仍可通过环境变量按需覆盖）。
   - 修复 `~Engine()` 析构路径：同时对 `gpu.imm_list`（`fnCmdListHostSync`）与 `gpu.queue` 执行 host synchronize，杜绝多轮推理/切换分辨率或卸载时的悬空异步任务挂起。
   - **并发 Pacing 实测对比** (`concurrent_pacing_bench.exe`, 120 帧):
     - `l0_off`: `extra_0 = 42.28 FPS (2838.09 ms)`, `extra_2 = HANG_25S`
     - `v0.9.3` (`RESIDENT=1, IMM=1`): `extra_0 = 47.35 FPS (2534.15 ms)` (`+12.0%`), `extra_2 = 48.16 FPS (2491.45 ms)`（零挂起）
     - `TestKit` (`Run-B390-TestSuite-Fixed.ps1 -Suite all`) Pacing: `extra=0` **`48.6701 FPS` (`2465.58 ms`, `bypass=0`)**，`extra=2` **`47.4235 FPS` (`2530.39 ms`, `bypass=0`)**。

2. **自适应 2D Workgroup Swizzle（仅针对 `>=720p` 门控启用）** (`native.hpp`, `vit.hpp`)
   - 在 `Dense<0>`、`DenseN16`（`group_range(0) >= 8u`）及 `VitQkv`（`group_range(0) >= 12u`）启用 `swizzle_mn<4>`，提升跨 Tile / Slice 访问时的 L3 局部性：
     - `720p/1080p` 下 `ViT` 阶段快 **`5% ~ 7%`**（`-0.12 ~ -0.40 ms`）；
     - `960x600`（`group_range(0)` 低于阈值）保持线性调度，避免小分辨率产生无谓开销。

---

## 二、未合入的 M1 / M2 消融实验结论（严格对照回滚）

本版基于严格 **A-B-B-A 消融 + 零 GRF spill 硬门控 (`max_grf=128, spills=0, private=0`)** 验证并干净回滚了所有负向或无收益 Kernel 改动：
- `L2::uncached`：整体回退 `-9% ~ -22.7%`，已回滚，维持 `L1::cached + L2::cached`。
- `L1::streaming + L2::cached`：Lossy/ViT 回退 `-1.06% ~ -1.48%`（丢失 workgroup 内权重 L1 复用），已回滚。
- **M2-A (`history5` 2D load + SLM)**：仅省 `~0.03 ms`（`Front+Tail` 近 `90%` 耗时在 `C==32` transformer 本身），且在 `frame-1` 引入 133 处 1-FP16-ULP 稀疏差异（PSNR `109~114 dB`），已回滚以保持 `PSNR=inf`。
- **M2-B (`C==256` `u8` 打包 + SLM)**：虽逐位无损但 `full` 慢 `+0.78 ms`（`C==256` 本身 `~120~255 KB` 已常驻 16 MiB L3），已回滚。
- **M2-C (`ResidentBody<32>` `pw=4`/`pw=2`/去 SLM 展宽)**：`pw=4` 回退 `+0.2~1.0 ms`，`pw=2` 在 `960x600` 回退 `-1.72%`，去 SLM 为中性（`±0.005 ms`），已回滚。

结论：在 **100% 无损 FP16/E4M3 ESIMD** 约束下，当前 B390 单帧 Kernel 已接近硬件吞吐上限；`v0.9.3` 将无损端到端稳健性与并发步调吞吐推进到最优状态，后续更高帧率将由有损加速（`NR_FIXP + NR_VOMERGE + cubic→ReLU` 图 Refit）开启独立极速档。

---

## 三、全项验证门控结果

### 1. 寄存器审计（零溢出门控）
- `small`: **`kernels=57, max_grf=128, spills=0, private=0`**
- `full`: **`kernels=55, max_grf=128, spills=0, private=0`**

### 2. 逐位无损等价性（vs `v0.9.2`，`IO16=0` 与 `IO16=1`，`f0` & `f1`）
- `small` & `full` 在 `IO16=0` 与 `IO16=1` 双模式下均实现 **`bit_exact=True, psnr_db=inf, max_abs=0.0`**。

### 3. Tomb Raider 画质验证（vs RTX 5090 参考）
| 模型 | 分辨率 | vs NV PSNR | SSIM | <=1step | vs `v0.9.2` 漂移 |
| --- | --- | --- | --- | --- | --- |
| `full` | 1920x1080 | **45.3189 dB** | 0.996137 | 65.24% | **0.0000 dB** |
| `full` | 2560x1440 | **48.1117 dB** | 0.996838 | 80.57% | **0.0000 dB** |
| `full` | 3840x2160 | **48.8859 dB** | 0.996989 | 84.65% | **0.0000 dB** |
| `small` | 1920x1080 | **49.1745 dB** | 0.997054 | 85.88% | **0.0000 dB** |
| `small` | 2560x1440 | **49.1263 dB** | 0.996822 | 85.49% | **0.0000 dB** |
| `small` | 3840x2160 | **49.9182 dB** | 0.997092 | 89.45% | **0.0000 dB** |

### 4. `TestKit -Suite all` 全量通过 (`OVERALL PASSED = True`)
- Probe / Offline (`small` 107 passes, `full` 217 passes, component-self-test) 全部 `True`
- DX12 端到端全分辨率链路 (`720p`, `1080p`, `1440p->720/600/900`, `1080p->600`) 全部 `pass=True`
- Lifecycle（`life-full-to-small`, `life-small-to-full`, `life-resize-full`, `life-resize-small`, `life-replay`, `life-structure-sweep`）全部 `pass=True`
- Pacing 并发基准：`extra=0` **`48.6701 FPS`** (`elapsed=2465.58 ms, bypass=0`)；`extra=2` **`47.4235 FPS`** (`elapsed=2530.39 ms, bypass=0`)
- 详细报告：`results/20261128-232030/report.json`

### 5. 紧邻 A-B-B-A 性能参考（`bench_final_v093_v093.json`, `v0.9.3` vs `v0.9.2`）
- `small 960x600`: `7.866 -> 7.988 ms` (`125.2 FPS`, `ViT 1.752 -> 1.730 ms`)
- `small 1280x720`: `12.235 -> 12.013 ms` (`83.2 FPS`, `+1.81%`)
- `small 1920x1080`: `26.601 -> 26.907 ms` (`37.2 FPS`, `FT 6.906 -> 6.630 ms`)
- `full 1280x720`: `20.000 -> 20.229 ms` (`49.4 FPS`)
- `full 1920x1080`: `42.020 -> 42.044 ms` (`23.8 FPS`, `FT 7.103 -> 6.783 ms`)

---

## 四、核心二进制文件 SHA-256 校验

| 文件 | 大小 (Bytes) | SHA-256 |
| --- | ---: | --- |
| `nrvk_bridge.dll` | 657,408 | `B602D5709B55A20507040E3E77D33501A486FC04A812103647D52C2E04C08C3F` |
| `nr-intel/full/nrvk_bridge.dll` | 657,408 | `B602D5709B55A20507040E3E77D33501A486FC04A812103647D52C2E04C08C3F` |
| `nr-intel/full/ptl.zebin` | 2,899,904 | `36AD58BCDE711BD7E5DD0B8DCC77CD3568DD1067EABBE6D1A7D52DD47CCE6B51` |
| `nr-intel/full/bmg.zebin` | 2,924,672 | `7B2806AC9F6BC33CB20CBB421F1E6F29BB887E16B5B2FB41C38F0BC5E6FAD83A` |
| `nr-intel/full/kernels.spv` | 1,255,836 | `66F7D7E7326BEC0B4AA291BFF75A6B2862A6747A9CAEDF6F9B844E4EDF24114C` |
| `nr-intel/small/nrvk_bridge.dll` | 681,472 | `1C09FFBE26517F99EA6754332020C3E1DB6D06FCABBEC430D181D89393BEF8B8` |
| `nr-intel/small/ptl.zebin` | 2,735,864 | `263895E111183377994F7E283E3EB0AE0B849C95CB96BE79C0C3C0E0064FE2EB` |
| `nr-intel/small/bmg.zebin` | 2,759,928 | `89BD56EF149434A792BF7EDB4DFC2C6EE4616677014DD0E751ABC46CE3041833` |
| `nr-intel/small/kernels.spv` | 1,134,460 | `FB75006151DCC5324E6D649A897238EDFB007D4ADAA404A5D45A418A6B8F0DE9` |
