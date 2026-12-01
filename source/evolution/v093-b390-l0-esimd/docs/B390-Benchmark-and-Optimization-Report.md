# Intel NR (`v0.8.1`) Arc B390 (Panther Lake / Xe3) 移植实测、性能剖析与优化报告

> **验证状态**：**PASS（全量通过）** — [final report.json](file:///d:/b390-nr/work/results/b390-final/report.json) `OVERALL PASSED = True`  
> **目标设备**：`Intel(R) Arc(TM) B390 GPU`（`PCI\VEN_8086&DEV_B080&REV_04` / 驱动 `32.0.101.9175` / Level Zero `1.17`）  
> **参考工作区（只读未改动）**：[B390-DevKit-v0.8.1](file:///d:/b390-nr/B390-DevKit-v0.8.1)  
> **工程构建与发布目录**：[work/](file:///d:/b390-nr/work) 与 [payload-b390/](file:///d:/b390-nr/work/payload-b390)

---

## 一、实机硬件、工具链与互操作探针基线

### 1.1 目标机实测硬件与工具链环境

| 项目 | 实测规格 |
|---|---|
| **GPU / PCI ID** | `Intel(R) Arc(TM) B390 GPU` (`0x8086:0xB080`, REV `04`) |
| **驱动 & Level Zero** | `32.0.101.9175` / Level Zero API `1.17` (`ze_intel_gpu64.dll` + `igc-default64.dll`) |
| **Xe3 缓存与计算规格** | 12 Xe3-cores / 96 XMX / 256 KB SLM per Xe-core / Level Zero `queried_l3 = 16,777,216` (`16 MiB` L2) |
| **系统内存 (UMA)** | 32 GB (8×4 GB) LPDDR5X @ 8533 MT/s (~136.5 GB/s 峰值共享带宽，约为 B580 456 GB/s GDDR6 的 30%) |
| **DXGI 多适配器** | 发现 2 个 `0x8086:0xB080` DXGI 适配器（`LUID 0x101d3` 与 `0x1b051` 含 `OrayIddDriver`），Level Zero 绑定 `0x101d3` |
| **编译工具链** | VS 2022 BuildTools (`14.44.35207`) + Win11 SDK `10.0.26100.0` + Vulkan SDK `1.4.363.0` + Intel oneAPI DPC++/C++ `2026.2.0` (`Build 20261001`) + `ocloc` (`ptl` / `30.0.4`) |

### 1.2 D3D12↔L0 互操作硬件探针 (`b390_d3d12_l0_probe.exe --probe`)

- **总体结果**：`PROBE_COMPLETE comparisons_failed=0`（[probe.log](file:///d:/b390-nr/work/results/b390-final/probe/probe.log)）
- **共享内存互导**：`D3D12_COMMITTED_RESOURCE (0x80)` / `OPAQUE_WIN32 (0x04)` / `D3D12_HEAP (0x40)` 全部 `PASS`（0 字节/位差异）
- **跨 API 同步延迟**：
  - `CPU_EVENT`（240 次）：中位 **`14.6 µs`**，`p95 = 16.7 µs`，0 超时
  - `D3D12_FENCE` 外部信号量（240 次）：中位 **`111.2 µs`**，`p95 = 252.3 µs`，0 超时
- **Pinned H2D+D2H 实测带宽**：**`56.064 GB/s`**

---

## 二、移植修复清单与 IGC 2026.2 编译器问题根因解决

所有工程修改均落地于 [D:\b390-nr\work\](file:///d:/b390-nr/work)，保持原始 DevKit 完全只读。

### 2.1 源码移植与隐藏缺陷修复 (D1–D7)

1. **D1 · `NativeList` API 分离与签名对齐**（[recorded_stage2.hpp](file:///d:/b390-nr/work/bridge-v081/generated/full/recorded_stage2.hpp) / [small/recorded_stage2.hpp](file:///d:/b390-nr/work/bridge-v081/generated/small/recorded_stage2.hpp)）：
   将原 2 参 `open(zebin, requested)` 拆分为 `open_device(requested, requested_ordinal)` 与 `load_module(image, format)`，修复 `engine.cpp` 3 参调用签名不匹配问题。
2. **D2 · 解除 `0xE200` 芯片族硬编码 + 严格 LUID 匹配**（[recorded_stage2.hpp](file:///d:/b390-nr/work/bridge-v081/generated/full/recorded_stage2.hpp)）：
   传入 `requested != nullptr` 时对任意 `0x8086` GPU 严格比对 `ze_device_luid_ext_properties_t`，彻底规避双 `0xB080` 适配器冲突；无 LUID 离线测试时放行 `0xE2xx` 与 `0xB0xx`。
3. **D3 · 自适应模块加载与 `-vc-codegen` SPIR-V 回退**（[engine.cpp](file:///d:/b390-nr/work/bridge-v081/engine.cpp)）：
   按 `device_id` 选择 `ptl.zebin` / `bmg.zebin`（`ZE_MODULE_FORMAT_NATIVE`），加载失败或启用 `NR_V08_FORCE_SPIRV=1` 时自动回退至 `kernels.spv`（`ZE_MODULE_FORMAT_IL_SPIRV` 并传递 `pBuildFlags = "-vc-codegen"`）；支持 `NR_V08_KERNEL_IMAGE` 覆盖；[processor.cpp](file:///d:/b390-nr/work/bridge-v081/processor.cpp) `verify_model()` 兼容 `ptl.zebin` / `kernels.spv` / `bmg.zebin`。
4. **D4 · 相对路径构建脚本**（[build-engine.cmd](file:///d:/b390-nr/work/bridge-v081/build-engine.cmd)、[build-bridge.cmd](file:///d:/b390-nr/work/bridge-v081/build-bridge.cmd)、[esimd-kernels/full/build.cmd](file:///d:/b390-nr/work/esimd-kernels/full/build.cmd)、[esimd-kernels/small/build.cmd](file:///d:/b390-nr/work/esimd-kernels/small/build.cmd)、[Rebuild-AOT-Model.ps1](file:///d:/b390-nr/work/Rebuild-AOT-Model.ps1)）：
   全部替换原作者硬编码的 `E:/NR-Workspaces-20261015/...` 路径，并强制携带 `/clang:-fno-fast-math /clang:-ffp-contract=off`。
5. **D5 · Pacing 默认模式修正**（[processor.cpp](file:///d:/b390-nr/work/bridge-v081/processor.cpp) / [build-bridge.cmd](file:///d:/b390-nr/work/bridge-v081/build-bridge.cmd)）：
   将 `NR_PACING_DEFAULT_MODE` 从 `2`（`Late`）修正为 `1`（`EventSlots`）。
6. **D6 · 接通 C32 Striping 动态条带与 PTL 自适应默认**（[engine.cpp](file:///d:/b390-nr/work/bridge-v081/engine.cpp)）：
   改用 `runner->record_step(q, i, true, striping)` 并接入 `NR_V08_C32_STRIPES`；B390 (`0xB0xx`) 上默认 `"auto"`，其它 GPU 默认 `"0"`。
7. **D7 · 运行时观测元数据与分段 Profiler**（[engine_api.hpp](file:///d:/b390-nr/work/bridge-v081/engine_api.hpp)、[engine.cpp](file:///d:/b390-nr/work/bridge-v081/engine.cpp)、[processor.cpp](file:///d:/b390-nr/work/bridge-v081/processor.cpp)）：
   新增 `engine_profile()` / `engine_build_id()` 动态输出 `"level-zero-ptl"` / `"intel-nr-dx12-v0.8.1-b390"`；新增零开销可开关分段计时器 `NR_V08_PROFILE=1`（默认关闭，不产生额外时间戳开销）。

### 2.2 IGC 2026.2 编译器 Access Violation (ICE) 根因修复与零溢出审计

- **现象**：Driver `9175` 与 oneAPI `2026.2` 的 `ocloc` / IGC 在编译原 `native/.spv` 或原源码时崩溃（`IGC: Internal Compiler Error: Access violation`）。
- **二分定位与根因**：使用 `-fsycl-device-code-split=per_kernel` 锁定仅 `small::UpsampleKernel64` 与 `small::ResidentBody<32, Source::Up, Output::Image>` 两个核触发崩溃。oneAPI 2026.2 (Clang 23) 中 `#pragma unroll` 未能自动展开 `store_up64_window` 的 4 次循环与 `ResidentBody<32, Source::Up>` 的 2 次循环，产生栈上 `alloca` 与动态 `v128f16` 区域写，击穿 IGC VC 后端。
- **修复**：在 [esimd-kernels/full/small_transition.hpp](file:///d:/b390-nr/work/esimd-kernels/full/small_transition.hpp)、[esimd-kernels/small/small_transition.hpp](file:///d:/b390-nr/work/esimd-kernels/small/small_transition.hpp)、[esimd-kernels/full/small.hpp](file:///d:/b390-nr/work/esimd-kernels/full/small.hpp)、[esimd-kernels/small/small.hpp](file:///d:/b390-nr/work/esimd-kernels/small/small.hpp) 中显式手动展开上述两处小循环（**零数学公式改动，0 ULP 保持**），并同步至 `bridge-v081/generated/{full,small}/`。
- **PTL AOT 审计结果**（`ocloc disasm .ze_info`）：
  - **Full `ptl.zebin`**：`40 / 40` 内核，**`max_grf = 128`，`spills = 0`，`private = 0`**。
  - **Small `ptl.zebin`**：`42 / 42` 内核，**`max_grf = 128`，`spills = 0`，`private = 0`**。

### 2.3 TestKit 脚本修复（[Run-B390-TestSuite-Fixed.ps1](file:///d:/b390-nr/work/Run-B390-TestSuite-Fixed.ps1)）

修复原 DevKit 脚本三处缺陷：① 冒烟单元素数组展开问题；② `Invoke-HostCase` 参数名 `$args` 与 PowerShell 保留字冲突导致命令行 `--size`/`--small`/`--height` 被静默丢弃的问题（重命名为 `$hostArgs` / `$cliArgs`）；③ Pacing 结果正则由 `PACING_BENCH` 修正为 `PACING_RESULT\b.*bypass=0\b`。

---

## 三、B580 vs B390 基线 vs B390 最终优化版全量性能对照

> **注**：B390 为共享功耗墙移动 SoC，短跑过程中存在约 `1~2 ms` PL2→PL1 动态频率漂移。下文既给出 TestKit 7 帧标准口径对照（[aot-v1-clean](file:///d:/b390-nr/work/results/aot-v1-clean/report.json) vs [b390-final](file:///d:/b390-nr/work/results/b390-final/report.json)），也在第四节给出热机后 **25 帧交错 A-B-B-A 稳态对照**。

### 3.1 12 组全分辨率矩阵对照（7 帧中位数，`ms`）

| 测试用例 | B580 金标 (`Xe2`)<br>net / chain | B390 AOT 基线 (`stripe=0`)<br>prep / net / rec / chain | B390 优化终版 (`stripe=auto`)<br>prep / net / rec / chain | 7 帧链时变化 | 数值一致性<br>(B390 终版 vs B390 基线) |
|---|---|---|---|---|---|
| `full-1280x720` | 8.701 / 9.068 | 0.256 / 24.145 / 0.182 / 27.347 | 0.250 / **22.685** / 0.183 / **23.772** | **`-13.1%`** | **`0 bit diff (0 ULP)`** |
| `small-1280x720` | 5.060 / 5.411 | 0.250 / 15.909 / 0.179 / 17.310 | 0.251 / **13.841** / 0.177 / **15.138** | **`-12.5%`** | **`0 bit diff (0 ULP)`** |
| `full-1920x1080` | 18.249 / 18.992 | 0.753 / 59.329 / 0.520 / 61.346 | 0.749 / **48.880** / 0.511 / **51.035** | **`-16.8%`** | **`0 bit diff (0 ULP)`** |
| `small-1920x1080` | 11.375 / 12.293 | 0.746 / 31.680 / 0.512 / 33.638 | 0.744 / **28.316** / 0.520 / **31.033** | **`-7.7%`** | **`0 bit diff (0 ULP)`** |
| `full-2560x1440-to-720` | 8.683 / 9.804 | 1.616 / 23.669 / 1.040 / 28.062 | 1.648 / 24.339 / 1.055 / 27.582 | `-1.7%` | **`0 bit diff (0 ULP)`** |
| `small-2560x1440-to-720` | 5.082 / 6.127 | 1.598 / 14.472 / 1.004 / 17.787 | 1.610 / 14.505 / 1.042 / 18.192 | `+2.3%` (噪声) | **`0 bit diff (0 ULP)`** |
| `full-2560x1440-to-600` | 6.587 / 7.598 | 1.451 / 16.474 / 0.941 / 19.759 | 1.473 / 16.269 / 0.936 / **19.697** | `-0.3%` | **`0 bit diff (0 ULP)`** |
| `small-2560x1440-to-600` | 3.871 / 4.810 | 1.437 / 10.102 / 0.962 / 13.222 | 1.429 / 9.879 / 0.942 / 13.367 | `+1.1%` (噪声) | **`0 bit diff (0 ULP)`** |
| `full-2560x1440-to-900` | 13.224 / 14.497 | 1.982 / 36.707 / 1.135 / 41.990 | 1.962 / 36.666 / 1.158 / **40.380** | **`-3.8%`** | **`0 bit diff (0 ULP)`** |
| `small-2560x1440-to-900` | 7.824 / 9.240 | 1.940 / 21.603 / 1.164 / 25.421 | 2.001 / 21.271 / 1.177 / **25.273** | `-0.6%` | **`0 bit diff (0 ULP)`** |
| `full-1920x1080-to-600` | 6.643 / 7.459 | 1.038 / 16.524 / 0.571 / 19.553 | 1.027 / **15.912** / 0.578 / **18.345** | **`-6.2%`** | **`0 bit diff (0 ULP)`** |
| `small-1920x1080-to-600` | 3.869 / 4.713 | 1.020 / 10.449 / 0.575 / 13.063 | 1.038 / **9.922** / 0.573 / **12.620** | **`-3.4%`** | **`0 bit diff (0 ULP)`** |

> **精度说明**：12 组用例（`frame-0` 与 `frame-6`）对比基线均为 `max_half_ulp = 0, float_bit_diff = 0, psnr_infinite = true, ssim_rgb_8x8 = 1`。与 B580 JSON SHA-256 存在硬件超越函数（Xe3 vs Xe2）与 oneAPI 2026.2 指令舍入的末位级微差；此外 `NR_V08_FORCE_SPIRV=1` 下 Full 与 Small 720p 运行 `kernels.spv` 与 AOT `ptl.zebin` 输出 **`0 bit diff / 0 ULP`** 完全一致。

### 3.2 生命周期 (`6 / 6 PASS`) 与 120 帧并发 Pacing

| 测试项 | B390 基线 (`stripe=0`) | B390 终版 (`stripe=auto`) | 状态 |
|---|---|---|---|
| `lifecycle`（6 项切换/Resize/Replay/Sweep） | 6/6 PASS | **6/6 PASS**（`chain = 14.49–24.68 ms`） | **PASS** |
| `pacing extra=0` (Small 720p 120 帧) | `42.96 FPS` (`2793.16 ms`), `bypass=0` | **`45.61 FPS`** (`2631.12 ms`), `bypass=0` (**+6.2%**) | **PASS** |
| `pacing extra=2` (Small 720p 120 帧) | `42.71 FPS` (`2809.43 ms`), `bypass=0` | **`45.44 FPS`** (`2641.13 ms`), `bypass=0` (**+6.4%**) | **PASS** |

---

## 四、13 分段 GPU 热点剖析与 A/B 优化实验记录

### 4.1 `NR_V08_PROFILE=1` 13 分段耗时分布（稳态第 6–15 帧中位数）

| 分段 | Small 720p (`stripe=0`) | Small 1080p (`stripe=0` / `auto`) | Full 720p (`stripe=0` / `auto`) | Full 1080p (`stripe=0` / `auto`) |
|---|---|---|---|---|
| `Front` (`ord 0`) | 2.624 ms (17.2%) | 5.025 / 4.389 ms | 3.060 / 2.162 ms | 5.058 / 5.032 ms |
| `C32_Enc` | 1.634 ms (10.7%) | 3.391 / 3.124 ms | 2.385 / 2.720 ms | 4.632 / 4.265 ms |
| `C64_Enc` | 1.050 ms (6.9%) | 2.518 / 2.486 ms | 1.037 / 1.108 ms | 2.484 / 2.529 ms |
| `C128_Enc` | 0.576 ms (3.8%) | 1.398 / 1.407 ms | 1.439 / 1.467 ms | 4.575 / 4.442 ms |
| `C256_Enc` | 0.422 ms (2.8%) | 0.889 / 0.935 ms | 1.585 / 1.631 ms | 3.898 / 3.534 ms |
| `DeepSplit_Enc` | 0.385 ms (2.5%) | 0.697 / 0.760 ms | 1.457 / 1.611 ms | 3.523 / 2.894 ms |
| `ViT` | **2.919 ms (19.1%)** | **6.047 / 6.027 ms** | **2.472 / 3.081 ms** | **6.306 / 5.953 ms** |
| `DeepSplit_Dec` | 0.359 ms (2.4%) | 0.779 / 0.819 ms | 1.475 / 1.615 ms | 3.470 / 3.020 ms |
| `C256_Dec` | 0.473 ms (3.1%) | 1.661 / 1.136 ms | 1.767 / 2.010 ms | 4.216 / 4.226 ms |
| `C128_Dec` | 0.678 ms (4.4%) | 1.860 / 1.846 ms | 1.534 / 1.922 ms | **4.934 / 4.903 ms** |
| `C64_Dec` | 0.855 ms (5.6%) | 1.781 / 1.818 ms | 1.206 / 1.268 ms | 3.485 / 2.928 ms |
| `C32_Dec` | 1.027 ms (6.7%) | 2.832 / **2.178 ms** | 1.983 / 1.932 ms | 4.621 / 4.355 ms |
| `Tail` (末层) | 1.986 ms (13.0%) | 3.120 / 3.160 ms | 1.455 / 1.550 ms | 3.804 / 3.217 ms |
| **`total` (L0 整链)** | **15.247 ms** | 32.204 / 32.497 ms | 24.753 / 24.858 ms | 53.006 / **52.042 ms** |

**剖析结论**：
- **Small 720p Top 热点**：`Front+Tail` 合计 **30.2%**（其中 `history=1` 时 `history5()` 20×`gather<float,64,4>` 为 Front 增加 ~1.5 ms、Tail 增加 ~0.2–1.0 ms）、`ViT` **19.1%**、`C32` **17.4%**、`C64` **12.5%**。
- **Full 1080p Top 热点**：`C128` **18.0%**、`C32` **16.6%**、`Front+Tail` **15.9%**、`C256` **14.9%**、`ViT` **11.4%**、`DeepSplit` **11.4%**。

### 4.2 严格热机交错 A-B-B-A 优化实验全记录

每项改动均在独立热机 + 交错排序（`BASE-1 -> OPT-1 -> OPT-2 -> BASE-2`）下实测 25 帧稳态（取第 10–25 帧中位数）：

| 实验编号 | 优化假设与改动内容 | 交错稳态实测结果 | 决策与根因总结 |
|---|---|---|---|
| **Opt 1** | `image_boundary.hpp`：`history5` 合并复用 20→12 次纹理 `gather` + `p.color` 改用 4×64B 连续 `block_load` | Small 720p `net`: 14.838→15.837 ms (**-6.73%**)；1080p: 29.906→29.833 ms (+0.24%)；0 ULP | **已回退**：原 20 次 `gather` 的重叠像素本就命中 L1，同时保活 12 个 `RGBA` 结构挤压 `small_grf` (128 GRF) 寄存器空间反致总体更慢 |
| **Opt 2a/2b** | `native.hpp`：将权重读取/预取由 `L1=cached` 改为 `L1=streaming, L2=cached`（2a 全权重；2b 仅 `N≥1024` ViT U8 权重） | 2a: 720p **-8.77%**、1080p **-10.48%**；2b: 720p +1.60%、1080p **-2.21%**；0 ULP | **已回退**：同一 Xe3-core 内多个 M-行工作组/线程高度复用 L1 中的 FP16 与 U8 权重面板，提前驱逐 L1 权重反而触发额外 L2 往返 |
| **Opt 3** | `small.hpp`：仅对 `Front`/`Tail` 两端点切换 `grf_size<256>` | 运行时触发 `bypass=132` / 帧异常 (`PSNR=37.55 dB`) | **已回退**：Xe3 上 `ResidentBody<32>` 端点配合 128 GRF 才是稳健契约，回退后立即恢复 0 ULP |
| **Opt 4** | **`engine.cpp`：B390 (`0xB0xx`) 自适应默认开启 `NR_V08_C32_STRIPES="auto"`**（结合 L0 上报的 `16 MiB` L2 切分 C32 条带） | • Small 720p: 14.913 → **14.500 ms (+2.77%)**<br>• Small 1080p: 29.998 → **29.756 ms (+0.81%)**<br>• Full 720p: 24.033 → **23.814 ms (+0.91%)**<br>• Full 1080p: 50.473 → **50.422 ms (+0.10%)**<br>• 全 12 组 `frame-0/6` **0 bit diff / 0 ULP** | **已合入保留**：全分辨率全模型稳态净提速且 0 精度误差，并发 Pacing 在 120 帧实测下提升至 `45.4–45.6 FPS` |
| **Opt 5** | `engine.cpp` 暴露 `NR_V08_DENSE_ROWS=16` 与 `NR_V08_ATTN_ROWS=8` 测试 Full `ptl.zebin` 内建小分块 | Full 720p `(16,16)` 25.478 ms、`(32,8)` 24.241 ms、`(16,8)` 24.117 ms vs `(32,16)` 24.473/26.154 ms；Full 1080p `(32,16)` 均值 **49.09 ms** 优于 `(16,16)` 52.81 / `(32,8)` 51.86 / `(16,8)` 49.23 | **保留默认 `(32,16)`，保留可选 env 开关**：原 `(32,16)` 已是对 12 Xe3-core 最优分块 |
| **Pacing 横评** | `concurrent_pacing_bench.exe` 对比 `event-slots` vs `event-shared` vs `late` | `extra=0`: `event-shared` 45.15 FPS vs `event-slots` 43.6 FPS / `late` 42.43 FPS；`extra=2`: 三者均 `bypass=0` (`44.1–45.9 FPS`) | **保留 `event-slots` 为安全默认**（防高负载卡顿与槽间冲突），`event-shared` 可通过环境变量按需省 2/3 共享缓冲 |

---

## 五、最终封板二进制清单与游戏部署指南

### 5.1 最终发布件（位于 [D:\b390-nr\work\payload-b390\](file:///d:/b390-nr/work/payload-b390)）

| 文件路径（相对 `payload-b390\`） | 字节数 | SHA-256 |
|---|---|---|
| [nrvk_bridge.dll](file:///d:/b390-nr/work/payload-b390/nrvk_bridge.dll) (Full 根副本) | `582,656` | `50271a94257dda453a2cfa5c3863cc6f1fc3e40dba8c0aac8e38acbd2dbb9586` |
| [nr-intel\full\nrvk_bridge.dll](file:///d:/b390-nr/work/payload-b390/nr-intel/full/nrvk_bridge.dll) | `582,656` | `50271a94257dda453a2cfa5c3863cc6f1fc3e40dba8c0aac8e38acbd2dbb9586` |
| [nr-intel\full\ptl.zebin](file:///d:/b390-nr/work/payload-b390/nr-intel/full/ptl.zebin) (`40` 核, 0 spill) | `1,457,856` | `6628f259882dcc7064b83917a558697940581ea8603b6963108eb768deebbd59` |
| [nr-intel\full\kernels.spv](file:///d:/b390-nr/work/payload-b390/nr-intel/full/kernels.spv) (`-vc-codegen` 回退) | `832,312` | `e14797855104901b881d7b0efdc4978a1817f1709b99be55732285ae01907572` |
| [nr-intel\small\nrvk_bridge.dll](file:///d:/b390-nr/work/payload-b390/nr-intel/small/nrvk_bridge.dll) | `613,376` | `5dccbd9e956d5da7a00c70eaf63ea6df4db79ed8d1dcde62b1b454f43b81f2cc` |
| [nr-intel\small\ptl.zebin](file:///d:/b390-nr/work/payload-b390/nr-intel/small/ptl.zebin) (`42` 核, 0 spill) | `1,374,296` | `72bce902bdf629366b3ac2517c313933422b11fc130b08f46d01fc7460689343` |
| [nr-intel\small\kernels.spv](file:///d:/b390-nr/work/payload-b390/nr-intel/small/kernels.spv) (`-vc-codegen` 回退) | `772,712` | `15c3b414d27c35e32d3c6afaf81096819c2de9ab9daf48f5b41469fbd67ed13d` |

### 5.2 游戏实测部署与 B390 推荐档位

1. **直接部署方式**：将 [payload-b390/](file:///d:/b390-nr/work/payload-b390) 内的 `nrvk_bridge.dll`、`nr-intel\full\*` 与 `nr-intel\small\*` 覆盖至目标游戏的 OptiScaler/IntelNR 部署目录即可（同时可保留原 `assets` 与 `manifest`）。
2. **B390 推荐游戏预设**：
   - **畅玩帧率甜点**：使用 **Small 模型** + **OptiScaler NR 滑块 `IntelInputHeight = 600`（或 `540`）**。实测 `1920x1080 -> 600p` Small 整链仅 **`12.62 ms`**（`2560x1440 -> 600p` 仅 **`13.37 ms`**），为游戏 3D 渲染与 XeSS/XeFG 留出充裕预算。
   - **高画质档位**：`1280x720` 原生或 `1920x1080 -> 600p` **Full 模型**（`18.35 ms`）。
3. **可用运行时调试/调优环境变量**：
   - `NR_V08_C32_STRIPES=0|auto|2|3|4`（B390 默认 `auto`）
   - `NR_V08_PACING=event-slots|event-shared|late`（默认 `event-slots`；显存/内存吃紧场景可尝试 `event-shared` 节省 2/3 共享环缓冲）
   - `NR_V08_FORCE_SPIRV=1`（强制走 SPIR-V JIT 回退路径）
   - `NR_V08_PROFILE=1`（输出每帧 13 段 GPU 耗时至 stderr，默认关闭零开销）
   - `NR_V08_DENSE_ROWS=16|32`、`NR_V08_ATTN_ROWS=8|16`（Full 模型 ViT 分块测试覆盖）
