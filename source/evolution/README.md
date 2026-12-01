# Project Source Evolution Archive (`v0.1.0` → `v0.9.2-suite`)

本目录与仓库主线共同完整保存了本项目从最初 **Vulkan Cooperative Matrix (`50.82 ms`)** 演化至 **Intel Level Zero ESIMD XMX (`5.4–9.1 ms`)** 以及 **统一原生 DX12 Presenter 全栈套件 (`v0.9.2-suite`)** 的全部历史里程碑源码，防止任何一代关键设计、着色器、ESIMD 内核或桥接实现遗失。

> **合规声明**：所有源码归档均不含第三方闭源二进制（`.exe`/`.dll`/`.zebin`/`.spv`）、模型权重（`.bin`）或 NVIDIA 专有 SDK 头文件。

---

## 全演化代际总览

| 代际 | 版本里程碑 / Git Tag | 核心技术路线与突破 | 仓库源码路径 |
| --- | --- | --- | --- |
| **第 1 代：Vulkan CoopMat 起步与算子融合** | `v0.1.0-experimental`<br>`v0.2.0-experimental`<br>`v0.3.0-multires` | 原生 Vulkan FP16 操作数 / FP32 累加 Cooperative Matrix，探索 Swin/Attention/FFN/DS/UPS 布局与 producer-consumer 融合（720p 从 `50.82 ms` 逐步压低至 `~20 ms`） | - [source/vulkan](../vulkan)<br>- [source/bridge](../bridge)<br>- [source/network](../network)<br>- [source/network-fp16-20261027](../network-fp16-20261027)<br>- [source/network-small-20261028](../network-small-20261028)<br>- [source/network-vk102](../network-vk102)<br>- [source/research-archive](../research-archive) |
| **第 2 代：DX12 通用桥、OptiScaler 覆盖与多分辨率** | `v0.4.0-dx12`<br>`v0.7.3` | 接入 DX12 通用桥接与 OptiScaler DLSS NR Multipass 面板，打通 Full + Small 双模型（310.8 / 310.9）、自由缩放高度与《赛博朋克 2077》/《巫师 3》实机运行 | - [source/optiscaler-overlay](../optiscaler-overlay)<br>- [v073-vulkan-multires/k6-multires](v073-vulkan-multires/k6-multires)<br>- [v073-vulkan-multires/FP16-Next](v073-vulkan-multires/FP16-Next) |
| **第 3 代：Level Zero ESIMD XMX 底层革命（BMG）** | `v0.8.0-suite`<br>`v0.8.1-suite` | 彻底告别 Vulkan，以 Intel oneAPI DPC++ ESIMD + Level Zero 重写全网 XMX 核（720p Full `9.1 ms` / Small `5.4 ms`、`1440p→720p` 融合缩放 `9.8 ms / 6.1 ms`），并引入离线提取器 `intel_nr_extract`、Intel 源厂商 ASI 适配及 `v0.9.1` 静态 `/MT` CRT 桥接 | - [v081-bmg-l0-esimd/bridge](v081-bmg-l0-esimd/bridge)<br>- [v081-bmg-l0-esimd/shaders](v081-bmg-l0-esimd/shaders)<br>- [v081-bmg-l0-esimd/esimd-kernels](v081-bmg-l0-esimd/esimd-kernels)<br>- [v081-bmg-l0-esimd/extractor-v081](v081-bmg-l0-esimd/extractor-v081)<br>- [v081-bmg-l0-esimd/launcher-v081](v081-bmg-l0-esimd/launcher-v081)<br>- [v081-bmg-l0-esimd/build-bmg-mt-template.cmd](v081-bmg-l0-esimd/build-bmg-mt-template.cmd)<br>- [v081-bmg-l0-esimd/Intel-AmdSpoofing-adaptation.py](v081-bmg-l0-esimd/Intel-AmdSpoofing-adaptation.py) |
| **第 4 代：Arc B390 (`Xe3 / PTL`) 隔离后端演进** | `v0.8.1-suite` / `v0.9.3-b390` | 面向 Panther Lake `0xB0xx` 的隔离后端：`ptl.zebin` + `kernels.spv` 自适应加载、Level Zero Immediate/Resident 调度、自适应 2D Workgroup Swizzle 与双路 `~Engine()` 同步修复 | - [v093-b390-l0-esimd/bridge-v081](v093-b390-l0-esimd/bridge-v081)<br>- [v093-b390-l0-esimd/esimd-kernels](v093-b390-l0-esimd/esimd-kernels)<br>- [v093-b390-l0-esimd/scripts](v093-b390-l0-esimd/scripts)<br>- [v093-b390-l0-esimd/docs/HANDOVER-B390-DEVELOPER.md](v093-b390-l0-esimd/docs/HANDOVER-B390-DEVELOPER.md) |
| **第 5 代：统一 DX12 Presenter 全栈图形增强套件** | `v0.8.2-suite`<br>`v0.9.0-suite`<br>`v0.9.1-suite`<br>`v0.9.2-suite` | 统一自建原生 DX12 Presenter（Stage 1 XMX NR + Stage 2 Intel VSR / XeSS 2 / FSR 4 XMX + Stage 3 XeFG 2×/3×/4× + XeLL + 双光流热切）、RE 引擎原生喂帧、MPC-HC 实时视频增强、WPF 管理器与控制页、`/MT` 零 CRT 崩溃修复、默认 `WDA_NONE` 录屏修复 | - [source/intel-nr-suite](../intel-nr-suite) |

---

## 延伸阅读
- 完整性能优化编年史：[docs/optimization/FULL-HISTORY.md](../../docs/optimization/FULL-HISTORY.md)
- 套件构建与源码说明：[source/intel-nr-suite/README.md](../intel-nr-suite/README.md)
- 全部历史 Git Tag 均完整保留在仓库历史中，可用 `git tag -l` 与 `git checkout <tag>` 随时回溯任意时间点。
