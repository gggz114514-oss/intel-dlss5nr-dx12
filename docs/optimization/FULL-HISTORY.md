# 从 50.82 ms 到 8.42 ms：Intel Arc B580 完整优化历程（Vulkan → Level Zero ESIMD）

本文为项目从早期 **Vulkan FP16 CoopMat（278 派发 / 50.821 ms）** 一路演进至当前 **Level Zero + Intel ESIMD 原生后端（`v0.8.0` / `v0.8.1` / `v0.8.2-suite`，Full 720p 纯设备 8.42 ms、宿主整链 9.11–9.40 ms；Small 纯设备 4.78 ms、宿主整链 5.46–5.52 ms）** 的完整技术与实测时间线。当前用户安装与下载入口见 [README.zh-CN.md](../../README.zh-CN.md)。

测试平台均为 **Intel Arc B580（Xe2 / Battlemage）**，历史主对照输入为 **1280×720** NR 输入：

- **Full (`310.8.0.0`)**：从最初 Vulkan 基线 **`50.821 ms`** → Vulkan `v0.4` **`17.450 ms`** → Vulkan `K6` 极限封顶 **`12.475 ms`** → Level Zero ESIMD 纯设备中位数 **`8.418–8.472 ms`**（D3D12↔L0 宿主网络中位数 `8.735–8.858 ms`、含 Prepare/Recover/跨 API 同步整链 `9.105–9.397 ms`），**纯网络耗时缩短约 83.4%（约 6.0× 加速）**。
- **Small (`310.9.16.0`)**：从早期修正版 Vulkan **`14.324 ms`** → Vulkan `v0.4` **`9.980 ms`** → Vulkan `K6-Small` **`7.889 ms`** → Level Zero ESIMD 纯设备中位数 **`4.776 ms`**（宿主网络中位数 `5.076–5.092 ms`、整链 `5.462–5.515 ms`），**纯网络耗时缩短约 66.7%（约 3.0× 加速）**。

> **口径说明**：以下各阶段均标明当时的测量口径（Vulkan 独立网络计时、Vulkan MARK24 uninstrumented `plain`、Level Zero 纯设备 `batch=1/64`、以及含 D3D12 Prepare/Recover/同步的宿主 7 帧 GPU 整链），不混用不同口径的数字。

## 阅读导航

- 本文：从 2026-10-15 Vulkan 基线到 2026-11-29 `v0.8.2-suite` 的全阶段演进、关键转折点与负结论实证。
- [Vulkan 阶段深度技术复盘](TECHNICAL-RETROSPECTIVE.md)：逐条展开 Vulkan 阶段的布局、owner、舍入、供料、融合与寄存器生命周期。
- [Small 挂死根因排查笔记](SMALL-GPU-HANG-20261103.md)：2026-11-03 Small 4–64 KiB 缓冲对齐根因分析。
- [版本归档](../ITERATION-ARCHIVE.md) · [发布说明](../../RELEASE-NOTES.md) · [套件源码说明](../../source/intel-nr-suite/README.md)。

---

## 全阶段演进总览（Arc B580，1280×720 NR）

