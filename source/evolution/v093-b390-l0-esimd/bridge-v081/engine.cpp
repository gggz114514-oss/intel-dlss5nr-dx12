#include "engine_api.hpp"
#include "frozen_runner.inc"
#include "port_network_bridge_backend_model_identity.inc"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "port_network_bridge_backend_plan.inc"
#include "nr_geometry.h"
#include "nr_network_shape.inc"
#include "port_network_bridge_backend_frozen.inc"

struct NRVK_Backend {
    NRGeometry geometry;
    Plan plan;
    std::string manifest_dir,image_tail16_spv;
    bool direct_images=false;
};
#include "route_transforms.inc"

namespace {
#if defined(NR_SMALL)
constexpr unsigned last_ordinal=94, expected_launches=107;
#else
constexpr unsigned last_ordinal=192, expected_launches=217;
#endif

Graph make_graph(const fs::path& manifest, unsigned width, unsigned height) {
    const NRSize size{width,height};
    NRVK_Backend state{};
    state.geometry=nr_geometry(size,size,size);
    const auto directory=manifest.string();
    route_production_plan(&state,read_plan((manifest/"port_network_runtime.txt").string()),directory.c_str());
    if(!state.direct_images||state.plan.passes.size()!=last_ordinal+1)
        throw std::runtime_error("Unexpected production route");
    Graph g;
    for(const auto& b:state.plan.buffers)
        g.resources.push_back({b.name,b.path,b.bytes,-1});
    for(const auto& p:state.plan.passes) {
        auto& route=g.passes.emplace_back();
        route.name=p.name;
        route.grid={p.gx,p.gy,p.gz};
        if(p.push.size()>route.pc.size())throw std::runtime_error("Oversize push descriptor");
        std::copy(p.push.begin(),p.push.end(),route.pc.begin());
        for(const auto& b:p.bindings){
            const auto& resource=g.resources.at(b.resource);
            if(b.offset+b.bytes>resource.bytes || !route.desc.emplace(b.binding,Descriptor{b.resource,b.offset,b.bytes}).second)
                throw std::runtime_error("Invalid production binding");
        }
    }
    std::ifstream slots(manifest/"engine_pools.tsv");
    unsigned id; int pool; size_t reference_bytes;
    while(slots>>id>>pool>>reference_bytes){
        auto& resource=g.resources.at(id);
        resource.pool=pool;
        g.pools[pool]=std::max(g.pools[pool],resource.bytes);
    }
    if(!slots.eof()||g.pools.empty())throw std::runtime_error("Missing resource pools");
    std::ifstream weights(manifest/"engine_matrices.tsv");
    unsigned ordinal; MatrixView view;
    while(weights>>ordinal>>view.dest>>view.slot>>view.offset>>view.k>>view.n>>view.layout)
        g.passes.at(ordinal).matrices.push_back(view);
    if(!weights.eof()||g.passes.front().matrices.empty())throw std::runtime_error("Missing frozen matrix map");
    return g;
}

}

class Engine {
    struct Frame {
        ze_command_list_handle_t list=nullptr;
        ze_command_list_handle_t wait_list=nullptr;
        ze_command_list_handle_t signal_list=nullptr;
        PixelIO* staging=nullptr;
        PixelIO* device_params=nullptr;
        uint64_t* time=nullptr;
        uint64_t* stage_ts=nullptr;
    };
    struct ProfileSpan {
        const char* name;
        unsigned start_ordinal, end_ordinal;
    };
    static constexpr unsigned max_slots=8;
    fs::path manifest;
    Graph graph;
    NativeList gpu;
    std::unique_ptr<Runner> runner;
    std::array<Frame,max_slots> frames{};
    ze_external_semaphore_ext_handle_t sem_prep=nullptr,sem_done=nullptr;
    unsigned w=0,h=0,pw=0,history_index=0,recorded_launches=0;
    half* history[2]{};
    float history_gain=0;
    std::string stripe_option="0";
    std::string profile_name="level-zero-xe";
    std::string build_name="intel-nr-dx12-v0.8.1-xe";
    bool profile_stages=false;
    std::vector<ProfileSpan> spans;

    static bool is_spirv_bytes(const std::vector<uint8_t>& bytes) {
        if(bytes.size()<4)return false;
        uint32_t magic=0;
        std::memcpy(&magic,bytes.data(),4);
        return magic==0x07230203u;
    }

