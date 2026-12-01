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
        PixelIO* staging=nullptr;
        PixelIO* device_params=nullptr;
        uint64_t* time=nullptr;
    };
    fs::path manifest;
    Graph graph;
    NativeList gpu;
    std::unique_ptr<Runner> runner;
    std::array<Frame,2> frames{};
    unsigned w=0,h=0,pw=0,history_index=0;
    float* history[2]{};
    float history_gain=0;

    void record(Frame& f) {
        const ze_command_list_desc_t desc{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,nullptr,gpu.engine_ordinal,
                                           ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY};
        gpu.check(gpu.zeCommandListCreate(gpu.context,gpu.device,&desc,&f.list),"Create replay list");
        f.staging=gpu.alloc<PixelIO>(1,true);
        f.device_params=gpu.alloc<PixelIO>(1);
        f.time=gpu.alloc<uint64_t>(2,true);
        struct Restore {
            NativeList& gpu;
            ze_command_list_handle_t list;
            ~Restore(){gpu.list=list;current_list=nullptr;}
        } restore{gpu,gpu.list};
        gpu.list=f.list;
        current_list=&gpu;
        runner->endpoints.parameters=f.device_params;
        gpu.check(gpu.zeCommandListAppendMemoryCopy(f.list,f.device_params,f.staging,sizeof(PixelIO),nullptr,0,nullptr),
                  "Append PixelIO update");
        gpu.barrier();
        gpu.timestamp(f.time);
        unsigned launches=0;
        StageQueue q([&](const KernelLaunch& k){gpu.launch(k);++launches;});
        for(unsigned i=0;i<=last_ordinal;++i)runner->record(q,i,true);
        if(launches!=expected_launches)throw std::runtime_error("Frozen launch count differs");
        gpu.timestamp(f.time+1);
        gpu.check(gpu.zeCommandListClose(f.list),"Close replay list");
    }

public:
    Engine(LUID luid,const char* path,int ordinal):manifest(fs::u8path(path)) {
        const auto image=manifest.parent_path()/"bmg.zebin";
        gpu.open(read_exact<uint8_t>(image,fs::file_size(image)),&luid,ordinal);
    }

    ~Engine() {
        if(frames[0].list||frames[1].list)gpu.zeCommandQueueSynchronize(gpu.queue,UINT64_MAX);
        for(auto& f:frames)if(f.list)gpu.zeCommandListDestroy(f.list);
    }

    void configure(unsigned width,unsigned height,unsigned padded_width,unsigned padded_height) {
        w=width;h=height;pw=padded_width;
        graph=make_graph(manifest,w,h);
        DeviceOrCpu dev{&gpu};
        runner=std::make_unique<Runner>(graph,dev,false);
        const auto& tail=graph.passes.back();
        const auto d=tail.desc.at(6);
        const auto& r=graph.resources.at(d.resource);
        const auto word=read_exact<Word>(r.file,r.bytes/2).at(d.offset/2+tail.pc[31]);
        half gain;
        std::memcpy(&gain,&word,2);
        history_gain=float(gain);
        for(auto& p:history)p=gpu.alloc<float>(size_t(pw)*padded_height*4);
        for(auto& f:frames)record(f);
        std::fprintf(stderr,"PACING_ZE_REPLAY lists=2 launches=%u pixel_io_bytes=%zu\n",expected_launches,sizeof(PixelIO));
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

    double execute(const EngineFrame& input) {
        auto& f=frames[history_index];
        PixelIO pixels{};
        pixels.color=input.color;pixels.motion=input.motion;pixels.depth=input.depth;
        pixels.rgba32=input.output;
        pixels.history=history[history_index];pixels.next=history[history_index^1];
        pixels.color_pitch=pixels.motion_pitch=pixels.depth_pitch=pixels.output_pitch=input.pitch;
        pixels.history_pitch=pw;pixels.w=pixels.hw=int(w);pixels.h=pixels.hh=int(h);
        pixels.seed=input.seed;pixels.keep_alpha=input.keep_alpha;
        std::copy_n(input.controls,20,pixels.ctl);
        pixels.history_gain=history_gain;
        *f.staging=pixels;
        gpu.check(gpu.zeCommandQueueExecuteCommandLists(gpu.queue,1,&f.list,nullptr),"Replay recorded graph");
        drain();
        history_index^=1;
        return gpu.microseconds(f.time[0],f.time[1])/1000.0;
    }

    void drain() {
        gpu.check(gpu.zeCommandQueueSynchronize(gpu.queue,10000000000ull),"Wait for recorded graph");
    }
};

Engine* engine_open(LUID luid,const char* manifest,int ordinal){return new Engine(luid,manifest,ordinal);}
void engine_close(Engine* engine){delete engine;}
void engine_configure(Engine& e,unsigned w,unsigned h,unsigned pw,unsigned ph){e.configure(w,h,pw,ph);}
void* engine_import(Engine& e,HANDLE h,std::size_t n){return e.import(h,n);}
double engine_execute(Engine& e,const EngineFrame& f){return e.execute(f);}
void engine_drain(Engine& e){e.drain();}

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