| 时期 / 阶段 | 后端与网络组织 | 实测耗时（Full 720p / 对应口径） | 关键变化与工程结论 |
|---|---|---|---|
| **2026-10-15** 初始基线 | Vulkan FP16，278 派发 | `50.821 ms` | FP16 输入 + FP32 XMX 协同矩阵累加，SLM 中转与 gather 开销巨大 |
| **10-15** AMD 方法第一轮 | Vulkan，278 派发（88 处） | `48.968 → 41.137 ms` | direct A、离线 tile B、投影尾处理、大幅削减 SLM 读取 |
| **10-16** 第二、三轮 | Vulkan，278 派发（113 处） | `40.987 → 34.618 ms` | C32 暂存复用、宽族 contract/attention、权重重排 |
| **10-16** 第四轮 + C32 body | Vulkan，278 派发（212 处） | `34.479 → 32.304 → 31.431 ms` | 多族生产消费与寄存器交接推广 |
| **10-16 ~ 18** 组合 → VK102 | Vulkan，275 → 266 派发 | `30.968 → 29.46 → 25.271 ms` | 删除冗余首清、地址与 A transport 精简、expand 直接写出 |
| **10-20 ~ 24** 四热点 + D01/D034 | Vulkan，265 → 232 派发 | `24.526 → 23.511 → 22.525 ms` | 删去 33 个独立 contract 派发，融合生产消费，C32 整链重构 |
| **10-27** 全后端 13 步收口 (`v0.4`) | Vulkan，232 派发，39 shader | **`18.724 → 17.450 ms`**（Small **`9.980 ms`**） | F05/F06/ViT/入口全推广；VK102 同批直测 `25.834 → 17.590 ms` |
| **11-01 ~ 11-07** (`v0.4 → v0.7.3`) | Vulkan + OptiScaler 通用宿主 | 保持 `v0.4` 后端基线 | 多分辨率与低分残差恢复、Small 挂死/色偏修复、外推控件、解锁 Arc B570 |
| **11-08** `WINDOW-UNION` | Vulkan，219 → 195 派发 | `14.499 → 14.237 ms`（`-0.263 ms`） | 合并 C64/C128 窗口阶段，消除 global Y/T 往返 |
| **11-09 ~ 16** `HOST797b` → `K2` | Vulkan，193 派发，35 shader | `13.831 → 13.308 ms`（MARK24 plain） | 窗口与图像入口直通化、ViT 分块微布局 `vit_at` 重整 |
| **11-17** `K3` → `K4` → `K5` | Vulkan，193 派发 | `13.349 → 13.274 → 12.561 ms` | `f02 all48 LCOL`、`ViT Contract K64 prefetch`、`History sampler2D`、`Tail 32→4 MMA`、`Split L2` 0 bank conflict、`Front 3A` |
| **11-18 ~ 19** `K6`（Vulkan 封顶） | Vulkan，193 派发，全 128 GRF / 0 spill | **`12.475 ms`**（K6-Small **`7.889 ms`**） | `C64` SLM 合并 + `C256 f05 d32x64t` + `f04` UGM 削减；多分辨率解锁；`W5-4`/`W5-5` 证实纯 Vulkan 撞墙 |
| **11-26** Level Zero ESIMD Stage-1 | oneAPI SYCL ESIMD + L0（14-ord 切片） | `554.82 → 354.27 µs`（`-36.15%`） | 原生 `es::xmx::dpas` + 硬件 `es::load_2d` + 128 GRF 0 spill 验证 |
| **11-27** Level Zero ESIMD Stage-2 | L0 预录双槽 + AOT `bmg.zebin` | Full **`8.418 ms`** / Small **`4.776 ms`**（纯设备） | Full 40 核 / Small 42 核全 128 GRF 0 spill；无损 8-bit 权重压缩；全图 `0 ULP` 位级一致 |
| **11-27** `v0.8.0` D3D12↔L0 桥接 | D3D12 共享句柄 + `event-slots` | 宿主整链 Full **`9.105–9.397 ms`** / Small **`5.462–5.515 ms`** | 解决游戏队列卡顿（`>100 ms` 尖峰 `0` 次），42/42 帧高保真对照通过 |
| **11-27** `v0.8.1` 缩放融合与解包器 | `PrepareY/X` + 单 Pass `RecoverFused` | `1440p→720p` Full `11.008 → 9.804 ms` / Small `7.592 → 6.127 ms` | Prepare `-39%` / Recover `-72%`；自由输入高度；零 Python C++17 `intel_nr_extract.exe` |
| **11-28 ~ 29** `v0.8.0 → v0.8.2-suite` | 洁净套件 + 多架构隔离 + 三层代理探测 | 保持 `v0.8.1` BMG 冻结基线（原生 1440p Full `32.7 ms` / Small `20.0 ms`） | 本地按需导入；新增 Arc B390 (`DEV_B080`) 物理隔离后端；OptiScaler 三层代理 DLL 自动探测与自选 |