    void load_adaptive_module() {
        const auto root=manifest.parent_path();
        const unsigned family=gpu.device_id()&0xff00u;
        const bool is_ptl=(family==0xb000u);
        const bool is_bmg=(family==0xe200u);
        profile_name=is_ptl ? "level-zero-ptl" : (is_bmg ? "level-zero-bmg" : "level-zero-xe");
        build_name=is_ptl ? "intel-nr-dx12-v0.9.3-b390" : (is_bmg ? "intel-nr-dx12-v0.9.3-bmg" : "intel-nr-dx12-v0.9.3-xe");

        if(const auto* override_path=std::getenv("NR_V08_KERNEL_IMAGE"); override_path && *override_path){
            const fs::path p=fs::u8path(override_path);
            auto bytes=read_exact<uint8_t>(p,fs::file_size(p));
            const auto fmt=is_spirv_bytes(bytes) ? ZE_MODULE_FORMAT_IL_SPIRV : ZE_MODULE_FORMAT_NATIVE;
            gpu.load_module(bytes,fmt);
            std::fprintf(stderr,"[nrvk-l0] module_override path=%s format=%s\n",
                         p.string().c_str(),fmt==ZE_MODULE_FORMAT_IL_SPIRV?"SPIRV":"NATIVE");
            return;
        }

        const bool force_spirv=(std::getenv("NR_V08_FORCE_SPIRV") && std::strcmp(std::getenv("NR_V08_FORCE_SPIRV"),"1")==0);
        struct Candidate { fs::path path; ze_module_format_t format; };
        std::vector<Candidate> candidates;
        if(!force_spirv){
            if(is_ptl) candidates.push_back({root/"ptl.zebin",ZE_MODULE_FORMAT_NATIVE});
            if(is_bmg) candidates.push_back({root/"bmg.zebin",ZE_MODULE_FORMAT_NATIVE});
        }
        candidates.push_back({root/"kernels.spv",ZE_MODULE_FORMAT_IL_SPIRV});
        candidates.push_back({root/".spv",ZE_MODULE_FORMAT_IL_SPIRV});
        if(force_spirv){
            if(is_ptl) candidates.push_back({root/"ptl.zebin",ZE_MODULE_FORMAT_NATIVE});
            if(is_bmg) candidates.push_back({root/"bmg.zebin",ZE_MODULE_FORMAT_NATIVE});
        }

        std::string last_error="No compatible kernel image (ptl.zebin / bmg.zebin / kernels.spv) found";
        for(const auto& c:candidates){
            if(!fs::is_regular_file(c.path)||!fs::file_size(c.path)) continue;
            try {
                auto bytes=read_exact<uint8_t>(c.path,fs::file_size(c.path));
                const auto fmt=is_spirv_bytes(bytes) ? ZE_MODULE_FORMAT_IL_SPIRV : c.format;
                gpu.load_module(bytes,fmt);
                std::fprintf(stderr,"[nrvk-l0] module_loaded path=%s format=%s device_id=0x%04x profile=%s\n",
                             c.path.filename().string().c_str(),
                             fmt==ZE_MODULE_FORMAT_IL_SPIRV?"SPIRV":"NATIVE",
                             gpu.device_id(),profile_name.c_str());
                return;
            } catch(const std::exception& e){
                last_error=std::string(c.path.filename().string())+": "+e.what();
                std::fprintf(stderr,"[nrvk-l0] module_fallback candidate=%s error=%s\n",
                             c.path.filename().string().c_str(),e.what());
            }
        }
        throw std::runtime_error(last_error);
    }

