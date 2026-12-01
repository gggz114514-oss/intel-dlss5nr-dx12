# Intel NR v0.8.1 (Arc B580 / BMG) 封板验证基线与校验和

本文档记录 B390 适配对照用的 **B580 (`Xe2`) v0.8.1 封板实测基线**，所有二进制可直接在 B580 硬件上对比回归。

---

## 1. 数值正确性与生命周期门禁（v0.8.1）

- **离线数值逐字节验证**：
  - 原有分辨率矩阵：**`42 / 42` 帧** 与 `v0.8` 逐字节一致（`0 ULP`）。
  - 新增自由高度（包含 `600p`、`900p` 等任意滑块高度）：**`42 / 42` 帧** 与 `v0.8` 逐字节一致（`0 ULP`）。
  - 合计：**`84 / 84` 帧 `0 ULP`**。
- **生命周期测试**：**`6 / 6` 项全部通过**（分辨率切换、热重建、资源释放等）。
- **合成并发 120 帧 Pacing 对比（Small `event-slots` 默认配置）**：
  - 无额外提交：`79.54 FPS` | 平均帧时 `12.572 ms` | `p99 = 12.941 ms`
  - 两次额外提交：`76.86 FPS` | 平均帧时 `13.011 ms` | `p99 = 13.449 ms`
  - 两组均 `bypass = 0`，最大 Fence 等待 `39.791 ms`。

---

## 2. `1440p -> 720p` 降采优化（`PrepareY/X` + `RecoverFused`）七帧 GPU 中位数

| 模型 | Prepare (ms) | Recover (ms) | GPU 整链 (ms) |
|---|---|---|---|
| **Full (`310.8.0.0`)** | `0.767 -> 0.466` | `1.335 -> 0.374` (`3.57x`) | `11.008 -> 9.804` |
| **Small (`310.9.16.0`)** | `0.766 -> 0.467` | `1.328 -> 0.373` (`3.56x`) | `7.592 -> 6.127` |

---

## 3. 实机游戏运行实测（Build #2 `CPU Event + 逐槽隔离` / `v0.8.1` 已装机）

- **《赛博朋克 2077》**：约 `29,694` 帧全程 `nr_stall.log` 零记录（`bypass=0 / ring_full=0 / gpu_timeout=0`）；开启 NR+SR（未开 XeFG 前基础帧率）Small 中位 **`77.4 FPS` (`p90 = 82.0 FPS`, `gpu_ms.chain = 5.60 ms`)**，Full 中位 **`46.3 FPS` (`p90 = 57.6 FPS`)**。
- **《巫师 3：狂猎》次世代 DX12**：约 `80,835` 帧零卡顿（`bypass=0 / ring_full=0 / gpu_timeout=0`，Full `chain = 9.44 ms`）。

---

## 4. 封板二进制 SHA-256 基线

| 文件 | 字节数 | SHA-256 |
|---|---|---|
| `payload/OptiScaler.dll` | `28,482,560` | `1c3b00f962b2163dc1ba037b4f9dc2ee5b71be52add0cb62e5b486c42d057877` |
| `payload/nrvk_bridge.dll` (Full 副本) | `574,464` | `0c44e3919d96de658b010f54cfc5ddf6e0397bc5389ffaf652beb3861ee8701f` |
| `payload/nr-intel/full/nrvk_bridge.dll` | `574,464` | `0c44e3919d96de658b010f54cfc5ddf6e0397bc5389ffaf652beb3861ee8701f` |
| `payload/nr-intel/full/bmg.zebin` | `1,458,280` | `dd42d4efdf95d18148ec9cd2b312efde50c17d155a56aec9e8cfd8885db15b0a` |
| `payload/nr-intel/small/nrvk_bridge.dll` | `604,160` | `478625bff72d658ae55f159a46541756e7dc183fa2c59bd5de2d76077fcb028b` |
| `payload/nr-intel/small/bmg.zebin` | `1,383,960` | `a419135d37848f8e12a0172704483fbf90c782e4d7b9c4010fdb4ece3b4aeaf8` |
| `IntelNR.Launcher.exe` | `654,336` | `ff134e1ecab695ef3481bd9cb113eba1cb5ed8e81048155e5302d78733e008a1` |
| `tools/intel_nr_extract.exe` | `407,552` | `28fe0838d2312313fca627394bfa7474c9c493b1154dcf076762c91a3192c6ce` |
| `PACKAGE-MANIFEST.json` (`1,035` 项) | `237,271` | `4cd1513a11bc7e8dcf44fe6eb88900279dbd963af6da2fe9fc2096fb1525ebdb` |