---

## 第一阶段：Vulkan FP16 从 50.82 ms 到 17.45 ms（2026-10-15 ~ 10-27）

### 1. 最初为何超过 50 ms

原始 `cold-b3-21-v1` 有 152 个逻辑行、491 个 buffer、278 次派发。矩阵指令（XMX 协同矩阵）已经启用，但输入片段需要大量 gather、暂存、重新装载；矩阵输出经过共享内存、转换和同步才到下一个消费者。最初单独的逐派发画像中，C32 gather 族 10 次调用合计 14.439 ms，占该画像约 29.15%。

因此第一步不是更换精度，而是重新组织同一份计算的数据流：保留矩阵累加顺序、half 舍入点和反馈语义，改变布局、运输和调度。

### 2. 从 AMD 方案学到什么，如何适配 XMX

Vulkan 阶段大量参考望月 **mochizuki0323 / DLSSNR-AMD** 社区项目的网络组织、布局、生产消费、融合与权重工具（详见 [AMD 致谢](AMD-ATTRIBUTION.md)）。Intel 侧适配以 subgroup、协同矩阵片段映射、DPAS 供料和寄存器分配为落点：

- **第一轮（`48.968 → 41.137 ms`，`-7.831 ms`）**：在 C64/C128/C256 expand 中采用 direct A + tile B（A 直接成为矩阵输入，B 离线重排为消费布局），对应 SLM 读取减少约 66.3%、72.8%、84.2%；C128 输出投影 shared 从 36,864 B 降到 0；C256 改尾处理后 scratch 从 896 B 降到 0。
- **第二、三轮（`40.987 → 34.618 ms`，`-6.369 ms`）**：复用 C32 的 X/P 生命周期（shared 37,376 → 29,184 B）；contract 保留成对 M 复用；ViT 保留有价值的 K/V 缓存。
- 确立了贯穿全程的核心方法：**删除没有复用价值的中转，保留减少重复读取的缓存；布局必须服务真实消费者。**

### 3. 从 32 ms 到 VK102（~25 ms）

C32 九个 body 改为更直接的寄存器交接并调整工作组组织，再省约 `1.051 ms`。随后网络组织从 278 派发压至 275、266 派发，并在 95→102 阶段落地三项关键改造：

- **删除完整覆写 buffer 的首清**：先证明生产者覆盖与消费者读域，再改 POLICY，保留历史数据和未覆盖区域所需初始化。
- **地址与运输代码优化**：S22 地址外提；C32 body 的 A transport 使 native 指令 `6,283 → 4,512`，推广至 F1 (`8,621 → 6,839`) 与 F2 (`6,540 → 4,768`)。
- **expand 中间结果直接写出**：C128/C256 删除 4 KiB private staging，屏障 `5 → 1`，保持 half RN-even 舍入。

### 4. 从 VK102 到 232 派发及 C32 整链

S22 改用 query owner 与寄存器 P；随后 D034 将 C64/C128/C256 中间层与 contract 合并，删除 33 次独立派发，让下一矩阵在融合核内直接消费结果；A1 删除失去消费者的全局镜像写。C32 入口、body、F2、F20 按整条链统一设计 owner。

### 5. F10 的 0.422 ms：退化追因案例

F10 第一版布局改造出现退化后，通过检查 native ISA 与寄存器寿命，保留新的 A 消费布局并给重叠权重分配独立返回寄存器，最终同批净省 **`0.422 ms`（95% CI `[0.297, 0.547] ms`）**，无新增 scratch。细节见 [方法记录](METHODS.md)。

### 6. 全后端推广到 17.450 ms（与新版 Small 9.980 ms）

