# Arc B390 (`v0.9.3`) 源码提取、无损 Diff 审计与 Arc B580 (BMG) 验证计划

> **状态**：纯离线 CPU 审计与计划编制完成（未运行任何 GPU 负载、模型推理或游戏进程；未修改任何现有工程/发布/游戏目录或 `GPU.lock`）  
> **来源归档**：`E:/下载/Intel-NR-v0.9.3-B390-Handoff-AllInOne.zip`（只读读取，内含 `packages/Intel-NR-v0.9.3-B390-SourceKit.zip`、`HANDOFF-v0.9.3-NEXT-AGENT.md`、`RELEASE-NOTES-v0.9.3.md`）  
> **本线解包审计目录**：[sourcekit-audit](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-B390-ISOLATED-INTEGRATION-20261129/sourcekit-audit/Intel-NR-v0.9.3-B390-SourceKit)（共 282 个条目）  
> **BMG `v0.8 / v0.8.1` 现行基线对照路径（只读）**：  
> - 桥接运行时（`v0.8.1` `EventSlots` + `RecoverFused`）：[pacing/bridge](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-NRVK-BRIDGE-V08-20261127/pacing/bridge)（`engine.cpp`, `engine_api.hpp`）、[v081-candidate/bridge](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-NRVK-BRIDGE-V08-20261127/v081-candidate/bridge)（`processor.cpp`, `frame.hlsl`, `controls_status.inc`, `nr_resample.h`）及 [bridge](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-NRVK-BRIDGE-V08-20261127/bridge)（`v0.8` 原始参考）  
> - ESIMD 内核与生成头：[build/{full,small}](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-NRVK-BRIDGE-V08-20261127/build)、[pacing/build/{full,small}](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-NRVK-BRIDGE-V08-20261127/pacing/build)、[EXP-L0-ESIMD-STAGE2-20261126](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-ESIMD-STAGE2-20261126)、[EXP-L0-ESIMD-SMALL-20261127](file:///E:/NR-Workspaces-20261015/vulkan/work/EXP-L0-ESIMD-SMALL-20261127)

---

## 基线谱系总览（为什么 `SourceKit v0.9.3` 与 BMG `v0.8.1` 存在多代差异）

经核对 `SHA-256` 与 `SourceKit` 内置文档（`docs/B390-V2-AMD-Comparison-and-Architecture-Plan.md` 第 150–188 行），本地 BMG 封板基线（`EXP-L0-NRVK-BRIDGE-V08-20261127` + `dist/B390-DevKit-v0.8.1`）处于 **`v0.8.1`** 节点（`full` 40 核 / `small` 42 核、`float*` 历史与 FP32 共享缓冲、无 `quant_e4m3`），而 `Intel-NR-v0.9.3-B390-SourceKit` 在移植后连续演进了 `v0.8.2` → `v0.9.2` → `v0.9.3`（`full` 55 核 / `small` 57 核）。因此对 `SourceKit` 的所有差异必须**严格分层**：

1. **`v0.9.3` 目标无损改动（本报告核心移植对象）**：
   - **无损改动 #1**：Level Zero 运行时默认调度（`RESIDENT=1`, `IMM=1`, `COMPRESS=0`, `HIGH_PRIO=0`）与 `~Engine()` / `~NativeList()` 双路 Host Sync 修复；
   - **无损改动 #2**：自适应 2D Workgroup Swizzle（`swizzle_mn<4>`，`Dense<0>` / `DenseN16` / `VitQkv`）。
2. **`v0.8.2`–`v0.9.2` 累积演进改动（需决定是否单独隔离评估，不可与 #1/#2 混入同一 0-ULP 验证门禁）**：
   - `quant_e4m3` 激活截断、`history16`、C32/C64/C128 8-bit 存储、`IO16` 默认半精度共享堆、`CONST_HEADS`、`GPU_SYNC`、`IN_ORDER`、`Small dll_align`、`DenseN16 N=32` / `VitQkv Rows=32` 展宽、以及外围压缩/画质后处理开关。
3. **仅文档规划、未进入代码的实现项**：`NR_FIXP`、`NR_VOMERGE`、`NR_SACT`、`Passes (fast)`。

---

## 第一部分 — 无损改动 #1：Level Zero 调度与 `~Engine()` 双路同步修复

### 1.1 精确源码 Diff Hunk 审计

对比 `SourceKit` 与 BMG `v0.8.1`（`pacing/bridge/engine.cpp`、`pacing/build/{full,small}/recorded_stage2.hpp`、`pacing/build/{full,small}/frozen_runner.inc`、`EXP-L0-ESIMD-STAGE2-20261126/stage2.cpp`）：

#### (1) `recorded_stage2.hpp`（`bridge-v081/generated/{full,small}/recorded_stage2.hpp`）
> **注意**：`SourceKit` 中 `esimd-kernels/{full,small}/recorded_stage2.hpp` **不含** `L0_IMM` / `fnCmdListHostSync` 等运行时扩展（`scripts/Rebuild-AOT-Model.ps1` 第 13 行同步头文件时刻意排除了 `recorded_stage2.hpp` 与 `graph.hpp`）。`full` 与 `small` 在 `bridge-v081/generated/` 下的 `recorded_stage2.hpp` 完全一致（0 行差异）。

- **新增成员与 L0 扩展指针加载**（`recorded_stage2.hpp` L98–120, L243–269）：
```cpp
// SourceKit bridge-v081/generated/{full,small}/recorded_stage2.hpp L101-106, L116-120
    bool skip_barriers=false;
    int l0_compress=1, l0_resident=1, l0_high_prio=1, l0_imm=1;
    ze_context_handle_t context = nullptr;
    ze_command_queue_handle_t queue = nullptr;
    ze_command_list_handle_t list = nullptr;
    ze_command_list_handle_t imm_list = nullptr;
...
    decltype(&zeContextMakeMemoryResident) fnMakeResident = nullptr;
    decltype(&zeContextEvictMemory) fnEvictMemory = nullptr;
    decltype(&zeCommandListCreateImmediate) fnCmdListCreateImm = nullptr;
    decltype(&zeCommandListHostSynchronize) fnCmdListHostSync = nullptr;
    decltype(&zeCommandListImmediateAppendCommandListsExp) fnImmAppendLists = nullptr;
```
- **环境变量默认值与能力检测**（`recorded_stage2.hpp` L261–292）：
```cpp
        auto env_int=[](const char* name,int def){
            const char* v=std::getenv(name);
            return (v && *v) ? std::atoi(v) : def;
        };
        l0_compress=env_int("NR_V08_L0_COMPRESS",0);
        l0_resident=(env_int("NR_V08_L0_RESIDENT",1)!=0 && fnMakeResident!=nullptr) ? 1 : 0;
        l0_high_prio=(env_int("NR_V08_L0_HIGH_PRIO",0)!=0) ? 1 : 0;
        l0_imm=(env_int("NR_V08_L0_IMM",1)!=0 && fnCmdListCreateImm && fnCmdListHostSync && fnImmAppendLists) ? 1 : 0;
```
  - 若 `l0_high_prio == 1` 且 `zeCommandQueueCreate(..., ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH)` 失败，则自动回退到 `ZE_COMMAND_QUEUE_PRIORITY_NORMAL`（L275–282）。
  - 若 `l0_imm == 1`，则创建 **`ZE_COMMAND_QUEUE_FLAG_IN_ORDER`、`ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS`** 的 Immediate CommandList（`fnCmdListCreateImm(context, device, &iq, &imm_list)`，失败则回退 `imm_list = nullptr; l0_imm = 0;`）（L283–290）。
  - 注意：`NativeList` 默认常规列表 `list` 仍严格保持 `ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY` 与 `queue_flags = ZE_COMMAND_QUEUE_FLAG_EXPLICIT_ONLY`（L75–78 `static_assert` 未改）。
- **`alloc()` 中的内存驻留与压缩提示**（`recorded_stage2.hpp` L336–363）：
```cpp
    template<class T> T* alloc(std::size_t n, bool host = false, bool compressible = true) {
        ...
            const bool want_comp = (l0_compress == 1) || (l0_compress == 2 && compressible);
            if (want_comp) d.pNext = &comp;
            ze_result_t rc = zeMemAllocDevice(context,&d,n*sizeof(T),64,device,&ptr);
            if (rc != ZE_RESULT_SUCCESS && d.pNext) {
                d.pNext = nullptr;
                rc = zeMemAllocDevice(context,&d,n*sizeof(T),64,device,&ptr);
            }
            check(rc, "zeMemAllocDevice");
            if (l0_resident && fnMakeResident && n > 0) {
                if (fnMakeResident(context,device,ptr,n*sizeof(T)) == ZE_RESULT_SUCCESS)
                    resident_allocs.emplace_back(ptr,n*sizeof(T));
            }
```
  - 同时 `host` 与 `device` 分配均设置了 `ZE_HOST_MEM_ALLOC_FLAG_BIAS_CACHED` / `ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_CACHED`（相对 BMG `v0.8.1` 的 `{ZE_STRUCTURE_TYPE_...}` 零 flags）。
- **`~NativeList()` 双路同步与资源回收**（`recorded_stage2.hpp` L132–146）：
```cpp
    ~NativeList() {
        if (imm_list && fnCmdListHostSync) fnCmdListHostSync(imm_list,UINT64_MAX);
        if (queue) zeCommandQueueSynchronize(queue,UINT64_MAX);
        if (imm_list) zeCommandListDestroy(imm_list);
        if (list) zeCommandListDestroy(list);
        ...
        if (fnEvictMemory && context && device)
            for (const auto& r : resident_allocs) fnEvictMemory(context,device,r.first,r.second);
```

#### (2) `engine.cpp`（`bridge-v081/engine.cpp` vs `pacing/bridge/engine.cpp`）
- **`~Engine()` 双路同步修复**（`engine.cpp` L243–256 vs `pacing/bridge/engine.cpp` L117–120）：
```cpp
// BMG pacing/bridge/engine.cpp L117-120:
    ~Engine() {
        if(frames[0].list||frames[1].list)gpu.zeCommandQueueSynchronize(gpu.queue,UINT64_MAX);
        for(auto& f:frames)if(f.list)gpu.zeCommandListDestroy(f.list);
    }

// SourceKit bridge-v081/engine.cpp L243-256:
    ~Engine() {
        bool any_list=false;
        for(const auto& f:frames)any_list|=(f.list!=nullptr);
        if(any_list){
            if(gpu.imm_list && gpu.fnCmdListHostSync)
                gpu.fnCmdListHostSync(gpu.imm_list,UINT64_MAX);
            gpu.zeCommandQueueSynchronize(gpu.queue,UINT64_MAX);
        }
        for(auto& f:frames){
            if(f.wait_list)gpu.zeCommandListDestroy(f.wait_list);
            if(f.signal_list)gpu.zeCommandListDestroy(f.signal_list);
            if(f.list)gpu.zeCommandListDestroy(f.list);
        }
    }
```
- **提交与 Drain 路径双分支**（`engine.cpp` L344–386）：
  - `submit_gpu_sync()`：`gpu.imm_list` 非空时直接调用 `fnWaitSem(gpu.imm_list, ...)` → `fnImmAppendLists(gpu.imm_list, 1, &f.list, ...)` → `fnSigSem(gpu.imm_list, ...)`；否则走常规队列 3-list batch `{f.wait_list, f.list, f.signal_list}`。
  - `execute()`（CPU Event 路径）：`gpu.imm_list` 非空时用 `fnImmAppendLists(gpu.imm_list, 1, &f.list, ...)`；否则用 `zeCommandQueueExecuteCommandLists(gpu.queue, 1, &f.list, nullptr)`，随后调用 `drain()`。
  - `drain()`：`if(gpu.imm_list && gpu.fnCmdListHostSync) gpu.fnCmdListHostSync(gpu.imm_list, 10000000000ull); else gpu.zeCommandQueueSynchronize(gpu.queue, 10000000000ull);`。

#### (3) `frozen_runner.inc` 与 `stage2.cpp`（权重 `compressible` 参数联动）
在 `bridge-v081/generated/{full,small}/frozen_runner.inc` L33–45 与 `esimd-kernels/{full,small}/stage2.cpp` L33–45：
```cpp
// BMG v0.8.1:
    half* reserve(size_t bytes){
        if(gpu)return reinterpret_cast<half*>(gpu->alloc<unsigned char>(bytes));
        ...
    }
    template<class T> half* upload(const std::vector<T>& w){
        auto* dst=reserve(w.size()*sizeof(T));
// SourceKit v0.9.3:
    half* reserve(size_t bytes,bool is_weight=false){
        if(gpu)return reinterpret_cast<half*>(gpu->alloc<unsigned char>(bytes,false,!is_weight));
        ...
    }
    template<class T> half* upload(const std::vector<T>& w){
        auto* dst=reserve(w.size()*sizeof(T),true);
```
- **作用**：仅当 `NR_V08_L0_COMPRESS=2` 时将 `is_weight=true` 视为不可压缩（跳过权重 CCS 压缩、仅压缩激活）。由于 `v0.9.3` 默认 `NR_V08_L0_COMPRESS=0`，默认情况下不启用任何压缩 hint。

---

### 1.2 与 BMG `v0.8.1` (`NR_PACING_DEFAULT_MODE=1` `CPU Event + 逐槽隔离`) 的交互及 B580 专属风险

1. **为什么 `~Engine()` 必须双路同步（`imm_list` + `queue`）**
   - 当 `NR_V08_L0_IMM=1` 时，`execute()` / `submit_gpu_sync()` 将预录制的常规列表 `f.list` 通过 `zeCommandListImmediateAppendCommandListsExp` 追加到 `gpu.imm_list`（一条独立创建的 Immediate CommandList），而**不再提交到 `gpu.queue`**。
   - 若仅执行 `zeCommandQueueSynchronize(gpu.queue, ...)`（`v0.9.2` 及更早版本或 `v0.8.1` 写法），`imm_list` 上仍在飞的异步任务不会被等待；切换分辨率/模型（`processor.cpp:394-397` 触发 `stop_worker(); engine_drain(*engine); engine.reset();`）或卸载时会直接销毁仍在被引用的 `f.list` / `allocations`，触发 WDDM Hang 或异常崩溃。`v0.9.3` 在 `~Engine()` 与 `~NativeList()` 同时执行 `fnCmdListHostSync(imm_list)` 与 `zeCommandQueueSynchronize(queue)` 才能覆盖混合提交场景。
2. **与 `CPU Event + 逐槽隔离`（`EventSlots`, `NR_PACING_DEFAULT_MODE=1`）的架构交互**
   - **重要区分**：在 BMG `v0.8.1`（`V08-PACING-FIX-REPORT.md`）中，`NR_PACING_DEFAULT_MODE=1` 通过 **`CPU Worker 线程 + CPU Event`** 驱动 `engine_execute()`（`frames` 只有 2 槽，受 `worker` 串行互斥与 `drain()` 保护）。而 `SourceKit` 的 `processor.cpp` 同时引入了 **`NR_V08_GPU_SYNC`（默认开启 `1`）**：
     - 当 `gpu_sync == true`（`NR_V08_GPU_SYNC!=0` 且 L0 外部信号量可用）时，`processor.cpp` **绕过 `run_worker()`**，直接在主提交线程调用 `engine_submit_gpu_sync(*engine, io, value, slot)`，并将 `frames` 扩至 `max_slots=8`（预录 3 槽，对应 `slot_count=3`）；此时 `imm_list` 通过 `fnWaitSem`/`fnImmAppendLists`/`fnSigSem` 形成全 GPU 异步流水线。
     - 当 `NR_V08_GPU_SYNC=0` 时，退回 BMG `v0.8.1` 的 **`CPU Event + EventSlots`** 模式，由 `run_worker()` 逐帧调用 `engine_execute()` → `fnImmAppendLists` + `fnCmdListHostSync`（取代 `zeCommandQueueExecuteCommandLists` + `zeCommandQueueSynchronize`）。
   - **同步竞态风险**：在 `CPU Event` 模式下，`engine_execute()` 内部自带 `drain()`，因此每帧退出前已完成 `fnCmdListHostSync`；但在 `NR_V08_GPU_SYNC=1` + `NR_V08_L0_IMM=1` 模式下，如果连续提交 3 个 `slot` 且驱动上 `imm_list` 仅允许单个 `in-flight` 或 `fnWaitSem` 依赖未完成的 `prepared` fence，`drain()` 仅在切分辨率/退出时调用，需特别验证 `output_ready` fence 与 `imm_list` 之间不存在跨槽乱序或阻塞。
3. **Arc B580 (BMG / Xe2 dGPU) 特有风险点**
   - **风险 A — `imm_list` (`IN_ORDER` Immediate) vs `Regular CommandList` (`EXPLICIT_ONLY`) 与 WDDM Hang**：
     - BMG `v0.8.1` 的 `recorded_stage2.hpp` L74–78 曾显式断言不使用 `IN_ORDER`（`static_assert(!(queue_flags & ZE_COMMAND_QUEUE_FLAG_IN_ORDER))`），依赖常规 FIFO `zeCommandQueueExecuteCommandLists`。而 `l0_imm=1` 创建的是带 `ZE_COMMAND_QUEUE_FLAG_IN_ORDER` 的 `imm_list`（尽管 `f.list` 本身在 BMG `0xE2xx` 上因 `is_ptl=false` 仍保留 `gpu.skip_barriers=false` 与 `EXPLICIT_ONLY`）。
     - 在 B580 上，L0 驱动对 **离散显存 (GDDR6) + 跨 API D3D12 共享资源 + `fnImmAppendLists`** 的 WDDM 提交路径不同于 B390 UMA。在 DX12 `extra=2` 并发压测下，必须拆项实测 `NR_V08_L0_IMM=1` vs `NR_V08_L0_IMM=0` 是否出现 `fence_wait` 毛刺、`bypass > 0` 或 WDDM Hang。
   - **风险 B — `NR_V08_GPU_SYNC` 在 BMG 上的历史前车之鉴**：
     - B580 此前在 `V08-PACING-FIX-REPORT.md` 中对“原 v0.8 GPU 信号量”与“CPU Event + 每槽缓冲”做过完整横评，最终因避免《赛博朋克 2077》跨 API GPU 信号量并发不确定性选定了 `CPU Event + 每槽缓冲`。因此 Test A 验证 BMG 无损改动 #1 时，必须**首先在纯粹 `CPU Event` (`NR_V08_GPU_SYNC=0` 或直接打在 BMG `v0.8.1` `pacing/bridge/engine.cpp` 上) 路径验证 `L0_RESIDENT=1` + `L0_IMM=1` + `~Engine()` 双同步**，再单独评估 `GPU_SYNC`。
   - **风险 C — `NR_V08_L0_COMPRESS=0` 与 `HIGH_PRIO=0`**：
     - B390 实测 `COMPRESS=1` 在 `extra=2` 下触发 >60s WDDM Hang、`HIGH_PRIO=1` 触发 25s 超时。B580（12 GB GDDR6，单计算队列 ordinal 0）同样面临 DX12 3D 队列与 L0 计算队列共享 WDDM 调度器与压缩元表的问题，**在 BMG 上也应严格保持 `COMPRESS=0`、`HIGH_PRIO=0`**。
   - **风险 D — `NR_V08_L0_RESIDENT=1` 对 12 GB 显存游戏的驻留影响**：
     - `MakeResident` 会将所有模型权重（Full ~178 MB + 激活池）与中间张量钉在 VRAM 中直至 `~NativeList()` 调用 `fnEvictMemory`。正常 720p–1440p 游戏无负面影响且能减少页迁移抖动；但在 12 GB 显存极限吃紧的 4K 光追场景下，需确认不会导致 D3D12 资源频繁被驱逐到系统内存（可在《赛博朋克 2077》复验中监控）。

---

## 第二部分 — 无损改动 #2：自适应 2D Workgroup Swizzle（`swizzle_mn<4>`）

### 2.1 精确 Diff 与门控阈值逻辑

对比 `SourceKit`（`esimd-kernels/{full,small}/{native.hpp,vit.hpp}` 与 `bridge-v081/generated/{full,small}/{native.hpp,vit.hpp}`，两者在 `full`/`small` 间完全一致）与 BMG `v0.8.1`（`EXP-L0-NRVK-BRIDGE-V08-20261127/build/{full,small}/{native.hpp,vit.hpp}`）：

#### (1) `native.hpp`：`swizzle_mn<GroupN>`、Dense<0>、DenseN16
- **新增 2D Swizzle 辅助函数**（`native.hpp` L494–505）：
```cpp
template<unsigned GroupN>
ESIMD_INLINE void swizzle_mn(unsigned gm,unsigned gn,unsigned Gm,unsigned Gn,
                             unsigned& om,unsigned& on) {
    const unsigned flat=gm*Gn+gn;
    const unsigned tiles_in_super=Gm*GroupN;
    const unsigned super=flat/tiles_in_super;
    const unsigned rem=flat-super*tiles_in_super;
    const unsigned n_base=super*GroupN;
    const unsigned cur_gn=(n_base+GroupN<=Gn)?GroupN:(Gn-n_base);
    om=rem/cur_gn;
    on=n_base+(rem-om*cur_gn);
}
```
  - 数学性质：将线性 `(gm, gn) ∈ [0, Gm) × [0, Gn)` 一一双射重排为按 `GroupN=4` 列宽度分条（super-tile）遍历的 `(om, on)`；不改变任何线程局部计算顺序、不改变浮点加法/FMA 结合律，理论上 **0 bit / 0 ULP 无损**。
- **`Dense<Kind>`（仅 `Kind==0` 启用，即 ViT FFN Expand `N=4096`）**（`native.hpp` L514–527）：
```cpp
    q.parallel_for<Dense<Kind>>(sycl::nd_range<2>{{aligned_items(active_rows,rows,3),N/32},{3u,2u}},small_grf,
      [=](sycl::nd_item<2> it) SYCL_ESIMD_KERNEL {
        if constexpr (Kind==0) {
            unsigned om=it.get_group(0),on=it.get_group(1);
            if(it.get_group_range(0)>=8u) swizzle_mn<4>(om,on,it.get_group_range(0),it.get_group_range(1),om,on);
            const unsigned m=(om*3u+it.get_local_id(0))*rows,n=(on*2u+it.get_local_id(1))*32;
            if(m>=active_rows) return;
            dense_tile<Kind,4>(x,w,nullptr,nullptr,out,m,n,active_rows);
        } else { ... }
```
- **`DenseN16<Kind, Rows>`（ViT FFN Contract / Out Proj `N=1024`）**（`native.hpp` L550–557）：
```cpp
        constexpr unsigned lm=(Rows==16)?2u:3u;
        constexpr unsigned ln=(Rows==16)?4u:2u;
        unsigned om=it.get_group(0),on=it.get_group(1);
        if(it.get_group_range(0)>=8u) swizzle_mn<4>(om,on,it.get_group_range(0),it.get_group_range(1),om,on);
        const unsigned m=(om*lm+it.get_local_id(0))*Rows,n=(on*ln+it.get_local_id(1))*32;
```
  - **关键版本差异警告（BMG `v0.8.1` 移植必看！）**：
    - `SourceKit v0.9.3` 的 `DenseN16` 在 `v0.9.0` 已被展宽为 **`N/32` 列分块**（`n = ... * 32`，`DenseTile<Blocks>`）；
    - 而我们的 **BMG `v0.8.1` 的 `DenseN16` 仍是 `N/16` 列分块**（`sycl::nd_range<2>{{aligned_items(active_rows,Rows,Rows==16?2:3),N/16},{Rows==16?2u:3u,Rows==16?4u:2u}}`，`n = it.get_global_id(1)*16`）。
    - 因此若仅将无损改动 #2 单独合入 BMG `v0.8.1`（Test B），`DenseN16` 映射必须写为 **`n = (on*ln + it.get_local_id(1)) * 16`**，切不可直接照搬 `*32`！

#### (2) `vit.hpp`：`VitQkv<L2Bypass>`
- **`SourceKit v0.9.3` `vit.hpp` L7–11**：
```cpp
    q.parallel_for<VitQkv<L2Bypass>>(sycl::nd_range<2>{{aligned_items(vit_rows,32,2),96},{2,4}},small_grf,
      [=](sycl::nd_item<2> it) SYCL_ESIMD_KERNEL {
        unsigned om=it.get_group(0),on=it.get_group(1);
        if(it.get_group_range(0)>=12u) swizzle_mn<4>(om,on,it.get_group_range(0),it.get_group_range(1),om,on);
        const unsigned m=(om*2u+it.get_local_id(0))*32,n=(on*4u+it.get_local_id(1))*32;
```
  - **关键版本差异警告**：BMG `v0.8.1` 的 `VitQkv` 使用 `Rows=24`（`aligned_items(vit_rows,24,2)`、`DenseTile<3>`），而 `SourceKit v0.9.3`（源自 `v0.9.0`）使用 `Rows=32`（`aligned_items(vit_rows,32,2)`、`DenseTile<4>`）。若仅合入 swizzle 到 BMG `v0.8.1`，`m` 乘子须保持 `* 24`。

#### (3) 门控阈值与各分辨率实际触发边界核查（重要审计发现！）
根据 `nr_geometry.h` 推导 `levels[6]`（即 ViT token 数 `vit_rows = levels[6].w * levels[6].h`）并与 `manifests/full/port_network_runtime.txt` 及 `bench_final_v093_v093.json` 交叉核验：

| 网络输入分辨率 | Padded (`levels[0]`) | `levels[6]` (`vit_rows`) | `Dense<0>` / `DenseN16` `group_range(0)` (96 行/组, 门控 `>=8`) | `VitQkv` `v0.9.3` (`R=32`, 64 行/组, 门控 `>=12`) | `VitQkv` `v0.8.1` (`R=24`, 48 行/组, 门控 `>=12`) |
|---|---:|---:|---:|---:|---:|
| `960×600` | `960×640` | `16×12 = 192` | `2` (不触发) | `3` (不触发) | `4` (不触发) |
| `1067×600` | `1088×640` | `20×12 = 240` | `3` (不触发) | `4` (不触发) | `5` (不触发) |
| `1280×720` | `1344×768` | `24×12 = 288` | `3` (不触发) | `5` (不触发) | `6` (不触发) |
| `1600×900` | `1600×960` | `28×16 = 448` | `5` (不触发) | `7` (不触发) | `10` (不触发) |
| `1920×1080` | `1920×1088` (`small: 1920×1152`) | `32×20 = 640` | `7` (不触发) | `10` (不触发) | **`14` (触发!)** |
| **`2560×1440`** | `2560×1472` | `40×24 = 960` | **`10` (触发!)** | **`15` (触发!)** | **`20` (触发!)** |
| **`3840×2160`** | `3840×2176` | `60×36 = 2160` | **`23` (触发!)** | **`34` (触发!)** | **`45` (触发!)** |

- **审计发现**：尽管 `RELEASE-NOTES-v0.9.3.md` 文字中提及 "`720p/1080p` 下 `ViT` 快 `5%~7%`"，但依据 `SourceKit` 实际源码门控（`>=8u` 与 `>=12u`），在 `1280×720`（`gr0=3/5`）与 `1920×1080`（`gr0=7/10`）下 `swizzle_mn<4>` **均未达到触发阈值**（与归档数据 `bench_final_v093_v093.json` 中 `720p/1080p` `ViT` 耗时几乎持平 `2.237→2.242 ms`、`4.929→4.947 ms` 的实测数据吻合）；真正全面触发 swizzle 的分辨率是 **`>=1440p`（`vit_rows >= 673` / `705`）**，而在 BMG `v0.8.1` (`VitQkv Rows=24`) 上 `1080p` 会率先触发 `VitQkv` swizzle。
- **验证推论**：在 B580 上测试无损改动 #2 时，**除了常规 12 组矩阵外，必须额外覆盖 `2560×1440` 原生输入（不降采）**，才能真正压测到 `Dense<0>` + `DenseN16` + `VitQkv` 全部三类核的 swizzle 分支路径！

---

### 2.2 Arc B580 (Xe2 / BMG) GRF / L2 / Spill 风险评估与离线 AOT 重编命令

1. **GRF / Spill 风险评估**
   - `swizzle_mn<4>` 仅在 Kernel 入口处做一次标量整除/取模计算（`flat`, `super`, `rem`, `n_base`, `cur_gn`, `om`, `on`），随后即进入原有主循环。
   - **关键注意点**：`Dense<0>` / `DenseN16` / `VitQkv` 均使用 `small_grf`（`grf_size<128>`），且 BMG `v0.8.1` 的 `VitQkv` 是 `DenseTile<3>`（寄存器压力甚至低于 `v0.9.3` 的 `DenseTile<4>`）。`swizzle_mn<4>` 的局部变量生命周期在 `accumulate<>` 之前即可结束（或仅占用 `m, n` 两个标量寄存器），**预计仍为 `max_grf=128, spills=0, private=0`**；但 `SourceKit` 的 `step5_bmg.py` 仅用 `ocloc compile -device bmg` 编译了 `bmg.zebin`，**并未对 BMG 输出执行 `ocloc disasm -device bmg` 的 `.ze_info` 零溢出审计**，因此在 BMG 上重编后**必须做严格离线反汇编门禁**。
2. **L2 缓存局部性风险评估（B580 vs B390）**
   - B580 拥有 **20 Xe2-cores / 18 MiB L2 / 456 GB/s GDDR6**（vs B390 的 12 Xe3-cores / 16 MiB L2 / 136.5 GB/s UMA）。
   - `swizzle_mn<4>` 令 `GroupN=4` 宽度（即 4 个相邻 N-tile 组：`Dense<0>` 覆盖 `4×64=256` 列、`VitQkv` 覆盖 `4×128=512` 列）先沿着 `M` 维推进再切换 `N` super-tile，使多个 Xe2-core 同期共享相同权重面板、同时限制同一时刻活跃激活行范围。
   - **BMG 潜在风险**：在 `1440p`（`gr0=10`, `Gn=16/24/32`）下，`swizzle_mn<4>` 的超块调度会改变工作组在 20 个 Xe2-core 上的发波顺序，尾波（tail wave）对齐可能与线性调度不同；同时 BMG `456 GB/s` 带宽更充裕、算力占比更高，需以 A-B-B-A 实测确认是正收益还是中性/微小波动。
3. **离线 AOT 重编与零溢出审计命令（CPU-only，可在离线环境执行，无需 GPU）**
   本机已确认存在 `C:\Program Files (x86)\Intel\oneAPI\compiler\2026.1` 与 `C:\Program Files (x86)\Intel\oneAPI\ocloc\2026.1\bin\ocloc.exe`（注：`SourceKit` 原脚本使用 `oneAPI 2026.2`，在本地 BMG 环境须显式核对 `2026.1` 工具链行为）：
   ```powershell
   # 1. 在独立候选工作目录内离线编译 BMG AOT（必须保留 -fno-fast-math 与 -ffp-contract=off）
   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
   call "C:\Program Files (x86)\Intel\oneAPI\setvars.bat" >nul
   icx-cl /I"<CANDIDATE_KERNELS>\common\stage1" /I"<CANDIDATE_KERNELS>\common\official" ^
       /nologo /std:c++17 /O2 /clang:-fno-fast-math /EHsc ^
       -Wno-deprecated-declarations -Wno-ignored-attributes /clang:-ffp-contract=off ^
       -fsycl /Qsave-temps /clang:-fno-sycl-dead-args-optimization ^
       -fsycl-targets=spir64_gen -Xs "-device bmg" ^
       /Fe:"<AOT_BUILD>\stage2.exe" "<CANDIDATE_KERNELS>\<model>\stage2.cpp"

   # 2. 对生成的 .out (bmg.zebin) 执行 ocloc disasm 零溢出审计（纯 CPU 离线操作）
   ocloc disasm -file "<AOT_BUILD>\*.out" -device bmg -dump "<AOT_AUDIT>"
   ```
   - **硬审计门禁（解析 `<AOT_AUDIT>\.ze_info`）**：
     - 逐核检查 `grf_count <= 128`（`max_grf=128`）；
     - 全部内核 **`spill_mem_size == 0`**（`spills=0`）；
     - 全部内核 **`private_mem_size == 0`**（`private=0`）；
     - 核对导出内核数量与 `kernel_abi.hpp` 完全匹配（BMG `v0.8.1` 基线：`full=40` 核 / `small=42` 核；若含 `vit_s4.hpp` 则 `full=55` / `small=57`）。

---

## 第三部分 — 其余改动清单与有损/实验路径隔离审计

### 3.1 `SourceKit (v0.9.3)` 相对 BMG `v0.8.1` 的其余改动清单

| 文件 / 模块 | 关键改动内容 | 引入版本 | 是否影响 BMG `v0.8.1` 逐位无损 (`0 ULP`) |
|---|---|---|---|
| `recorded_stage2.hpp` (`bridge-v081/generated/`) | ① 拆分 `open_device()` + `load_module()`；② 放开 `0xE200` 硬编码（有 LUID 时允许所有 `0x8086` GPU + 精确 LUID 比对，无 LUID 时放行 `0xE2xx` 与 `0xB0xx`）；③ 增加 `ZE_MODULE_FORMAT_IL_SPIRV` (`-vc-codegen`) 支持；④ 增加外部信号量扩展指针 (`fnImportSem/fnReleaseSem/fnWaitSem/fnSigSem`) | `v0.8.2`–`v0.8.3` | **无数值影响**（纯设备发现与模块/信号量加载基础设施） |
| `engine.cpp` | ① `load_adaptive_module()` 按 `device_id` (`0xB0xx` / `0xE2xx`) 依次探测 `ptl.zebin` / `bmg.zebin` / `kernels.spv` / `.spv`，支持 `NR_V08_KERNEL_IMAGE` 与 `NR_V08_FORCE_SPIRV=1`；② 新增 `NR_V08_IN_ORDER`（仅 `is_ptl` 默认 `1`，BMG 默认 `0`）；③ 接通 `NR_V08_C32_STRIPES`（`is_ptl` 默认 `"auto"`，BMG 默认 `"0"`）；④ 新增 `NR_V08_PROFILE=1` 13 段计时；⑤ `history` 改为 `half* history[2]` (`history16/next16`) | `v0.8.2`–`v0.9.2` | ①–④ **无数值影响**；⑤ **`history16` 会改变历史帧精度**（相对 `v0.8.1` 的 `float*` 非 0 ULP） |
| `processor.cpp`、`engine_api.hpp`、`frame.hlsl` | ① `NR_PACING_DEFAULT_MODE` 从 `2`（`Late`）修正为 `1`（`EventSlots`，与 `v081-candidate` `build-bridge.cmd` 传宏等价）；② `verify_model()` 兼容 `ptl.zebin` / `kernels.spv` / `.spv` / `bmg.zebin`；③ 新增 `engine_profile()` / `engine_build_id()`；④ 新增 `NR_V08_GPU_SYNC`；⑤ 新增 `NR_V08_IO16`、`NR_V08_FOVEATED`、`NR_V08_COLOUR_LIMIT`、`NR_V08_HUD_FIX`、`NR_V08_HDR_PROTECT`（`Push` 从 96B 扩至 112B） | `v0.8.2`–`v0.9.2` | ①–③ **无数值影响**；④ 改变同步方式；⑤ `IO16=1`（默认）与各后处理开关开启时会改变输出（见 3.2 节） |
| `controls_status.inc` | `resolve_model_controls(c20, f, network)` 直接接收预计算的 `NRSize network`（配合 `foveated` 缩放） | `v0.8.6` | **无数值影响**（未开 `foveated` 时 `network` 相同） |
| `nr_resample.h` | 新增 `nr_filter_axis_foveated()` 与 `nr_fovea_meta_axis()` | `v0.8.6` | **无影响**（仅 `use_fovea==true` 时调用） |
| `nr_geometry.h` (`small`) | 为 `Small` 模型引入 `dll_align`（`1920×1080` 从 `1088` 对齐到 `1152`，对齐 NVIDIA/AMD） | `v0.8.5` | **会改变 `Small 1080p` padding 尺寸**（从 `40.4→49.17 dB` 对齐 RTX 5090，但相对 `v0.8.1` 非 0 ULP） |
| `native.hpp`, `small*.hpp`, `spatial*.hpp`, `vit.hpp`, `deep.hpp`, `split_round1.hpp`, `window_attention.hpp`, `image_boundary.hpp`, `c32_stripes.hpp` | ① 全链路 `quant_e4m3` + `C32/C64/C128` E4M3 `u8` 打包存储；② `StreamW`（注：`weight_stream` 在 `v0.9.3` 实际仍设为 `L1::cached + L2::cached`）；③ `C256` `spatial_strip_rows`；④ `Full` `DeepSplit` 常量头跳过 (`NR_V08_CONST_HEADS`, 默认开)；⑤ `DenseN16 N=32` / `VitQkv Rows=32` / `SplitL0<16>` / `HeadAttention` SLM 展宽；⑥ `history5` `axis_fast` 12-tap 连续块加载；⑦ IGC 2026.2 循环手动展开修复 (`small.hpp`, `small_transition.hpp`) | `v0.8.2`–`v0.9.2` | **重要**：`quant_e4m3` / `axis_fast` / `history16` 会改变相对 `v0.8.1` 的数值（旨在对齐 RTX 5090 `45.3–49.9 dB`）；而 `DenseN16 N=32`、`VitQkv R=32`、`C64/C128 SLM`、`CONST_HEADS` 等在 `v0.9.0`–`v0.9.1` 口径下为无损加速 |
| `build-bridge.cmd`、`build-engine.cmd`、`esimd-kernels/*/build.cmd` | 使用 `%~dp0` 相对路径取代原作者硬编码路径；保留 `/clang:-fno-fast-math /clang:-ffp-contract=off`；`build-engine.cmd` 默认输出至 `bridge-v081/build/{full,small}`；`esimd/*/build.cmd` 默认 `NR_TARGET_DEVICE=ptl` | `v0.8.2` | **无数值影响**（编译 BMG 时需传 `NR_TARGET_DEVICE=bmg`） |

---

### 3.2 有损 / 实验性路径与开关隔离审计（全源码扫描确认）

对 `SourceKit` 全部 `.cpp/.hpp/.h/.inc/.hlsl` 文件进行逐一搜索与默认值核对，结果如下：

1. **量化 / 实验性计算路径（`vit_s4.hpp` + `NR_V08_VIT_S4`）**
   - **代码位置**：`bridge-v081/generated/{full,small}/vit_s4.hpp`、`bindings.hpp`、`deep.hpp`、`frozen_runner.inc`、`esimd-kernels/{full,small}/stage2.cpp`。
   - **实现内容**：包含 `VitQuantS8`、`VitDenseS4`、`VitQkvS4`（`dpas<s4, s8>`，`mode=1/2/3`）和 `VitDenseS8`、`VitQkvS8`（`dpas<s8, s8>`，`mode=4/5`），共新增 15 个 ESIMD 内核。
   - **隔离状态**：**严格隔离、默认关闭**。`frozen_runner.inc` L128–131：
     ```cpp
     if (dev.gpu) {
         const char* s4_env=std::getenv("NR_V08_VIT_S4");
         vit_s4_mode=(s4_env && *s4_env) ? std::atoi(s4_env) : 0;
         if (vit_s4_mode<0 || vit_s4_mode>5) vit_s4_mode=0;
     }
     ```
     默认 `vit_s4_mode = 0` 时，`vit_quant_kind_for(ord, 0)` 恒返回 `0u`，不分配 `q_buf`/`q_scale`（`q_mpad=0`）、`s4_extra_launches=0`，完全走 FP16/u8 主路径。

2. **共享堆半精度 IO 开关（`NR_V08_IO16`）——【重点注意！】**
   - **代码位置**：`bridge-v081/processor.cpp` L267, L425, L447, L460, L655, L891；`frame.hlsl` L31–52；`engine.cpp` L301–307。
   - **隔离状态**：**非默认关闭！默认值为 `1`**（`c->io16 = select_ini_or_env_flag(c->manifest, "NR_V08_IO16", "", 1)`）。
   - **审计结论**：`IO16=1` 将 D3D12↔L0 共享 `color`/`netout` 缓冲由 `RGBA32F` (16 B/px) 降为 `RGBA16F` (8 B/px)，在 `v0.9.2` 测试中相对 `IO16=0` 属于有损近似（文档记录 `PSNR 49.1–54.5 dB`，非 `0 ULP`）。**若在 BMG 上执行 `0 FP16 ULP` 对比验证，测试环境必须显式设置 `NR_V08_IO16=0`**（或在仅移植 `v0.9.3` 两项无损改动的候选分支中不包含 `IO16`）。

3. **外围压缩与画质后处理开关（均默认关闭 `0`）**
   - **`NR_V08_FOVEATED` / `OptiScaler.ini` `IntelFoveated`**：`processor.cpp:select_foveated()` 默认 `0`（禁用外围分辨率压缩）。
   - **`NR_V08_COLOUR_LIMIT` / `OptiScaler.ini` `IntelColourLimit`**：`processor.cpp:888` 默认 `0`（禁用色度 ±1 stop 钳制）。
   - **`NR_V08_HUD_FIX` / `OptiScaler.ini` `IntelHudFix`**：`processor.cpp:889` 默认 `0`（禁用静态 HUD 边沿保护）。
   - **`NR_V08_HDR_PROTECT` / `OptiScaler.ini` `IntelHdrProtect`**：`processor.cpp:890` 默认 `0`（禁用 `hybrid_encode/decode` HDR 保护）。
   - 当以上 4 项均为 `0` 且 `IO16=0` 时，`frame.hlsl` 中 `fovea.x/y/z/w` 全为 `0`，完全退化为与 BMG `v0.8.1` 相同的直通/线性 `Prepare`/`RecoverFused` 逻辑。

4. **全链路 `quant_e4m3` 与 `history16`（无运行开关，编译期固化于 `SourceKit`）**
   - `quant_e4m3`（出现于 44 个头文件）与 `half* history[2]`（`engine.cpp:89, 283`）无运行开关，在 `SourceKit` 中默认生效。在 `v0.9.3` 相对 `v0.9.2` 的口径下它们是基准的一部分（故 `v0.9.3 vs v0.9.2` 为 `PSNR=inf / 0 bit diff`）；但相对本地 BMG `v0.8.1`（无 `quant_e4m3`，用 `float* history`），它们属于 `v0.8.5`/`v0.8.6` 的模型分布对齐改动。

5. **图级有损优化文档引用（`NR_FIXP`、`NR_VOMERGE`、`NR_SACT`、`Passes (fast)`）**
   - **代码扫描实证**：全 `SourceKit` 的 `.cpp` / `.hpp` / `.h` / `.inc` / `.hlsl` 源码中，**`NR_FIXP`、`NR_VOMERGE`、`NR_SACT`、`fast_passes`、`NR_FAST` 的命中数均为 `0`**。
   - 这些标识符**仅出现在文档**（`RELEASE-NOTES-v0.9.3.md`、`HANDOFF-v0.9.3-NEXT-AGENT.md`、`docs/B390-V2-AMD-Comparison-and-Architecture-Plan.md`）中作为未来 `v0.9.4+` / `Stage V2.7` 的待开发计划项（`optiscaler-overlay-v081` 中的 `RRPasses`/`MochizukiRenoPasses` 为 OptiScaler 既有字段，非 Intel `Passes (fast)`）。

---

## 第四部分 — Arc B580 (BMG) 独立拆项自测 A-B-B-A 验证计划

> **执行前提**：本计划当前仅作书面封存；**严禁在未向协调入口申请并获批 `GPU.lock` 独占时段前运行任何 GPU 测试或构建部署**。所有修改与测试构建届时须在独立候选实验目录进行，绝不直接覆盖 `EXP-L0-NRVK-BRIDGE-V08-20261127/dist/`、`bridge/`、`v081-candidate/`、`suite-candidate/`、`Intel-NR-Suite-Ready/` 或游戏安装目录。

### 4.1 实验矩阵与隔离构建策略

为精确归因每项改动在 B580（Xe2 / GDDR6）上的收益、稳定性与数值等价性，**必须直接在 BMG `v0.8.1` 基线源码**（`pacing/bridge/engine.cpp` + `build/{full,small}/recorded_stage2.hpp` + `v081-candidate/bridge/{processor.cpp,frame.hlsl}` + `build/{full,small}/{native,vit}.hpp`）上做最小正交拆项补丁，共建立 4 个隔离对照候选：

- **Baseline (`v0.8.1-BMG`)**：当前已封板 BMG `v0.8.1` 便携包二进制（`EventSlots` CPU Event、`bmg.zebin`、`full` 40 核 / `small` 42 核、`42/42` + `42/42` 0-ULP 金标）。
- **Test A (`v0.8.1 + Lossless #1`)**：**仅合入无损改动 #1**（`recorded_stage2.hpp` + `engine.cpp` + `frozen_runner.inc` 权重标志）：
  - 默认 `NR_V08_L0_RESIDENT=1`、`NR_V08_L0_IMM=1`、`NR_V08_L0_COMPRESS=0`、`NR_V08_L0_HIGH_PRIO=0`；
  - `~Engine()` 与 `~NativeList()` 同时对 `imm_list`（`fnCmdListHostSync`）和 `queue`（`zeCommandQueueSynchronize`）执行同步；
  - 保留 `CPU Event + EventSlots`（`NR_PACING_DEFAULT_MODE=1`）不变，**不合入** `swizzle_mn`、`quant_e4m3`、`IO16` 或 `GPU_SYNC`。
  - *附加子对照（A1 / A2）*：在 Test A 内额外跑一组 `NR_V08_L0_IMM=0`（仅开 `RESIDENT=1` 走 Regular CommandList）vs `NR_V08_L0_IMM=1`（Immediate CommandList），专门排查 B580 上 `imm_list` 在 `extra=2` 并发下是否存在 WDDM Hang 或延迟退化。
- **Test B (`v0.8.1 + Lossless #2`)**：**仅合入无损改动 #2**（`native.hpp` + `vit.hpp` 加入 `swizzle_mn<4>`）：
  - 在 `v0.8.1` 的 `Dense<0>`（`group_range(0)>=8u`）、`DenseN16`（保持 `v0.8.1` 的 `N/16` 列步长 `*(on*ln+local_1)*16`，`group_range(0)>=8u`）、`VitQkv`（保持 `v0.8.1` 的 `Rows=24` 步长 `*(om*2u+local_0)*24`，`group_range(0)>=12u`）中加入 `swizzle_mn<4>`；
  - 保持 Regular L0 队列不变，以 `icx-cl -Xs "-device bmg"` 重编 `bmg.zebin` 并先过离线 `ocloc disasm -device bmg` 零溢出审计（`max_grf=128, spills=0, private=0`）。
- **Test C (`v0.8.1 + Lossless #1 + #2`)**：合并 Test A 与 Test B 全部无损改动，作为最终 BMG 无损升级候选。

### 4.2 A-B-B-A 性能测试规程（消除热节流/频率漂移）

1. **预热**：测试前运行 1 轮 `1280×720` 45 帧 GPU 预热，稳定 B580 核心频率。
2. **交错顺序**：每个用例严格按 **`Base -> Cand -> Cand -> Base`**（4 轮交错取 `Cand` 均值 vs `Base` 均值），每轮跑 `45` 帧（舍弃前 20 帧冷启动，取第 20–44 帧中位数）。
3. **测试分辨率覆盖**（Test B / Test C 必须覆盖 `>=1440p` 以实测 Swizzle 触发分支）：
   - `small`: `1280×720`（门控未触发对照组）、`1920×1080`（`v0.8.1` `VitQkv` `gr0=14` 触发验证）、**`2560×1440`**（`Dense<0>`/`DenseN16`/`VitQkv` 全部触发）；
   - `full`: `1280×720`、`1920×1080`、**`2560×1440`**；
   - 降采组合：`2560×1440 -> 720p`、`2560×1440 -> 600p`、`2560×1440 -> 900p`、`1920×1080 -> 600p`。

### 4.3 硬性验收门禁（全部通过方可晋升）

| 门禁维度 | 验收标准（Test A / Test B / Test C 均须满足） | 参考基准 (`v0.8.1` BMG) |
|---|---|---|
| **1. 离线 ISA 审计** | `ocloc disasm -file bmg.zebin -device bmg` 解析 `.ze_info`：`full` 40/40 核、`small` 42/42 核全部 **`max_grf <= 128`, `spills = 0`, `private = 0`** | `v0.8.1` `bmg.zebin` 全零溢出 |
| **2. 全矩阵逐位等价性** | 原矩阵 **6 组 × 7 帧 = `42/42` 帧** + 新增自由高度 **6 组 × 7 帧 = `42/42` 帧**（合计 **`84/84` 帧**）与 `v0.8.1` 原始 `.rgba32` 输出 **逐字节 SHA-256 一致、`max FP16 ULP = 0`**；额外验证 `2560×1440` 原生输入 `max FP16 ULP = 0` | `V081-ACCEPTANCE-REPORT.md`：`42/42` + `42/42` `0 FP16 ULP` |
| **3. 生命周期测试 (`6/6`)** | `life-full-to-small`、`life-small-to-full`、`life-resize-full`、`life-resize-small`、`life-replay`、`life-structure-sweep` **6/6 全部 PASS**，且切换/析构过程**零挂起、零僵尸进程、零 `status.json` 异常**（重点检验 `~Engine()` 双路同步） | `V081-ACCEPTANCE-REPORT.md`：`6/6 PASS` |
| **4. 合成并发 Pacing (`120` 帧)** | 运行 `concurrent_pacing_bench.exe`（`extra=0` 与 `extra=2`，`Small`、`EventSlots`）：<br>• 两组均 **`bypass = 0`**、**`ring_full = 0`**、**`gpu_timeout = 0`**、**零 WDDM Hang / 超时**；<br>• `FPS` 与 `p99` 帧时不低于 `v0.8.1` 基线（`extra=0` `>=78 FPS` / `~12.57 ms`；`extra=2` `>=76 FPS` / `~13.01 ms`，`max gate < 50 ms`，`>100 ms` 计数为 `0`）；<br>• 对比 `L0_IMM=1` vs `L0_IMM=0`，仅在两者均 `0` 挂起且 `IMM=1` 无回归时保留 `IMM=1`，否则对 BMG 回退 `NR_V08_L0_IMM=0` | `V08-PACING-FIX-REPORT.md`：`extra=0` `79.54 FPS (p99=12.941 ms)`，`extra=2` `76.86 FPS (p99=13.449 ms)`，`max gate=39.791 ms` |
| **5. A-B-B-A 性能门槛** | Test A / Test B 在各分辨率下无显著回退（净变化 `>= -0.5%` 或稳态提速）；Test B 在 `1440p` 仅保留正收益或中性结果，若 BMG 上因 20 Xe2-core 波次分布导致 `1440p` 出现负收益，则仅保留 Test A | `v0.8.1` 7 帧基线：`1440p->720p` Full `9.804 ms` / Small `6.127 ms` |
| **6. 游戏内实机复验（仅 Test C 通过门禁 1–5 后由协调入口授权执行）** | 在《赛博朋克 2077》（≥ 20,000 帧）与《巫师 3：狂猎》次世代 DX12（≥ 20,000 帧）实机验证（保留完整备份与回滚）：<br>• **`nr_stall.log` 零记录**（`bypass=0 / ring_full=0 / gpu_timeout=0`）；<br>• 无新增 `>100 ms` 输出 Fence 毛刺；<br>• 菜单切换模型（Full ↔ Small）与调整 `IntelInputHeight` 滑块触发重配置时**零卡死/零崩溃**；<br>• 帧率与 1% Low 持平或优于 `v0.8.1`（2077 Small 中位参考 `~77.4 FPS` / Full `~46.3 FPS`） | `docs/02-VERIFIED-BASELINE.md` 第 3 节实机记录 |
