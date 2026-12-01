# Intel-NR Suite 通用排障指南（支持一键发给豆包 / DeepSeek / ChatGPT）

如果你在安装或运行中遇到闪退、黑屏、按 `Insert` 没菜单、NR 没生效、帧生成不工作等问题，**不需要自己翻找几十个日志文件**：

## 一、最快排障方法（30 秒发给 AI）

1. 打开 **`Intel-NR-Manager.cmd`**，选中出问题的游戏，点击 **「收集日志 / AI排障单」**（或命令行运行 `Install-IntelNR.ps1 -Target <游戏EXE> -Route logs`）。
2. 工具会在游戏目录自动生成两份文件：
   - **`intel-nr-ai-report-日期时间.md`**（**推荐直接把这个单文件拖进豆包 / DeepSeek / Kimi / ChatGPT**，里面已经自动做好了红黄绿灯体检、关键配置摘录、日志报错提取与排障规则，不含存档和隐私）；
   - **`intel-nr-logs-日期时间.zip`**（完整日志打包，用于向社区/作者反馈）。
3. 把 `.md` 文件发给任意 AI 助手，直接问它：**「请根据这份排障单里的 FATAL/WARN 告诉我怎么修」** 即可。

---

## 二、最常见的 7 类问题速查

### 1. 启动 5–10 秒崩溃（如《赛博朋克 2077》《燕云十六声》等）
- **原因**：`OptiScaler.ini` 中 `[Spoofing]` 同时开了 `Dxgi=true` 与 `StreamlineSpoofing=true`，触发 DEP 崩溃或与游戏防崩规则冲突。
- **解决**：新版安装器已默认改为 `Dxgi=auto`（并对赛博朋克自动设 `Dxgi=false`）。如果是旧安装残留，请用记事本打开游戏目录的 `OptiScaler.ini`，只把 `[Spoofing]` 下的 `Dxgi=` 改为 **`false`**，保留 `StreamlineSpoofing=true`。

### 2. 注入瞬间闪退（刚进画面前崩溃）
- **原因**：常见于 `libxess.dll` 被旧版（如 `1.1.0.21`，15 MB）覆盖掉了游戏自带新版（如赛博朋克 2.5 自带的 `2.0.1.41`，77 MB）。
- **解决**：新版安装器已加入 PE 版本防降级保护；若此前已被覆盖，请在 Steam/Epic「验证游戏文件完整性」恢复游戏自带 `libxess.dll`，再重新安装。

### 3. Intel Arc B390（Panther Lake 核显）用不了或初始化失败
- **必查 4 点**：
  1. 显卡驱动请更新到最新 Intel Arc 驱动（需包含 `System32\ze_loader.dll`，建议 `32.0.101.9175` 及以上）；
  2. 安装最新的微软 **Visual C++ x64 运行库**（`vc_redist.x64.exe`，版本 >= `14.44.35207`）；
  3. 确认游戏目录 `nr-intel\full\` 和 `nr-intel\small\` 下同时存在 **`ptl.zebin`** 和 **`kernels.spv`**（若驱动步进不同，引擎会自动回退 `kernels.spv` JIT 编译，首次进游戏多等 3–6 秒属正常）；
  4. 管理器中的 **NR 后端** 请保持 `auto` 或手动选 `b390`；核显推荐在 `Insert` 菜单中先选 **Small** 模型 + `540p–720p` 内部高度。

### 4. 按 `Insert` 呼出菜单了，但没有 Intel NR / DLSS 5 选项
- **原因 A**：本地导入依赖时选了「官方原版 `OptiScaler.dll`（official）」，官方版不含 Intel NR 扩展——需改导入项目定制 NR 版 `OptiScaler.dll`（`custom`）。
- **原因 B**：跳过了权重导入导致 `nr-intel\{full,small}\assets\cold\` 为空——请在依赖面板导入本地 `nvngx_dlssnr.dll`（`310.9.16.0` 可一次解出 Full 150 + Small 70；`310.8.0.0` 解出 Full 150）。

### 5. 开 DLSS 5 (NR) 后，游戏自带 XeFG 帧生成不生效
- **原因**：游戏原生 XeSS 超分与 DLSS 5 互斥。
- **解决**：游戏设置里把**超分和帧生成都选成 `DLSS`**，由 OptiScaler 在底层通过 `FGInput=dlssg` + `FGOutput=xefg` 自动转接为 XeSS 品质的 XeFG 帧生成（需游戏目录有 `nvngx_dlssg.dll`、`libxess_fg.dll`、`libxell.dll`）。

### 6. 带反作弊的游戏或部分二游（鸣潮、无限暖暖等）注入失败
- 非强内核反作弊/单机游戏：在管理器选择 `optiscaler` 路线后，可在 **代理 DLL** 下拉框切换 `winmm.dll` / `version.dll` / `d3d12.dll` / `winhttp.dll`（管理器已内置官方 Wiki 推荐与 PE 静态探测）。
- 强内核反作弊网游（ACE / EAC / BattlEye / Vanguard 等）：请勿强行 DLL 注入，请卸载注入文件并改用 **Route 3 (`capture`) 零注入外部捕获路线**。

### 7. 画面正常但帧步调偶尔卡顿
- 无需重装，可在启动游戏前设置环境变量对比三种跨 API 同步模式：
  - `NR_V08_PACING=event-slots`（默认，CPU Event 接力 + 双槽预录）
  - `NR_V08_PACING=event-shared`
  - `NR_V08_PACING=late`