最后一轮 13 步推广覆盖 F05/F06 宽族、ViT 与入口共 120 个 PASS 行（详见 [最后一轮采纳表](ACCEPTED-STEPS.md)），六组同批验证 **`18.724 → 17.450 ms`**（95% CI `[1.252, 1.295] ms`）；同批直接对照链头 **VK102 `25.834 → 17.590 ms`（`-8.244 ms`）**。

同步完成 **新版 Small（108 派发）**：复用优化后的后端方法并保留 Small 自身权重与五个偏移专用核，同批旧 Small **`14.324 → 9.980 ms`**。

---

## 第二阶段：多分辨率、稳定性攻坚与通用宿主化（2026-11-01 ~ 11-07，`v0.4.0 → v0.7.3`）

这一阶段重点从“跑得快”转向“在真实游戏中稳得住、调得了、用得广”：

- **多分辨率与低分残差恢复（2026-11-01）**：解除固定 720p 限制，支持原生及 720/540/480/360p 缩放档位（详见 [MULTIRES-20261101.md](../MULTIRES-20261101.md)）。
- **OptiScaler 通用 DX12 宿主化（`v0.4.0`–`v0.5.0`）**：引入 TheAutomatic / OptiScaler 通用宿主与多游戏接入（《赛博朋克 2077》《巫师 3 次世代》《死亡搁浅导演剪辑版》《燕云十六声》国服），支持 per-process NVIDIA 伪装与 DLSS-G → XeFG 帧号映射。
- **Small 挂死与色偏根因闭合（`v0.5.1`–`v0.6.1`）**：定位并修复 Small 4–64 KiB 缓冲对齐导致的 GPU 挂死（详见 [SMALL-GPU-HANG-20261103.md](SMALL-GPU-HANG-20261103.md)）及权重布局/残差偏移色偏问题（7,372,800 输出元素零超差）。
- **画质控件与硬件解锁（`v0.7.1`–`v0.7.3`）**：修正 Natural 色调与肤质控制，开放 1–4× 残差外推开关，并在 `v0.7.3` 移除仅限 B580 的硬编码设备限制（在 **Arc B570** 上通过实机验证）。

---

## 第三阶段：Pure-Vulkan 深度压榨与架构天花板实证（2026-11-08 ~ 11-19，`17.45 → 12.475 ms`）

为了逼近 Intel Xe2 在 Vulkan SPIR-V 下的物理极限，项目展开了从 `WINDOW-UNION` 到 `K2`–`K6` 的连续五波压榨（均在 B580 独占锁、0-DWM 干扰下用 MARK24 ABBA 240 样本/臂实测）：

### 1. 逐波推进记录（Full 720p）

1. **`WINDOW-UNION`（2026-11-08，`219 → 195` 派发）**：
   - 将 C64/C128 窗口前后段融合，消除 24 次派发与 global `Y/T` 往返，720p Vulkan 池减少约 `16.4 MB`；
   - B580 12/12 对正收益：**`14.499 → 14.237 ms`**（`-0.263 ms / -1.81%`，95% CI `[+0.193, +0.332] ms`），35 帧媒体逐位一致。
2. **`HOST797b` → `K2`（2026-11-09 ~ 11-16，`193` 派发 / `35` 活动 shader）**：
   - 首尾直通宿主图像采样/写回与 ViT 微块重排布局 `vit_at` 落地，整网从 `13.831 ms` 推进到 **`13.308–13.349 ms`**（MARK24 uninstrumented `plain` 中位数）。
3. **`K3_CLEAN` → `K4`（2026-11-17）**：
   - `K3_CLEAN` 合入 `ViT Contract local256 + K64 prefetch` 与 `f02 all48 LCOL`（消除 `d64x64t`，改 `d32x8`），实测 `13.349 → 13.274 ms`（`-0.075 ms`），逐位一致。
   - `K4` 进一步统一零拷贝 `History sampler2D`（`R32G32B32A32_SFLOAT` 双 bank）与 `Tail 32→4 MMA`，实测 Tail `SLM_BANK_CONFLICT_COUNT = 0`。
