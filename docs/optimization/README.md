# 优化记录总览 / Optimization Record Overview

当前主线版本为 **[v0.8.2-suite](../../README.zh-CN.md)**（**Level Zero + Intel ESIMD 原生后端** + **Arc B390 隔离路由** + **OptiScaler 三层代理 DLL 探测**）。[首页](../../README.zh-CN.md) · [发布说明](../../RELEASE-NOTES.md) · [Small 稳定性经验](SMALL-GPU-HANG-20261103.md)。

**特别鸣谢两个 AMD 社区项目：** [望月 DLSSNR-AMD](https://github.com/mochizuki0323/DLSSNR-AMD) 的网络组织、生产消费布局与模型工具，以及 [TheAutomatic/dlss-5-amd-project](https://github.com/TheAutomatic/dlss-5-amd-project) 的 OPT 通用宿主与游戏接入。[来源与许可边界](AMD-ATTRIBUTION.md)。

## 完整演进路线（Arc B580，1280×720 NR）

请先阅读 **[完整优化历程：从 50.82 ms 到 8.42 ms（Vulkan → Level Zero ESIMD）](FULL-HISTORY.md)**，完整记录项目从早期 Vulkan 278 派发一路演进到当前 Level Zero ESIMD 与洁净多架构套件的全过程：

| 阶段里程碑 | 后端栈 | Full 720p | Small 720p | 备注 |
|---|---|---:|---:|---|
| 2026-10-15 初始基线 | Vulkan FP16 (278 派发) | `50.821 ms` | — | 初始 XMX 协同矩阵基线 |
| 2026-10-27 `v0.4.0-dx12` | Vulkan FP16 (232 / 108 派发) | `17.450 ms` | `9.980 ms` | AMD 方法移植 + 全后端 13 步收口 |
| 2026-11-18 `K6` 冻结 | Pure-Vulkan (193 派发) | `12.475 ms` | `7.889 ms` | 全 128 GRF 0 spill；`W5-4`/`W5-5` 证实纯 Vulkan 撞墙 |
| 2026-11-27 `Stage-2` | Level Zero + ESIMD (纯设备) | **`8.418 ms`** | **`4.776 ms`** | Full 40 核 / Small 42 核全 128 GRF 0 spill、无损 8-bit 权重压缩、全图 0 ULP |
| 2026-11-27~29 `v0.8.0–v0.8.2-suite` | D3D12↔L0 宿主整链 (含 Prepare/Recover/同步) | **`9.105–9.397 ms`** | **`5.462–5.515 ms`** | `event-slots` 零尖峰步调；`1440p→720p` 缩放整链 `9.804 / 6.127 ms` |

## 本目录专题文档

- **[完整优化历程（Vulkan → Level Zero ESIMD）](FULL-HISTORY.md)**：2026-10-15 至 2026-11-29 全部阶段数据、架构转折点与负结论实证。
- **[Vulkan 阶段深度技术复盘](TECHNICAL-RETROSPECTIVE.md)**：展开 Vulkan 阶段 12 个技术主题并链接对应源码。
- **[优化方法与过程](METHODS.md)**：删交接、保留并行、控制寿命及失败后如何追查实现。
- **[Vulkan v0.4 最后一轮 13 步采纳表](ACCEPTED-STEPS.md)**：2026-10-27 全后端 13 步采纳与组合结果。
- **[Small GPU 挂死根因排查笔记](SMALL-GPU-HANG-20261103.md)**：4–64 KiB 缓冲对齐根因分析与验证。
- **[历史流式处理专题](STREAMING.md)** · **[历史构建与验证](BUILD-AND-VALIDATION.md)** · **[历史构建记录 2026-10-24](BUILD-VERIFICATION-20261024.md)**。

> 历史 Vulkan 源码快照（`source/network-fp16-20261027`、`source/network-small-20261028`）与原始 JSON 统计（`full-confirm6.json`、`small-timing.json`）均原样保留用于溯源；当前生产套件源码位于 [`source/intel-nr-suite/`](../../source/intel-nr-suite/README.md)。