    void record(Frame& f) {
        const char* io_env=std::getenv("NR_V08_IN_ORDER");
        const bool is_ptl=((gpu.device_id()&0xff00u)==0xb000u);
        const bool in_order=(io_env && *io_env) ? (std::strcmp(io_env,"1")==0)
                                                 : is_ptl;
        const ze_command_list_flags_t cl_flags=in_order
            ? (ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY | ZE_COMMAND_LIST_FLAG_IN_ORDER)
            : ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY;
        const ze_command_list_desc_t desc{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,nullptr,gpu.engine_ordinal,cl_flags};
        gpu.check(gpu.zeCommandListCreate(gpu.context,gpu.device,&desc,&f.list),"Create replay list");
        f.staging=gpu.alloc<PixelIO>(1,true);
        f.device_params=gpu.alloc<PixelIO>(1);
        f.time=gpu.alloc<uint64_t>(2,true);
        if(profile_stages && !spans.empty())
            f.stage_ts=gpu.alloc<uint64_t>(spans.size()*2,true);
        struct Restore {
            NativeList& gpu;
            ze_command_list_handle_t list;
            bool skip_barriers;
            ~Restore(){gpu.list=list;gpu.skip_barriers=skip_barriers;current_list=nullptr;}
        } restore{gpu,gpu.list,gpu.skip_barriers};
        gpu.list=f.list;
        gpu.skip_barriers=in_order;
        current_list=&gpu;
        runner->endpoints.parameters=f.device_params;
        gpu.check(gpu.zeCommandListAppendMemoryCopy(f.list,f.device_params,f.staging,sizeof(PixelIO),nullptr,0,nullptr),
                  "Append PixelIO update");
        gpu.barrier();
        gpu.timestamp(f.time);
        unsigned launches=0;
        const bool striping=(stripe_option!="0");
        StageQueue q([&](const KernelLaunch& k){gpu.launch(k);++launches;});
        if(profile_stages && !spans.empty()){
            size_t span_idx=0;
            for(unsigned i=0;i<=last_ordinal;++i){
                while(span_idx<spans.size() && i>spans[span_idx].end_ordinal) ++span_idx;
                if(span_idx<spans.size() && i==spans[span_idx].start_ordinal)
                    gpu.timestamp(f.stage_ts+2*span_idx);
                const unsigned next_i=runner->record_step(q,i,true,striping);
                if(span_idx<spans.size() && next_i>=spans[span_idx].end_ordinal){
                    gpu.timestamp(f.stage_ts+2*span_idx+1);
                    ++span_idx;
                }
                i=next_i;
            }
        }else{
            for(unsigned i=0;i<=last_ordinal;++i) i=runner->record_step(q,i,true,striping);
        }
        if(!striping && launches!=expected_launches+runner->s4_extra_launches)throw std::runtime_error("Frozen launch count differs");
        recorded_launches=launches;
        gpu.timestamp(f.time+1);
        gpu.check(gpu.zeCommandListClose(f.list),"Close replay list");
        if(gpu.supports_external_semaphores()){
            const ze_command_list_desc_t sd{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,nullptr,gpu.engine_ordinal,ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY};
            gpu.check(gpu.zeCommandListCreate(gpu.context,gpu.device,&sd,&f.wait_list),"Create sem wait list");
            gpu.check(gpu.zeCommandListClose(f.wait_list),"Close initial wait list");
            gpu.check(gpu.zeCommandListCreate(gpu.context,gpu.device,&sd,&f.signal_list),"Create sem sig list");
            gpu.check(gpu.zeCommandListClose(f.signal_list),"Close initial sig list");
        }
    }

public:
    Engine(LUID luid,const char* path,int ordinal):manifest(fs::u8path(path)) {
        const char* prof=std::getenv("NR_V08_PROFILE");
        profile_stages=(prof && std::strcmp(prof,"1")==0);
        if(profile_stages){
#if defined(NR_SMALL)
            spans={
                {"Front",0,0}, {"C32_Enc",1,2}, {"C64_Enc",3,6}, {"C128_Enc",7,10},
                {"C256_Enc",11,16}, {"DeepSplit_Enc",17,24}, {"ViT",25,66},
                {"DeepSplit_Dec",67,74}, {"C256_Dec",75,82}, {"C128_Dec",83,88},
                {"C64_Dec",89,91}, {"C32_Dec",92,93}, {"Tail",94,94}
            };
#else
            spans={
                {"Front",0,0}, {"C32_Enc",1,4}, {"C64_Enc",5,8}, {"C128_Enc",9,16},
                {"C256_Enc",17,40}, {"DeepSplit_Enc",41,72}, {"ViT",73,114},
                {"DeepSplit_Dec",115,146}, {"C256_Dec",147,172}, {"C128_Dec",173,182},
                {"C64_Dec",183,187}, {"C32_Dec",188,191}, {"Tail",192,192}
            };
#endif
        }
        gpu.open_device(&luid,ordinal);
        load_adaptive_module();
    }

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

    const char* profile() const { return profile_name.c_str(); }
    const char* build_id() const { return build_name.c_str(); }