4. **`K5`（2026-11-17，`-0.756 ms / -5.67%` vs `K2`）**：
   - 整合 Wave 3 五项胜出改造：`Track 1B`、`C64_SUBBAR`、`Front 3A`、`Split L2`（16 个 dispatch 全部 `SLM_BANK_CONFLICT = 0`）与 `Split L0 Unbind`；
   - 全部 `101/101` 改造派发均为 **`128 GRF / 0 spill / 0 a32.ss`**，整网压到 **`12.561 ms`**；连续 60 帧不重置 ping-pong 运动门禁 `60/60` 帧与 `K4` 严格位级 `0.0`。
5. **`K6`（2026-11-18 ~ 19，Pure-Vulkan 最终冻结基线）**：
   - 合入三项正交胜出改造：`W5-1`（`C64` SLM 读合并 `d32x8: 8→2`）、`W5-2 Arm 2B`（`C256 f05` `d32x4→d32x64t`，目标集 `-8.99%`）、`W5-3`（`C256 f04` UGM 事务 `319→193`）；
   - 0-DWM ABBA 实测：**`K5 → K6` `12.561 → 12.475 ms`（`-0.085 ms / -0.68%`）**，**`K2 → K6` `13.308 → 12.472 ms`（`-0.836 ms / -6.28%`）**，`22/22` 帧与 `K5` 严格位级 `0.0`；
   - 同期 **K6-Small Vulkan** 720p 网络设备中位数达到 **`7.889 ms`**；`K6-MULTIRES` 解除了 720p 硬编码门禁，并修复了 `ViT Expand` 在 `live % 32 == 16`（如 `1720×720`、`3840×2160`）下的尾块越界风险。

### 2. 决定性的“撞墙”实证（为什么离开 Pure Vulkan）

在 `K6` 同批测试中，项目对两条理论上能冲破 `<10 ms` 的 Pure Vulkan 方向做了真实 B580 硬件探针，均得到**零 spill 原生指令但决定性负收益**的实证：

- **`W5-4`（Vulkan PhysicalStorageBuffer BDA 硬件 `load_block2d` 探针）**：在 ViT `ord 73..78` 上成功通过 Vulkan 1.3 BDA 发射了原生 `load_block2d.ugm.d16.a64` / `d16v.a64` 且 `0 spill`、位级 `0.0`，但在 Vulkan 行主序与 IGC 代码生成约束下，目标 6 pass 耗时反而 **`+51.13%` 退化**（`0.237 → 0.358 ms`，外推 42 pass 慢 `+0.969 ms`），远不如 `K5/K6` 的微块布局。
- **`W5-5`（Vulkan Xe2 原生 `XMX INT8 s8×s8→s32` ViT FFN 探针）**：成功在 B580 上发射原生 `dpas.8x8 (16|M0) r:d null:d r:b r:b`（`0 spill`），但在线逐行动态量化（归约求 max + 缩放取整 + SLM 打包）与 Expand 升至 256 GRF 降占用，导致 ViT 16 个 FFN pass **`+73.30%` 退化**，整网从 `12.576 ms` 退化到 `13.392 ms`（`+6.49%`）。

**结论**：Pure Vulkan SPIR-V CoopMat 路径在 IGC 编译抽象、寄存器控制、权重带宽与派发间开销上已逼近 **`~12.47 ms`（Full）/ `~7.89 ms`（Small）** 的架构天花板。要继续大幅提速，必须下沉到可以直接掌控 Xe2 硬件原语与寄存器分配的 **Level Zero + Intel ESIMD** 原生栈。

---

## 第四阶段：范式跃迁 — 原生 Level Zero + Intel ESIMD（2026-11-26 ~ 11-27，`12.475 → 8.42 ms`）

项目采用 **Intel oneAPI SYCL ESIMD** + **Level Zero (`System32\ze_loader.dll`)** 对整张推理图进行彻底重写，编译为面向 Xe2 的原生 AOT 镜像 `bmg.zebin`（`-fsycl-targets=spir64_gen -Xs "-device bmg"`），并在全程强制 `/clang:-fno-fast-math /clang:-ffp-contract=off` 保证与 K6 金标数值一致。

