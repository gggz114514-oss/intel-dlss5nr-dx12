# Arc B390 (`0x8086:0xB080`) 隔离后端集成与路由设计方案

> **实验目录**：`E:\NR-Workspaces-20261015\vulkan\work\EXP-B390-ISOLATED-INTEGRATION-20261129`
> **状态**：离线 CPU 静态提取、SHA256 校验、ABI 审计与路由设计（未修改 `suite-candidate`、未运行 GPU/游戏推理）
> **基线约束**：`v0.8.1` BMG 冻结路径零回归（100% 逐字节不变）

---

## 一、已提取 `v0.9.3` 我方二进制校验与 `dumpbin` ABI/依赖对比

### 1.1 提取来源与 SHA256 校验结果（9/9 匹配 `SHA256SUMS.txt`）

从 `E:\下载\Intel-NR-v0.9.3-B390-Handoff-AllInOne.zip` 内嵌包 `packages/Intel-NR-DX12-v0.9.3-b390-github-noweights.zip` 中仅提取了 9 个我方自有后端文件至 `b390-extract\`（未提取任何第三方 DLL 或模型权重）：

| 包内来源路径 (`Intel-NR-DX12-v0.9.3-b390/`) | 本地提取路径 (`b390-extract/`) | 字节数 | SHA256 (小写) | 校验状态 |
| --- | --- | ---: | --- | --- |
| `payload/nrvk_bridge.dll` | `nrvk_bridge.dll` | 657,408 | `b602d5709b55a20507040e3e77d33501a486fc04a812103647d52c2e04c08c3f` | 通过（与 `full/nrvk_bridge.dll` 同源） |
| `payload/nr-intel/full/nrvk_bridge.dll` | `full/nrvk_bridge.dll` | 657,408 | `b602d5709b55a20507040e3e77d33501a486fc04a812103647d52c2e04c08c3f` | 通过 |
| `payload/nr-intel/full/ptl.zebin` | `full/ptl.zebin` | 2,899,904 | `36ad58bcde711bd7e5dd0b8dcc77cd3568dd1067eabbe6d1a7d52dd47cce6b51` | 通过 |
| `payload/nr-intel/full/bmg.zebin` | `full/bmg.zebin` | 2,924,672 | `7b2806ac9f6bc33cb20cbb421f1e6f29bb887e16b5b2fb41c38f0bc5e6fad83a` | 通过（参考提取，不进套件覆盖 BMG） |
| `payload/nr-intel/full/kernels.spv` | `full/kernels.spv` | 1,255,836 | `66f7d7e7326bec0b4aa291bff75a6b2862a6747a9caedf6f9b844e4edf24114c` | 通过 |
| `payload/nr-intel/small/nrvk_bridge.dll` | `small/nrvk_bridge.dll` | 681,472 | `1c09ffbe26517f99ea6754332020c3e1db6d06fcabbec430d181d89393bef8b8` | 通过 |
| `payload/nr-intel/small/ptl.zebin` | `small/ptl.zebin` | 2,735,864 | `263895e111183377994f7e283e3eb0ae0b849c95cb96be79c0c3c0e0064fe2eb` | 通过 |
| `payload/nr-intel/small/bmg.zebin` | `small/bmg.zebin` | 2,759,928 | `89bd56ef149434a792bf7edb4dfc2c6ee4616677014dd0e751abc46ce3041833` | 通过（参考提取，不进套件覆盖 BMG） |
| `payload/nr-intel/small/kernels.spv` | `small/kernels.spv` | 1,134,460 | `fb75006151dcc5324e6d649a897238edfb007d4adaa404a5d45a418a6b8f0de9` | 通过 |

同时已核对 `v0.9.3` 的 `payload/nr-intel/{full,small}/manifest/` 全部 8 个元数据文件（`engine_matrices.tsv`、`engine_pools.tsv`、`port_network_manifest.json`、`port_network_runtime.txt`），其字节数与 SHA256 与当前 `suite-candidate` 冻结的 `v0.8.1` 清单 **100% 一致**：
- `full/manifest/port_network_manifest.json`：`79,393 B` (`8F7443A3EBC4A978FC4311BCAFEFA7FA40A27C3F0CFC021C43F4B6A44F7D7888`)
- `full/manifest/port_network_runtime.txt`：`146,369 B` (`AD0163FCF2B5CFACCCF26E62F2479BE833A411398547A9D3069D8086567FBEA1`)
- `small/manifest/port_network_manifest.json`：`30,586 B` (`A1F15043EAE3179EE0D7CEA1BFAE56FC3361D7AE256ED394654C0A5A6570B9AC`)
- `small/manifest/port_network_runtime.txt`：`70,908 B` (`F3D91EF3A1E90714E335DF70C886FB22D9945785663B9894E35354BE7FCEC2C8`)

这意味着 **`v0.9.3` B390 后端可直接复用现有 `nr-intel/{full,small}/manifest/` 与用户本地离线提取的 `assets/cold/` 权重**，无需新增或复制一份权重/清单目录。

---

### 1.2 `dumpbin /exports` 与 `/dependents` 对比（`v0.9.3` vs `v0.8.1` 冻结 BMG）

使用 `MSVC 14.44.35207\bin\Hostx64\x64\dumpbin.exe` 对 5 个 DLL 实测对比如下：

| 对比维度 | `v0.8.1` BMG Full (`runtime/nrvk_bridge.dll`) | `v0.8.1` BMG Small (`nr-intel/small/nrvk_bridge.dll`) | `v0.9.3` B390 Full (`b390-extract/full/nrvk_bridge.dll`) | `v0.9.3` B390 Small (`b390-extract/small/nrvk_bridge.dll`) |
| --- | --- | --- | --- | --- |
| 文件大小 | 574,464 B | 604,160 B | 657,408 B | 681,472 B |
| SHA256 (前 12 位) | `0c44e3919d96` | `478625bff72d` | `b602d5709b55` | `1c09ffbe2651` |
| 导出函数总数 | 5 (`ordinal base = 1`) | 5 (`ordinal base = 1`) | 5 (`ordinal base = 1`) | 5 (`ordinal base = 1`) |
| Ordinal 1 / Hint 0 | `NRVK_AttachToBridge` (RVA `0x60C80`) | `NRVK_AttachToBridge` (RVA `0x668D0`) | `NRVK_AttachToBridge` (RVA `0x6DFA0`) | `NRVK_AttachToBridge` (RVA `0x72910`) |
| Ordinal 2 / Hint 1 | `NRVK_ComponentSelfTest` (RVA `0x611D0`) | `NRVK_ComponentSelfTest` (RVA `0x66E20`) | `NRVK_ComponentSelfTest` (RVA `0x6E590`) | `NRVK_ComponentSelfTest` (RVA `0x72F00`) |
| Ordinal 3 / Hint 2 | `NRVK_DiagSetState` (RVA `0x611F0`) | `NRVK_DiagSetState` (RVA `0x66E40`) | `NRVK_DiagSetState` (RVA `0x6E5B0`) | `NRVK_DiagSetState` (RVA `0x72F20`) |
| Ordinal 4 / Hint 3 | `NRVK_PreparedGpuOrderedV1` (RVA `0x61200`) | `NRVK_PreparedGpuOrderedV1` (RVA `0x66E50`) | `NRVK_PreparedGpuOrderedV1` (RVA `0x6E5C0`) | `NRVK_PreparedGpuOrderedV1` (RVA `0x72F30`) |
| Ordinal 5 / Hint 4 | `NRVK_Shutdown` (RVA `0x612B0`) | `NRVK_Shutdown` (RVA `0x66F00`) | `NRVK_Shutdown` (RVA `0x6E670`) | `NRVK_Shutdown` (RVA `0x72FE0`) |
| PE IAT 静态导入 DLL (15 项) | `d3d12.dll`, `bcrypt.dll`, `MSVCP140.dll`, `KERNEL32.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`, 9 项 `api-ms-win-crt-*-l1-1-0.dll` | 完全一致 (15 项) | 完全一致 (15 项) | 完全一致 (15 项) |
| `ze_loader.dll` / oneAPI 静态依赖 | **无**（运行时动态 `LoadLibrary` 系统 `ze_loader.dll`） | **无** | **无** | **无** |

**ABI 结论**：`v0.9.3` Full/Small 与 `v0.8.1` BMG Full/Small 在 PE 导出符号名、Ordinal（1..5）、Hint（0..4）以及静态 DLL 导入表上 **100% 对齐**；不引入额外 oneAPI 或 CRT 静态依赖。

---

## 二、`v0.9.3` 运行时内核选择机制审计（决定隔离与部署方式）

通过只读审计 `v0.9.3` 内置 `IntelBackend.cpp`、`SourceKit/bridge-v081/engine.cpp`、`processor.cpp` 与 `Setup-Intel.ps1`，确认了以下关键行为：

1. **OptiScaler 侧加载路径**（`OptiScaler/dlssnr/backend/IntelBackend.cpp` L296–298 & `Selector.cpp` L98 & `InstallStatus.h` L66）：
   - `Selector::HasIntelInstalled()` 与 `InstallStatus.h` 硬性检查宿主/游戏根目录是否存在 `<target>\nrvk_bridge.dll`。
   - `IntelBackend` 依次尝试加载 `<target>\nr-intel\{small|full}\nrvk_bridge.dll`，若不存在则回退 `<target>\nrvk_bridge.dll`。
   - 同时将 `manifest_dir = <target>\nr-intel\{small|full}\manifest` 传给 `NRVK_AttachToBridge`。
2. **`nrvk_bridge.dll` 侧内核文件选择逻辑**（`engine.cpp` L104–155 & `processor.cpp` L846–870）：
   - `root = manifest.parent_path()`，即 `<target>\nr-intel\{full|small}\`。
   - `family = gpu.device_id() & 0xff00u`：
     - `0xB000` (`is_ptl`) -> 优先加载 `root / "ptl.zebin"`（`ZE_MODULE_FORMAT_NATIVE`），启用 `in_order = true` 与 `C32_STRIPES = auto` 等 PTL/Xe3 优化参数；
     - `0xE200` (`is_bmg`) -> 优先加载 `root / "bmg.zebin"`（`ZE_MODULE_FORMAT_NATIVE`）；
     - 若上述 `.zebin` 缺失或加载异常，回退 `root / "kernels.spv"`（`ZE_MODULE_FORMAT_IL_SPIRV`）；
     - 环境变量 `NR_V08_FORCE_SPIRV=1` 可强制优先尝试 `kernels.spv`；`NR_V08_KERNEL_IMAGE` 可显式指定内核镜像路径。
   - `verify_model()` 仅要求 `parent`（即 `nr-intel/{full|small}/`）下存在 `ptl.zebin`、`kernels.spv`、`.spv`、`bmg.zebin` 之一即可通过前置自检。
3. **跨架构隔离边界风险**：
   - 若直接用 `v0.9.3` 的 `nrvk_bridge.dll` 和 `bmg.zebin` 覆盖 `v0.8.1` 的默认 `runtime/nrvk_bridge.dll` 和 `nr-intel/{full,small}/bmg.zebin`，会改变所有非 B390（如 BMG / Xe2）用户的已验证二进制哈希，破坏现有 `Test-IntelNRSuiteRelease.ps1` 的冻结校验。
   - 因此必须在包内将 B390 后端物理隔离在 `nr-intel/b390/{full,small}/`，**仅在安装部署阶段按硬件探测或用户显式参数路由到目标目录**。

---

## 三、BMG 零回归基线布局 vs B390 隔离后端布局

### 3.1 包内目录布局（`Intel-NR-Suite` 发行根）

| 包内路径 | 归属线路 | 说明与变更策略 |
| --- | --- | --- |
| `runtime/nrvk_bridge.dll` | BMG/默认 Full | **100% 保持不变**（574,464 B，SHA256 `0C44E391...`） |
| `nr-intel/full/bmg.zebin` | BMG/默认 Full | **100% 保持不变**（1,458,280 B，SHA256 `DD42D4EF...`） |
| `nr-intel/small/bmg.zebin` | BMG/默认 Small | **100% 保持不变**（1,383,960 B，SHA256 `A419135D...`） |
| `nr-intel/small/nrvk_bridge.dll` | BMG/默认 Small | **100% 保持不变**（604,160 B，SHA256 `478625BF...`） |
| `nr-intel/{full,small}/manifest/*` | 共享清单（8 文件） | **100% 保持不变**（`v0.8.1` 与 `v0.9.3` 逐字节相同） |
| `nr-intel/{full,small}/assets/cold/` | 共享离线权重缓存槽位 | 保持空目录，用户导入 310.8/310.9 后由 `intel_nr_extract.exe` 填充 |
| `nr-intel/b390/full/ptl.zebin` | **新增：B390 隔离 Full** | 来自 `b390-extract/full/ptl.zebin`（2,899,904 B） |
| `nr-intel/b390/full/nrvk_bridge.dll` | **新增：B390 隔离 Full** | 来自 `b390-extract/full/nrvk_bridge.dll`（657,408 B） |
| `nr-intel/b390/small/ptl.zebin` | **新增：B390 隔离 Small** | 来自 `b390-extract/small/ptl.zebin`（2,735,864 B） |
| `nr-intel/b390/small/nrvk_bridge.dll` | **新增：B390 隔离 Small** | 来自 `b390-extract/small/nrvk_bridge.dll`（681,472 B） |
| `nr-intel/b390/{full,small}/kernels.spv` | **可选兜底（见 3.2 决策）** | 默认不建议强制打入主发行包；或按需放行 SPIR-V 兜底 |

### 3.2 `kernels.spv` 是否打入隔离目录的决策分析

| 方案 | 包含文件 | 原始增量 | ZIP 压缩增量 (`Optimal`) | `Test-IntelNRSuiteRelease.ps1` 影响 | 运行时影响与建议 |
| --- | --- | ---: | ---: | --- | --- |
| **方案 A（推荐默认）**：仅 `ptl.zebin` + `nrvk_bridge.dll` | 4 个文件 | +6,974,648 B (+6.65 MB) | **+1,812,911 B (+1.73 MB)**（总包约 `3.87 MB`） | 保留 `.spv` 在 `$rejectExtensions` 全局禁令，门禁更严 | `engine.cpp` 在 `0xB080` 上直接加载原生 AOT `ptl.zebin`（0 spill），`verify_model()` 识别 `ptl.zebin` 即可通过。 |
| **方案 B（全量兜底）**：含 `kernels.spv` | 6 个文件 | +9,364,944 B (+8.93 MB) | **+2,457,939 B (+2.34 MB)**（总包约 `4.48 MB`） | 需将 `nr-intel/b390/(full\|small)/kernels\.spv` 从 `$rejectExtensions` 特例豁免 | 仅当未来遇到新 PTL 步进/驱动不兼容现有 `ptl.zebin` 时可自动回退 JIT SPIR-V 或启用 `NR_V08_FORCE_SPIRV=1`。 |

**推荐结论**：以**方案 A（4 文件，不含 `kernels.spv`）**作为主发行版默认布局，保持 `.spv` 全局禁用门禁和最小包体（仅增加 `1.73 MB`）；若需在特定测试构建中保留 SPIR-V 兜底，可在 `Build-IntelNRSuite.ps1` 增加 `-IncludeB390SpirvFallback` 开关并同步更新发布校验脚本。

---

## 四、硬件探测、路由激活规则与安全回退

### 4.1 适配器探测与激活条件

安装时（`Install-IntelNR.ps1` / `Install-Routes.ps1`）与 GUI 展示（`Intel-NR-Manager.ps1`）采用统一探测函数 `Get-IntelNrBackendProfile`：

1. 枚举 `Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue` 的 `PNPDeviceID` 与 `Name`（注意：**严禁在脚本中使用被禁止的固定型号字面量**）。
2. **唯一默认触发条件**：存在启用中的 Intel 适配器满足 `PNPDeviceID -match 'PCI\\VEN_8086&DEV_B080'`（`0x8086:0xB080`，Arc B390 / Panther Lake Xe3）。
3. **其他所有硬件（BMG / Xe2 / 非 B390 Intel / 非 Intel 适配器 / 探测失败或无结果）**：一律保持 `'default'`（即冻结 `v0.8.1` BMG 路径），**零行为变更**。
4. **多显卡场景处理**：若机器同时存在集显/独显或未明确选中哪块 GPU，仅当检测到 `VEN_8086&DEV_B080` 且不存在更高优先级的其他独立 Intel 离散卡（或用户显式指定 `-NrBackend b390`）时启用 `'b390'`；同时在 UI 与 CLI 提供显式切换开关。

### 4.2 显式 CLI / UI 覆盖与安全回退

- **CLI 参数**（`Install-IntelNR.ps1`）：新增 `[ValidateSet('auto', 'default', 'b390')][string]$NrBackend = 'auto'`：
  - `auto`（默认）：探测到 `VEN_8086&DEV_B080` 且包内 `nr-intel/b390/{full,small}/{ptl.zebin,nrvk_bridge.dll}` 完整存在时选用 `'b390'`；否则回退 `'default'`。
  - `b390`：强制部署 `nr-intel/b390/`（若包内缺失 B390 载荷则回退 `'default'` 并打印警告，不阻断安装）。
  - `default`：强制部署冻结的 `v0.8.1` BMG 路径（用于多卡切换或回归对比）。
- **GUI 控件**（`Intel-NR-Manager.ps1`）：
  - Header 适配器状态行识别 `DEV_B080` 时显示 `后端路由: B390/PTL 隔离后端 (自动)`，否则显示 `后端路由: 标准/BMG 冻结后端`。
  - 在目标操作栏或参数区提供轻量下拉框 `CmbNrBackend`（`auto` 自动探测 / `default` 标准 BMG / `b390` B390 隔离），传递给 `Install-IntelNR.ps1 -NrBackend ...`。

### 4.3 部署到目标目录时的映射表（`Put-ProcessingRuntime`）

当解析结果为 `b390` 时，**先按现有逻辑部署 `nr-intel\{full,small}\` 共享结构（`manifest\*` + `assets\cold\*`），再按 `b390` 覆盖内核与桥接 DLL**（不往游戏目录写入冗余的 `bmg.zebin`）：

| 目标目录相对路径 (`$relative/...`) | `default` (BMG 冻结，保持不变) | `b390` (B390 隔离激活) |
| --- | --- | --- |
| `nrvk_bridge.dll` | `runtime/nrvk_bridge.dll` (`0C44E391...`) | `nr-intel/b390/full/nrvk_bridge.dll` (`b602d570...`) |
| `nr-intel/full/bmg.zebin` | `nr-intel/full/bmg.zebin` (`DD42D4EF...`) | *(不部署，避免误加载)* |
| `nr-intel/full/ptl.zebin` | *(不部署)* | `nr-intel/b390/full/ptl.zebin` (`36ad58bc...`) |
| `nr-intel/full/manifest/*` | `nr-intel/full/manifest/*` | `nr-intel/full/manifest/*`（共享） |
| `nr-intel/small/bmg.zebin` | `nr-intel/small/bmg.zebin` (`A419135D...`) | *(不部署)* |
| `nr-intel/small/ptl.zebin` | *(不部署)* | `nr-intel/small/ptl.zebin` (`263895e1...`) |
| `nr-intel/small/nrvk_bridge.dll` | `nr-intel/small/nrvk_bridge.dll` (`478625BF...`) | `nr-intel/b390/small/nrvk_bridge.dll` (`1c09ffbe...`) |
| `nr-intel/small/manifest/*` | `nr-intel/small/manifest/*` | `nr-intel/small/manifest/*`（共享） |

> **关键细节**：`Import-Dependencies.ps1` 的 `Resolve-Models` 与 `Test-Model` 只校验 `nr-intel\{full,small}\manifest\*`、`bmg.zebin`、`small/nrvk_bridge.dll` 与 `assets/cold/*.bin`，在包内缓存阶段完全不受影响；`Put-ProcessingRuntime` 在写入目标目录后，`Remove-Installed` 依据 `intel-nr-universal-install.txt` 的 `F`/`D`/`B` 记录可无差别逐文件精确还原，`intel-nr-install.json` 新增字段 `nr_backend = $resolvedBackend`（`'default'` 或 `'b390'`）以便诊断与日志排障。

---

## 五、各文件精确修改清单

| 目标文件 | 精确修改函数/区域 | 改动要点 | 合规与验证注意事项 |
| --- | --- | --- | --- |
| `package/Build-IntelNRSuite.ps1` | 参数与 `Allow` 列表（L2–45） | 新增可选参数 `[string]$B390Extract = ''`（默认或显式指向已校验的 B390 提取目录）；当传入时将 `full/{ptl.zebin,nrvk_bridge.dll}` 与 `small/{ptl.zebin,nrvk_bridge.dll}` 映射为 `nr-intel\b390\{full,small}\...` 并写入 `PACKAGE-MANIFEST.json`。 | 现有 BMG 输入路径、哈希校验与 L79 静态扫描保持原样；`PACKAGE-MANIFEST.json` 自动新增 4 条记录。 |
| `package/source/Install-IntelNR.ps1` | `param(...)` 与提权参数拼接（L1–15, L143–151） | 新增 `[ValidateSet('auto','default','b390')][string]$NrBackend = 'auto'`，并在 UAC 提权重启命令行中透传 `-NrBackend $NrBackend`。 | 严禁出现禁词或绝对路径。 |
| `package/source/Install-Routes.ps1` | 新增 `Resolve-NrBackendProfile`；修改 `Put-ProcessingRuntime`（L69–77）及 `$state`（L172–179） | `Resolve-NrBackendProfile` 探测 `Win32_VideoController.PNPDeviceID` 是否含 `VEN_8086&DEV_B080` 并检查 `nr-intel\b390\` 4 文件完整性，不可用时回退 `'default'`。`Put-ProcessingRuntime` 在 `'b390'` 模式下按 4.3 表分别拷贝 `ptl.zebin` + B390 `nrvk_bridge.dll`（跳过 `bmg.zebin`）与共享 `manifest` + `assets\cold`；写入 `$state.nr_backend`。 | **保持 `default` 路径 100% 等价原逻辑**；不得写死适配器名称或路径。 |
| `package/source/Intel-NR-Manager.ps1` | Header GPU 探测（L473–496）、工具栏 `CmbNrBackend`、安装传参（L968）及 `Invoke-EnhancedVideoPlayer`（L810） | Header 检查 `PNPDeviceID -match 'VEN_8086&DEV_B080'` 并显示当前生效后端；UI 下拉框默认 `'auto'`，允许切换 `'default'` / `'b390'`；调用 `Install-IntelNR.ps1` 时传入 `-NrBackend`。 | 保持 XAML/UTF-8 无 BOM/AST 0 错误。 |
| `package/source/deps/Import-Dependencies.ps1` | `Test-Model` / `Resolve-Models`（L210–284） | **无需修改核心逻辑**（权重提取仍基于 `nr-intel/{full,small}` 模板与 `assets/cold`）；可选在 `Resolve-Models` 提示信息中保持通用描述。 | 零回归风险。 |
| `package/Test-Installer.ps1` | 新增 B390 隔离路由离线冒烟用例（L260 后） | 用虚拟 PE/模拟目录验证：`NrBackend=default` 下目标目录收到冻结 BMG 文件；`NrBackend=b390` 下目标目录收到 `ptl.zebin` 与 B390 `nrvk_bridge.dll` 且不含 `bmg.zebin`，`intel-nr-install.json` 记录 `nr_backend='b390'`，执行 `remove` 后目录字节快照完全还原。 | 纯离线文件校验，不触发 GPU/WMI 依赖假定。 |
| `verification/Test-IntelNRSuiteRelease.ps1` | `$allowedPortableFiles`、Bridge/Zebin 数量断言（L14–68）及 `$forbiddenSource`（L72） | 1) `$allowedPortableFiles` 保留现有白名单并允许 `ptl.zebin`（若启用方案 B 再特例放行 `nr-intel/b390/(full\|small)/kernels\.spv`）；<br>2) 隔离计数检查：精确校验 `runtime/nrvk_bridge.dll` 与 `nr-intel/small/nrvk_bridge.dll` 仍逐字节匹配冻结 BMG，同时若存在 `nr-intel/b390/` 则独立校验 B390 的 2 个 `ptl.zebin` + 2 个 `nrvk_bridge.dll`（总数由 2+2 扩展为 2+2 BMG + 2+2 B390）；<br>3) `$forbiddenSource` 维持不变（所有新脚本不使用 `B580`、`0xE20B`、盘符路径等禁词）。 | 确保 BMG 冻结断言不被弱化，任何对 BMG 文件的意外改动仍会直接 `throw`。 |

---

## 六、打包清单与发版体积影响评估

| 指标 | 当前基线 (`v0.8.1` BMG 套件) | 集成 B390 隔离后端（方案 A：4 文件） | 集成 B390 隔离后端（方案 B：含 `kernels.spv`） |
| --- | ---: | ---: | ---: |
| `PACKAGE-MANIFEST.json` 条目数 | 37 | **41** (+4) | **43** (+6) |
| B390 原始文件增量 | 0 B | +6,974,648 B (+6.65 MB) | +9,364,944 B (+8.93 MB) |
| `Intel-NR-Suite.zip` 总大小 | 2,248,832 B (2.14 MB) | **~4,061,743 B (~3.87 MB)** | **~4,706,771 B (~4.49 MB)** |
| BMG 冻结二进制变更 | — | **0 B（100% 不变）** | **0 B（100% 不变）** |
| 第三方权重/闭源 DLL | 0 | **0**（仍严格纯净发版） | **0** |
