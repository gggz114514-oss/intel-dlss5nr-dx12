# Intel NR v0.8.1 架构、桥接 ABI 与权重格式说明

## 1. 运行时总体数据流

```text
Game DX12 SwapChain / NGX Hooks
   │
   ▼
OptiScaler.dll (以 dxgi.dll / winmm.dll / version.dll 等代理加载)
   │  固定通用处理顺序: NR -> SR (-> 游戏/OptiScaler FG)
   │  输入: Color (HDR/LDR), Motion Vectors, Depth, Jitter, Exposure
   │  若开启 [自由高度滑块] (IntelInputHeight != 0 且 < 游戏渲染高度):
   │     在 bridge 内完成降采 -> 低分辨率 NR 推理 -> 融合还原回原生渲染高度
   ▼
nrvk_bridge.dll (payload/nr-intel/{full,small}/nrvk_bridge.dll)
   ├── [D3D12 Stage] Prepare / PrepareY+X / PrepareResample (frame.hlsl -> Prepare*.h)
   │      将游戏纹理整理并写入共享线性 D3D12 资源 (NT Shared Handle -> ZE 导入指针)
   ├── [Sync] CPU Event 接力 + D3D12<->Level Zero 外部信号量 (prepared / completed Fence)
   ├── [Level Zero Regular List] 预录制 2 槽命令列表 (event-slots 默认模式)
   │      Full : 193 pass / 217 ESIMD kernel launches (bmg.zebin, 310.8.0.0 权重)
   │      Small:  95 pass / 107 ESIMD kernel launches (bmg.zebin, 310.9.16.0 权重)
   └── [D3D12 Stage] Recover / RecoverFused (RecoverFused.h)
          单 Pass SLM 分块 FP16 还原并回写输出纹理（跳过无意义 scratch 读写）
   ▼
SR (XeSS / FSR / DLSS) -> Frame Generation (XeFG / FSR3 FG)
```

---

## 2. `bridge-v081` 核心文件职责

| 文件 | 职责 |
|---|---|
| `bridge-v081/engine.cpp` | 封装 Level Zero `Engine`：加载 `bmg.zebin`，根据 `port_network_runtime.txt`、`engine_pools.tsv`、`engine_matrices.tsv` 构造 `Graph`，为每个 slot 预录制 `zeCommandList` 并绑定 D3D12 共享纹理指针及外部信号量 |
| `bridge-v081/processor.cpp` | 导出桥接 C/C++ ABI；管理 D3D12 PSO（`Prepare` / `PrepareY` / `PrepareX` / `Recover` / `RecoverFused`）、多分辨率缓冲池（`nr_resample.h`）、CPU Event 工作线程（`event-slots`）、`status.json` 与 `nr_stall.log` 诊断 |
| `bridge-v081/engine_api.hpp` | `EngineFrame`、`engine_open` / `configure` / `import` / `submit` / `drain` 接口定义 |
| `bridge-v081/bridge_abi.hpp` | `OptiScaler` (`IntelBackend.cpp`) 与 `nrvk_bridge.dll` 间的版本/入口契约 |
| `bridge-v081/frame.hlsl` & `shaders/*.h` | D3D12 Compute Shader（CS 6.0）预编译字节码头文件，含 `v0.8.1` 新增 `RecoverFused` 与优化后的 `PrepareY/X` |
| `bridge-v081/generated/{full,small}/recorded_stage2.hpp` | Level Zero `NativeList`、`StageQueue` 与设备筛选（**B390 适配首要改点 L164 / L207**） |
| `bridge-v081/controls_status.inc` | `NR_V08_PACING`、实时耗时统计与状态 JSON 导出 |

---

## 3. 宿主 (`OptiScaler`) 与用户配置参数

- **固定链路**：`v0.8.1` 已移除 `超分 -> NR`（Post-SR）模式，统一走 `NR -> 超分`。
- **自由分辨率高度滑块**（`OptiScaler.ini` -> `[DlssNr]`）：
  - `IntelInputHeight`：`0` 表示原生分辨率直通；非 `0` 表示在 `nrvk_bridge.dll` 内部降采至指定高度（菜单滑块范围 `240–2160 px`，`Ctrl+左键` 可手动输入 `128–4320`，松手后才触发后端重建以防卡顿）。
- **菜单持久化**：OptiScaler Intel NR 面板内置「**保存设置**」（写入 `OptiScaler.ini`）与「**恢复默认**」按钮。

---

## 4. 冷权重格式与零 Python 离线解包 (`extractor-v081`)

### 权重文件结构
- Full (`310.8.0.0`): `150` 个 `<sha256>__*.bin` 文件（总计 ~286 MB），存于 `payload\nr-intel\full\assets\cold\`。
- Small (`310.9.16.0`): `70` 个 `<sha256>__*.bin` 文件（总计 ~222 MB），存于 `payload\nr-intel\small\assets\cold\`。
- 所有权重在离线阶段已完成 NVIDIA 私有 E4M3 碎片布局到 Intel BMG/PTL XMX FP16 分块的无损转换（含 `transpose16`、`tile256`、`k3_all48_lcol` 与 `ioport_30/70_tail_mma`），**运行时不再读取 `nvngx_dlssnr.dll`**。

### `intel_nr_extract.exe` CLI 与特性
- 源码：`extractor-v081/intel_nr_extract.cpp` + `expected_cold_tables.hpp`（由 `gen_expected_tables.py` 生成，**仅嵌入 150+70 项期望文件名/长度/SHA-256，不含任何权重字节**）。
- 编译属性：MSVC `/std:c++17 /O2 /MT`，`dumpbin /dependents` 仅依赖 `KERNEL32.dll`。
- 命令行：
  ```cmd
  intel_nr_extract.exe --dll <path\to\nvngx_dlssnr.dll> --out <ModelsCacheRoot> --profile <full|small|both>
  ```
- 支持的 NVIDIA `nvngx_dlssnr.dll`（纯只读 PE32+ 资源解析，绝不 `LoadLibrary`）：
  - `310.9.16.0` (`sha256: 2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f`)：内含 `WEIGHTS_HT` 与 `WEIGHTS_CC_SMALL_FP8`，支持 `--profile both` 一键解出全部 Full + Small。
  - `310.8.0.0` (`sha256: 8270b350cd82de5ce89806872cdd6b6a9249b80836b91bbeb3573470744cc206` 或 `e16bcf15e16e13f527491cdf7845b2fe6521a738d8f7c9c721866a8496e1fc8e`)：仅内含 `WEIGHTS_HT`，支持 `--profile full`。
- 强一致性校验：解包出的每个冷权重必须 **100% 通过期望 SHA-256 与字节长度校验**，全部通过后才原子提交到 `<out>\{full,small}\assets\cold`。