### 1. 五项核心架构突破

1. **直接掌控 Xe2 硬件原语**：显式调用 `es::xmx::dpas<8, 8, float>`（SIMD16 `8×16 × 16×16 → 8×16`）与硬件 2D 块读写 `es::load_2d` / `es::store_2d`（含 Attention Key 的**硬件 2D 转置** `Transposed=true` 与 Value 的**硬件 2D VNNI 变换** `Transformed=true`）。
2. **全网 100% `128 GRF / 0 spill / 0 private`**：通过 `ix::grf_size<128>` 强约束与细粒度流水编排，**Full 全部 40 个核、Small 全部 42 个核均达成 128 GRF、0 寄存器溢出、0 私有栈分配**，维持 Xe2 满线程并发。
3. **无损 8-bit 权重显存压缩（带宽减半、0 ULP 误差）**：利用原始网络中 ViT 与 Deep Split 奇数阶段权重的 E4M3 可精确表示特性，在 CPU 加载重排阶段（`materials.hpp::packed_index` + `matrix_packed_u8`）将对应权重压缩为 8-bit 面板（Full 压缩 `66` 个视图 / `110.1 MB`，Small 压缩 `42` 个视图 / `103.8 MB`），在 ESIMD 核内仅用两条位运算（`unpack_weight_u8`）零损耗还原为 FP16 送入 DPAS，**DRAM 权重读取量直接腰斩且与 FP16 逐位一致**。
4. **预录制 Regular Command List + 零 Python 运行时路由**：移除庞大的静态分分辨率 `graph.json` 与 Vulkan SPV；在初始化/改分辨率时动态生成拓扑与显存池，预录制 2 槽 Level Zero 常规命令列表，每帧仅更新 `PixelIO` 参数块后直接重放。
5. **严谨的消融与诚实取舍**：
   - **Stage-1（2026-11-26，14-ordinal 深层核心切片）**：经 8 项单因子消融（有序 N16 Contract/Proj、SplitL0 M8、12 KiB 单核 SplitL2、ViT Attention M16、双缓冲复用、外提 epilogue、L1+L2 cached），相对冻结 K6 Vulkan 从 **`554.82 µs` 降至 `354.27 µs`（`-36.15%`）**，`14/14` 输出逐位一致，全部负优化变体（如 L2 uncached 退化至 `718 µs`、条带 96 行退化至 `554–632 µs`）一律移除。
   - **C32 L3 条带化（`auto K=3` vs `K=0`）**：VTune 实测 `K=3` 确实将 C32 段 DRAM 读带宽从 `45.7 GB/s` 砍半至 `21.0 GB/s`（L3 miss 从 `37.7% → 15.1%`），但新增的条带发射使全图总耗时增加 `+0.287 ms`（`8.428 → 8.715 ms`），因此按实测结果将默认保持为 `K=0`。

### 2. Stage-2 整网纯设备实测成绩（Arc B580）

- **Full (`310.8.0.0`，193 pass / 217 发射 / 40 核，全图 `193/193` 零位差 / 0 ULP)**：
  - `960×540`：`5.436 ms`（batch=64）/ **`5.461 ms`**（batch=1）
  - **`1280×720`**：`8.472 ms`（batch=64）/ **`8.418 ms`**（batch=1）—— **较 K6 Vulkan (`12.475 ms`) 再砍 `-32.5%`**
  - `1600×900`：`12.877 ms`（batch=64）/ **`12.785 ms`**（batch=1）
  - `1920×1080`：`17.379 ms`（batch=64）/ **`17.454 ms`**（batch=1）
- **Small (`310.9.16.0`，95 pass / 107 发射 / 42 核，全图 `95/95` 零位差 / 0 ULP，覆盖 181,870,592 个 FP16 值)**：
  - **`1280×720`**：**`4.776 ms`**（batch=1/64）—— **较 K6-Small Vulkan (`7.889 ms`) 再砍 `-39.46%`**！