    void configure(unsigned width,unsigned height,unsigned padded_width,unsigned padded_height) {
        w=width;h=height;pw=padded_width;
        graph=make_graph(manifest,w,h);
        const char* stripe_env=std::getenv("NR_V08_C32_STRIPES");
        const bool is_ptl=((gpu.device_id()&0xff00u)==0xb000u);
        stripe_option=(stripe_env && *stripe_env) ? std::string(stripe_env)
                                                 : (is_ptl ? std::string("auto") : std::string("0"));
        DeviceOrCpu dev{&gpu};
        runner=std::make_unique<Runner>(graph,dev,false,0,last_ordinal,stripe_option);
        int dense_rows=32, attn_rows=16;
        if(const char* e=std::getenv("NR_V08_DENSE_ROWS")){ int v=std::atoi(e); if(v==16||v==32) dense_rows=v; }
        if(const char* e=std::getenv("NR_V08_ATTN_ROWS")){ int v=std::atoi(e); if(v==8||v==16) attn_rows=v; }
        if(dense_rows!=32 || attn_rows!=16){
            for(auto& b:runner->frames){ b.dense_rows=dense_rows; b.attention_rows=attn_rows; }
        }
        const auto& tail=graph.passes.back();
        const auto d=tail.desc.at(6);
        const auto& r=graph.resources.at(d.resource);
        const auto word=read_exact<Word>(r.file,r.bytes/2).at(d.offset/2+tail.pc[31]);
        half gain;
        std::memcpy(&gain,&word,2);
        history_gain=float(gain);
        for(auto& p:history)p=gpu.alloc<half>(size_t(pw)*padded_height*4);
        for(unsigned s=0;s<3;++s)record(frames[s]);
        std::fprintf(stderr,"PACING_ZE_REPLAY lists=3 launches=%u c32_stripes=%s queried_l3=%zu pixel_io_bytes=%zu\n",
                     recorded_launches,stripe_option.c_str(),gpu.l3_cache_bytes(),sizeof(PixelIO));
    }

    void* import(HANDLE handle,std::size_t bytes) {
        ze_external_memory_import_win32_handle_t share{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_WIN32,nullptr,
                                                       ZE_EXTERNAL_MEMORY_TYPE_FLAG_D3D12_RESOURCE,handle};
        ze_device_mem_alloc_desc_t d{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC,&share};
        void* p=nullptr;
        gpu.check(gpu.zeMemAllocDevice(gpu.context,&d,bytes,0,gpu.device,&p),"Import D3D12 resource");
        gpu.allocations.push_back(p);
        return p;
    }

    void fill_pixel_io(const EngineFrame& input,PixelIO& pixels) const {
        pixels={};
        if(input.io16) {
            pixels.color16=reinterpret_cast<const half*>(input.color);
            pixels.rgba16=reinterpret_cast<half*>(input.output);
        } else {
            pixels.color=input.color;
            pixels.rgba32=input.output;
        }
        pixels.motion=input.motion;pixels.depth=input.depth;
        pixels.history16=history[history_index];pixels.next16=history[history_index^1];
        pixels.color_pitch=pixels.motion_pitch=pixels.depth_pitch=pixels.output_pitch=input.pitch;
        pixels.history_pitch=pw;pixels.w=pixels.hw=int(w);pixels.h=pixels.hh=int(h);
        pixels.seed=input.seed;pixels.keep_alpha=input.keep_alpha;
        std::copy_n(input.controls,20,pixels.ctl);
        pixels.history_gain=history_gain;
    }

    double read_slot_ms(unsigned slot) {
        auto& f=frames.at(slot);
        const double total_ms=gpu.microseconds(f.time[0],f.time[1])/1000.0;
        if(profile_stages && f.stage_ts){
            std::fprintf(stderr,"[nrvk-prof]");
            double sum_ms=0.0;
            for(size_t i=0;i<spans.size();++i){
                const double ms=gpu.microseconds(f.stage_ts[2*i],f.stage_ts[2*i+1])/1000.0;
                sum_ms+=ms;
                std::fprintf(stderr," %s=%.3f",spans[i].name,ms);
            }
            std::fprintf(stderr," sum=%.3f total=%.3f\n",sum_ms,total_ms);
        }
        return total_ms;
    }

    bool attach_fences(HANDLE prepared_fence,HANDLE network_done_fence) {
        const char* gs_env=std::getenv("NR_V08_GPU_SYNC");
        if(gs_env && std::strcmp(gs_env,"0")==0)return false;
        if(!gpu.supports_external_semaphores())return false;
        sem_prep=gpu.import_d3d12_semaphore(prepared_fence);
        sem_done=gpu.import_d3d12_semaphore(network_done_fence);
        const bool ok=(sem_prep!=nullptr && sem_done!=nullptr);
        std::fprintf(stderr,"[nrvk-l0] gpu_external_semaphore enabled=%u\n",unsigned(ok));
        return ok;
    }