---

## 第五阶段：D3D12↔L0 原生桥接、缩放融合与多架构洁净套件（2026-11-27 ~ 11-29，`v0.8.0 → v0.8.2-suite`）

将裸 ESIMD 引擎产品化并接入真实 DX12 游戏的过程中，又依次攻克了跨 API 同步节奏、缩放前后处理瓶颈、离线零依赖解包与多架构隔离分发：

### 1. `v0.8.0`：D3D12↔Level Zero 原生桥与 `event-slots` 步调修复
- 通过 D3D12 `CreateSharedHandle` → `zeMemAllocDevice(ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE)` 实现零拷贝纹理共享；
- 针对首版 GPU 信号量直挂导致的帧步调抖动，在 B580 上系统对比多组并发排队矩阵后，定型 **`NR_V08_PACING=event-slots`**（CPU Event 接力 + 每槽独立缓冲 + 延后 Recover 提交），合成并发负载下 Small 达到 **`79.54 / 76.86 FPS`**、Full 达到 **`60.61 / 60.34 FPS`**，**`>100 ms` 尖峰 `0` 次、绕过 `0` 次**；
- 7 帧端到端宿主实测（含 D3D12 Prepare + L0 Network + D3D12 Recover + 同步）：
  - `720p 原生`：Full **`9.105–9.397 ms`**（vs v0.7.3 最低 PSNR `73.784 dB` / SSIM `0.999979`）；Small **`5.462–5.515 ms`**（最低 PSNR `80.915 dB` / SSIM `0.999992`）；
  - `1080p 原生`：Full **`19.284–19.425 ms`**；Small **`11.735–11.770 ms`**；
  - `1440p 原生`（后续 Track 4 补测）：Full **`32.666–32.978 ms`**；Small **`20.011–20.127 ms`**。

### 2. `v0.8.1`：缩放前后处理大提速、自由分辨率与零 Python 解包器
- 重构 D3D12 Compute Shader（`PrepareY/X` 表放 VRAM + SoA scratch、单 Pass SLM 分块 **`RecoverFused`**），在 `1440p → 720p` 缩放路径上：
  - **Prepare `-39%`**（`0.767 → 0.466 ms`）、**Recover `-72%`**（`1.335 → 0.374 ms`）；
  - **GPU 整链**：Full **`11.008 → 9.804 ms`（`-10.9%`）**，Small **`7.592 → 6.127 ms`（`-19.3%`）**；
  - `42/42` 原矩阵 + `42/42` 自由高度帧（`1440p→600/900`、`1080p→600`）与 `v0.8.0` 严格 **`0 FP16 ULP`** 一致，生命周期 `6/6` 通过。
- 固定通用顺序 `NR → SR`，开放 `IntelInputHeight` 连续自由高度滑块；
- 编写纯 C++17 `/MT`（仅依赖 `KERNEL32.dll`）的零 Python 离线权重解包器 `intel_nr_extract.exe`，支持从用户本地 `nvngx_dlssnr.dll` 纯只读提取并 SHA-256 校验全部 Full (`150`) + Small (`70`) 冷权重。

### 3. `v0.8.0-suite` → `v0.8.1-suite` → `v0.8.2-suite`：洁净套件、B390 隔离路由与三层代理探测
- **`v0.8.0-suite`**：转向零第三方二进制、零模型权重的洁净分发架构，提供双语深色 WPF 管理器与三路线安装（Route 1 原生 DX12 / Route 2 ReShade DX10–12·Vulkan·DX9 + 内置增强视频播放器 / Route 3 OBS·WGC 外部 1:1 捕获）。
- **`v0.8.1-suite`（Arc B390 隔离后端 + B580 43 组 A-B-B-A 诚实裁决）**：
  - 引入 **Arc B390 (`PCI\VEN_8086&DEV_B080`, Panther Lake / Xe3)** 独立隔离后端目录 `nr-intel/b390/{full,small}/{ptl.zebin,nrvk_bridge.dll}`；
  - 在 B580 上完成 **43 组 A-B-B-A** 拆项对照：证实 B390 的 Level Zero Immediate 调度与 `swizzle_mn<4>` 在 B580 上未带来正收益（原生 1440p Full/Small 分别微退 `-1.07%` / `-0.90%`），因此 BMG 主线坚决保持 `v0.8.1` 冻结基线（4 文件 100% 逐字节不变）；同时验证 `Small 1080p dll_align` 相对 NVIDIA/AMD 参考 PSNR 提升 `0.68–0.82 dB`、链路耗时 `+3.28%`，保留为独立画质开关研究。
- **`v0.8.2-suite`（OptiScaler 三层代理 DLL 探测）**：针对非标准 DXGI 加载或冲突游戏，落地「官方 Wiki 兼容表解析 → 本地静态 PE 导入/延迟导入探测与冲突避让 → CLI/GUI 7 代理名自由切换」，离线安装回归通过 **66/66**。

---

## English Summary

This document records the complete end-to-end optimization trajectory of Intel-NR on **Intel Arc B580 (Xe2 / Battlemage)** from the initial Vulkan CoopMat prototype to the current native Level Zero + ESIMD `v0.8.2-suite`:

1. **Vulkan FP16 Waves 1–4 (`v0.4.0`, Oct 2026)**: Full 720p dropped from **50.821 ms (278 dispatches) → 17.450 ms (232 dispatches)** (`-65.7%`, ~2.91×) via AMD-inspired producer/consumer layouts (direct A, tiled B), lifetime reuse, redundant-clear elimination, fusion, and register-aware scheduling; Small dropped from **14.324 ms → 9.980 ms**.
2. **Multi-Res, Stability & Universal DX12 Host (`v0.4.0 → v0.7.3`, Nov 1–7)**: Variable resolution, OptiScaler universal DX12 integration, Small 4–64 KiB alignment GPU-hang fix, color/tone fixes, 1–4× residual extrapolation, and Arc B570 support.
3. **Pure-Vulkan Deep Squeeze (`WINDOW-UNION → K2–K6`, Nov 8–19)**: Full 720p reached **12.475 ms (193 dispatches, 128 GRF / 0 spill)** and K6-Small reached **7.889 ms**. Two decisive hardware probes (`W5-4` Vulkan BDA `block2d`, `+51.13%` slower; `W5-5` Vulkan online dynamic `XMX INT8`, `+73.30%` slower on ViT FFN) proved Pure Vulkan SPIR-V had hit its architectural ceiling.
4. **Native Level Zero + Intel ESIMD (`Stage-1 / Stage-2`, Nov 26–27)**: Rewriting the network in oneAPI SYCL ESIMD with native `es::xmx::dpas<8,8,float>`, hardware 2D block loads/stores (with hardware 2D Transpose & VNNI), 100% `128 GRF / 0 spill` across all 40 Full + 42 Small kernels, and lossless 8-bit E4M3-in-FP16 weight compression cut pure device medians to **8.418–8.472 ms (Full, ~6.0× faster than the 50.821 ms start)** and **4.776 ms (Small, `-39.46%` vs K6-Small)** with **0 ULP / bit-exact** parity against K6.
5. **D3D12↔L0 Bridge, Fusion & Isolated Multi-Arch Suite (`v0.8.0 → v0.8.2-suite`, Nov 27–29)**: Direct D3D12↔L0 shared-handle interop + `event-slots` pacing (`0` spikes >100 ms), `PrepareY/X` (`-39%`) + single-pass `RecoverFused` (`-72%`) cutting `1440p→720p` GPU chain to **9.804 ms (Full)** / **6.127 ms (Small)**, zero-Python C++17 weight extractor, isolated **Arc B390 (`DEV_B080`)** backend routing (keeping BMG frozen after 43-group B580 A-B-B-A verification), and 3-tier OptiScaler proxy DLL selection.