    void submit_gpu_sync(const EngineFrame& input,uint64_t fence_value,unsigned slot) {
        auto& f=frames.at(slot);
        if(!f.list)record(f);
        fill_pixel_io(input,*f.staging);
        ze_external_semaphore_wait_params_ext_t wp{ZE_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_WAIT_PARAMS_EXT,nullptr,fence_value};
        ze_external_semaphore_signal_params_ext_t sp{ZE_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_SIGNAL_PARAMS_EXT,nullptr,fence_value};
        if(gpu.imm_list){
            gpu.check(gpu.fnWaitSem(gpu.imm_list,1,&sem_prep,&wp,nullptr,0,nullptr),"Imm wait ext sem");
            gpu.check(gpu.fnImmAppendLists(gpu.imm_list,1,&f.list,nullptr,0,nullptr),"Imm append graph");
            gpu.check(gpu.fnSigSem(gpu.imm_list,1,&sem_done,&sp,nullptr,0,nullptr),"Imm sig ext sem");
        }else{
            gpu.check(gpu.zeCommandListReset(f.wait_list),"Reset sem wait list");
            gpu.check(gpu.fnWaitSem(f.wait_list,1,&sem_prep,&wp,nullptr,0,nullptr),"Append wait external semaphore");
            gpu.check(gpu.zeCommandListClose(f.wait_list),"Close sem wait list");
            gpu.check(gpu.zeCommandListReset(f.signal_list),"Reset sem sig list");
            gpu.check(gpu.fnSigSem(f.signal_list,1,&sem_done,&sp,nullptr,0,nullptr),"Append signal external semaphore");
            gpu.check(gpu.zeCommandListClose(f.signal_list),"Close sem sig list");
            ze_command_list_handle_t batch[3]={f.wait_list,f.list,f.signal_list};
            gpu.check(gpu.zeCommandQueueExecuteCommandLists(gpu.queue,3,batch,nullptr),"Execute GPU-sync batch");
        }
        history_index^=1;
    }

    double execute(const EngineFrame& input) {
        const unsigned slot=history_index;
        auto& f=frames[slot];
        fill_pixel_io(input,*f.staging);
        if(gpu.imm_list)
            gpu.check(gpu.fnImmAppendLists(gpu.imm_list,1,&f.list,nullptr,0,nullptr),"Imm replay graph");
        else
            gpu.check(gpu.zeCommandQueueExecuteCommandLists(gpu.queue,1,&f.list,nullptr),"Replay recorded graph");
        drain();
        const double total_ms=read_slot_ms(slot);
        history_index^=1;
        return total_ms;
    }

    void drain() {
        if(gpu.imm_list && gpu.fnCmdListHostSync)
            gpu.check(gpu.fnCmdListHostSync(gpu.imm_list,10000000000ull),"Wait for imm graph");
        else
            gpu.check(gpu.zeCommandQueueSynchronize(gpu.queue,10000000000ull),"Wait for recorded graph");
    }
};

Engine* engine_open(LUID luid,const char* manifest,int ordinal){return new Engine(luid,manifest,ordinal);}
void engine_close(Engine* engine){delete engine;}
void engine_configure(Engine& e,unsigned w,unsigned h,unsigned pw,unsigned ph){e.configure(w,h,pw,ph);}
void* engine_import(Engine& e,HANDLE h,std::size_t n){return e.import(h,n);}
double engine_execute(Engine& e,const EngineFrame& f){return e.execute(f);}
bool engine_attach_fences(Engine& e,HANDLE p,HANDLE n){return e.attach_fences(p,n);}
void engine_submit_gpu_sync(Engine& e,const EngineFrame& f,uint64_t v,unsigned s){e.submit_gpu_sync(f,v,s);}
double engine_read_slot_ms(Engine& e,unsigned s){return e.read_slot_ms(s);}
void engine_drain(Engine& e){e.drain();}
const char* engine_profile(const Engine& e){return e.profile();}
const char* engine_build_id(const Engine& e){return e.build_id();}

unsigned engine_plan_check(const char* manifest,unsigned width,unsigned height) {
    auto graph=make_graph(fs::u8path(manifest),width,height);
    DeviceOrCpu cpu{nullptr};
    Runner runner(graph,cpu,true);
    unsigned launches=0;
    StageQueue verify([&](const KernelLaunch& launch){
        std::cout<<"ABI "<<launch.name;
        for(unsigned a=0;a<launch.arg_count;++a)
            std::cout<<' '<<(launch.args[a].pointer?'p':'v')<<launch.args[a].size;
        std::cout<<'\n';
        ++launches;
    });
    for(unsigned i=0;i<=last_ordinal;++i)runner.record(verify,i,true);
    if(launches!=expected_launches)throw std::runtime_error("Host launch inventory changed");
    return launches;
}

