#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <bcrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "bridge_abi.hpp"
#include "engine_api.hpp"
#include "nr_geometry.h"
#include "nr_resample.h"
#include "controls_status.inc"
#include "NativePrepare.h"
#include "PrepareY.h"
#include "PrepareX.h"
#include "NativeRecover.h"
#include "RecoverFused.h"

using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;
namespace {
void check(HRESULT hr,const char* stage) {
    if(FAILED(hr)){
        char text[256];
        sprintf_s(text,"%s failed HRESULT 0x%08x",stage,unsigned(hr));
        throw std::runtime_error(text);
    }
}

struct Handle {
    HANDLE value=nullptr;
    ~Handle(){if(value)CloseHandle(value);}
    Handle()=default;
    Handle(Handle&& other) noexcept : value(other.value){other.value=nullptr;}
    Handle& operator=(Handle&& other) noexcept {
        if(value)CloseHandle(value);
        value=other.value;other.value=nullptr;
        return *this;
    }
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};

enum Shader { PREPARE, PREPARE_Y, PREPARE_X, RECOVER, RECOVER_FUSED };
constexpr unsigned descriptors=10, bars_per_slot=4;

struct Shared {
    ComPtr<ID3D12Resource> resource;
    void* ze=nullptr;
    Handle nt;
};
struct FrameBuffers {
    Shared color,motion,depth,netout;
    ComPtr<ID3D12Resource> temp;
};
struct OutputSlot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> prepare,recover;
    ComPtr<ID3D12Resource> output;
    std::array<ComPtr<ID3D12Resource>,3> inputs,depth_alias;
    bool in_flight=false;
    uint64_t serial=0,frame_id=0;
    bool temporal=false;
    double network_ms=0;
    uint64_t network_qpc=0;
};
struct Push {
    unsigned sizes[4],bases[4],depth[4],colors[4],motions[4],cat[4],fovea[4];
};
static_assert(sizeof(Push)==112);

D3D12_RESOURCE_DESC buffer_desc(size_t bytes,D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;
    d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
    d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
    return d;
}
unsigned up(unsigned n,unsigned a){return (n+a-1)/a*a;}
D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE t){
    D3D12_HEAP_PROPERTIES h{};h.Type=t;h.CreationNodeMask=h.VisibleNodeMask=1;return h;
}
void transition(ID3D12GraphicsCommandList* c,ID3D12Resource* p,
                D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after){
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={p,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    c->ResourceBarrier(1,&b);
}
void uav(ID3D12GraphicsCommandList* c,ID3D12Resource* p){
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.UAV.pResource=p;c->ResourceBarrier(1,&b);
}
DXGI_FORMAT srv_format(DXGI_FORMAT f, unsigned port){
    switch(f){
    case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_D32_FLOAT:return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_D24_UNORM_S8_UINT:return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS:case DXGI_FORMAT_D16_UNORM:return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R32G32_TYPELESS:return DXGI_FORMAT_R32G32_FLOAT;
    case DXGI_FORMAT_R16G16_TYPELESS:return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_UNKNOWN: return port==2?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R32G32_FLOAT;
    default:return f;
    }
}

std::string manifest_sha256(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    if(!in)throw std::runtime_error("Cannot read model metadata");
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)),{});
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)
        throw std::runtime_error("Cannot initialize metadata SHA-256");
    unsigned char digest[32]{};
    const NTSTATUS status=BCryptHash(algorithm,nullptr,0,bytes.data(),ULONG(bytes.size()),digest,sizeof(digest));
    BCryptCloseAlgorithmProvider(algorithm,0);
    if(status<0)throw std::runtime_error("Cannot hash model metadata");
    std::string hex;
    for(auto b:digest){
        hex.push_back("0123456789abcdef"[b>>4]);
        hex.push_back("0123456789abcdef"[b&15]);
    }
    return hex;
}

enum class Pacing { EventShared, EventSlots, Late };
#ifndef NR_PACING_DEFAULT_MODE
#define NR_PACING_DEFAULT_MODE 1
#endif
#ifndef NR_PACING_DEFAULT_ORDINAL
#define NR_PACING_DEFAULT_ORDINAL -1
#endif
static_assert(NR_PACING_DEFAULT_MODE>=0&&NR_PACING_DEFAULT_MODE<=2);

Pacing select_pacing() {
    const auto* value=std::getenv("NR_V08_PACING");
    if(!value)return Pacing(NR_PACING_DEFAULT_MODE);
    if(std::strcmp(value,"late")==0)return Pacing::Late;
    if(std::strcmp(value,"event-shared")==0)return Pacing::EventShared;
    if(std::strcmp(value,"event-slots")==0)return Pacing::EventSlots;
    throw std::runtime_error("Unknown NR_V08_PACING value");
}

int select_ordinal() {
    const auto* value=std::getenv("NR_V08_ZE_ORDINAL");
    if(!value)return NR_PACING_DEFAULT_ORDINAL;
    char* end=nullptr;
    const auto ordinal=std::strtol(value,&end,10);
    if(end==value||*end||ordinal<0||ordinal>INT_MAX)
        throw std::runtime_error("Invalid NR_V08_ZE_ORDINAL");
    return int(ordinal);
}

int select_foveated(const std::string& manifest_dir) {
    const auto* value=std::getenv("NR_V08_FOVEATED");
    if(value&&*value){
        const int v=std::atoi(value);
        return (v==0||v==1||v==2)?v:0;
    }
    try{
        std::filesystem::path p=std::filesystem::u8path(manifest_dir);
        if(!p.has_filename()&&p.has_parent_path())p=p.parent_path();
        for(int i=0;i<3&&p.has_parent_path();++i)p=p.parent_path();
        std::ifstream in(p/"OptiScaler.ini");
        std::string line;
        while(in&&std::getline(in,line)){
            std::string low;low.reserve(line.size());
            for(char ch:line)if(ch!=' '&&ch!='\t'&&ch!='\r')low.push_back((char)std::tolower((unsigned char)ch));
            const std::string key="intelfoveated=";
            if(low.rfind(key,0)==0){
                const int v=std::atoi(low.c_str()+key.size());
                return (v==0||v==1||v==2)?v:0;
            }
        }
    }catch(...){}
    return 0;
}

int select_ini_or_env_flag(const std::string& manifest_dir,const char* env_name,const char* ini_key,int def_val=0) {
    const auto* value=std::getenv(env_name);
    if(value&&*value) return (std::atoi(value)!=0)?1:0;
    if(!ini_key || !*ini_key) return def_val;
    try{
        std::filesystem::path p=std::filesystem::u8path(manifest_dir);
        if(!p.has_filename()&&p.has_parent_path())p=p.parent_path();
        for(int i=0;i<3&&p.has_parent_path();++i)p=p.parent_path();
        std::ifstream in(p/"OptiScaler.ini");
        std::string line;
        const std::string key=ini_key;
        while(in&&std::getline(in,line)){
            std::string low;low.reserve(line.size());
            for(char ch:line)if(ch!=' '&&ch!='\t'&&ch!='\r')low.push_back((char)std::tolower((unsigned char)ch));
            if(low.rfind(key,0)==0) return (std::atoi(low.c_str()+key.size())!=0)?1:0;
        }
    }catch(...){}
    return def_val;
}

struct QueueClock {
    uint64_t gpu=0,cpu=0,freq=0;
    void read(ID3D12CommandQueue& queue){
        check(queue.GetTimestampFrequency(&freq),"Get D3D12 timestamp frequency");
        check(queue.GetClockCalibration(&gpu,&cpu),"Calibrate D3D12 queue clock");
    }
    double ms(uint64_t stamp,uint64_t cpu_hz) const {
        return 1000.0*(double(cpu)/cpu_hz+(double(stamp)-double(gpu))/freq);
    }
};

struct Ctx {
    ComPtr<ID3D12Device> d3d;
    ComPtr<ID3D12CommandQueue> queue,recover_queue;
    NRB_RegisterFn host=nullptr;
    std::string manifest,status,manifest_hash,runtime_hash;
    std::unique_ptr<AsyncStatusWriter> writer;
    std::unique_ptr<Engine,decltype(&engine_close)> engine{nullptr,engine_close};
    ComPtr<ID3D12RootSignature> root;
    std::array<ComPtr<ID3D12PipelineState>,5> psos;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Fence> prepared,network_done,output_ready;
    Handle prepared_event,prepared_nt,network_done_nt;
    bool gpu_sync=false;
    std::vector<FrameBuffers> data;
    ComPtr<ID3D12Resource> table,table_upload,ticks;
    size_t table_bytes=0;
    bool table_uploaded=false;
    ComPtr<ID3D12QueryHeap> queries;
    std::vector<OutputSlot> slots;
    struct Work {
        unsigned slot;
        uint64_t value;
        EngineFrame input;
    };
    std::array<Work,8> work{};
    unsigned work_read=0,work_write=0,work_count=0;
    std::mutex work_mutex;
    std::condition_variable work_cv;
    std::thread worker;
    std::atomic<bool> worker_failed=false;
    bool stopping=false;
    Pacing mode=Pacing::Late;
    int ordinal=-1;
    int foveated=1;
    int colour_limit=0;
    int hud_fix=0;
    int hdr_protect=0;
    int io16=1;
    bool use_fovea=false;
    QueueClock prepare_clock,recover_clock;
    uint64_t cpu_hz=0;
    NRGeometry geom{};
    DXGI_FORMAT output_format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    Push push{};
    UINT step=0,next_slot=0;
    uint64_t frame_serial=0,last_frame=0,epoch=0,processed=0,bypassed=0,ring_full=0,timeouts=0;
    uint32_t fps_status=NRB_OK;
    uint32_t input_formats[3]{},input_widths[3]{},input_heights[3]{};
    bool history=false,used_history=false,reset_requested=false,configured=false,faulted=false;
    bool log_gpu=GetEnvironmentVariableW(L"NR_V08_GPU_TIMES",nullptr,0)>0;
    double frame_ms=0,avg_ms=0,gpu_prepare=0,gpu_network=0,gpu_recover=0,gpu_chain=0;
    std::string failure;
    unsigned slot_count=3;

    ~Ctx(){ stop_worker();engine.reset(); }

    FrameBuffers& buffers(unsigned slot){return data[mode==Pacing::EventShared ? 0 : slot];}

    void stop_worker() {
        {
            std::lock_guard<std::mutex> lock(work_mutex);
            stopping=true;
        }
        work_cv.notify_one();
        if(worker.joinable())worker.join();
    }

    void run_worker() noexcept {
        if(!SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST))
            std::fprintf(stderr,"PACING_WORKER_PRIORITY win32_error=%lu\n",GetLastError());
        for(;;){
            Work job{};
            {
                std::unique_lock<std::mutex> lock(work_mutex);
                work_cv.wait(lock,[&]{return stopping||work_count;});
                if(!work_count)return;
                job=work[work_read];
                work_read=(work_read+1)%unsigned(work.size());
                --work_count;
            }
            try {
                auto completed=prepared->GetCompletedValue();
                if(completed==UINT64_MAX)throw std::runtime_error("Prepare device removed");
                if(completed<job.value){
                    check(prepared->SetEventOnCompletion(job.value,prepared_event.value),"Arm prepare event");
                    if(WaitForSingleObject(prepared_event.value,10000)!=WAIT_OBJECT_0)
                        throw std::runtime_error("Prepare fence timeout");
                    completed=prepared->GetCompletedValue();
                    if(completed==UINT64_MAX||completed<job.value)
                        throw std::runtime_error("Prepare fence did not complete");
                }
                const double network=engine_execute(*engine,job.input);
                LARGE_INTEGER begin{},end{};
                QueryPerformanceCounter(&begin);
                {
                    std::lock_guard<std::mutex> lock(work_mutex);
                    slots[job.slot].network_ms=network;
                    slots[job.slot].network_qpc=uint64_t(begin.QuadPart);
                }
                if(mode==Pacing::Late){
                    ID3D12CommandList* lists[]{slots[job.slot].recover.Get()};
                    recover_queue->ExecuteCommandLists(1,lists);
                    check(recover_queue->Signal(output_ready.Get(),job.value),"Signal late recover");
                }else{
                    QueryPerformanceCounter(&begin);
                    check(network_done->Signal(job.value),"CPU signal network completion");
                    QueryPerformanceCounter(&end);
                    if(log_gpu)std::fprintf(stderr,"PACING_CPU_SIGNAL value=%llu cpu_signal_us=%.3f\n",
                                             job.value,double(end.QuadPart-begin.QuadPart)*1000000.0/cpu_hz);
                }
            }catch(const std::exception& e){
                worker_failed.store(true,std::memory_order_release);
                std::fprintf(stderr,"PACING_WORKER_FAILURE value=%llu error=%s\n",job.value,e.what());
                return;
            }
        }
    }

    ComPtr<ID3D12Resource> buffer(size_t bytes,D3D12_HEAP_TYPE type,
                                  D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE,
                                  D3D12_HEAP_FLAGS share=D3D12_HEAP_FLAG_NONE,
                                  D3D12_RESOURCE_STATES custom_initial=D3D12_RESOURCE_STATE_COMMON) {
        const auto hp=heap(type);
        const auto desc=buffer_desc(bytes,flags);
        const auto initial=type==D3D12_HEAP_TYPE_UPLOAD?D3D12_RESOURCE_STATE_GENERIC_READ:
            type==D3D12_HEAP_TYPE_READBACK?D3D12_RESOURCE_STATE_COPY_DEST:custom_initial;
        ComPtr<ID3D12Resource> out;
        check(d3d->CreateCommittedResource(&hp,share,&desc,initial,nullptr,IID_PPV_ARGS(&out)),"D3D12 buffer");
        return out;
    }

    Shared shared(size_t bytes) {
        Shared s;
        s.resource=buffer(bytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_HEAP_FLAG_SHARED);
        check(d3d->CreateSharedHandle(s.resource.Get(),nullptr,GENERIC_ALL,nullptr,&s.nt.value),"Share D3D12 linear buffer");
        s.ze=engine_import(*engine,s.nt.value,bytes);
        return s;
    }

    void pipelines() {
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0]={D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,0,0,0};
        ranges[1]={D3D12_DESCRIPTOR_RANGE_TYPE_UAV,6,0,0,0};
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants={0,0,sizeof(Push)/4};
        for(unsigned i=0;i<2;++i){
            params[i+1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[i+1].DescriptorTable={1,&ranges[i]};
        }
        D3D12_ROOT_SIGNATURE_DESC r{3,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> serialized;
        check(D3D12SerializeRootSignature(&r,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,nullptr),"Serialize frame root signature");
        check(d3d->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)),"Create frame root signature");
        const D3D12_SHADER_BYTECODE values[]={{NativePrepare,sizeof(NativePrepare)},{PrepareY,sizeof(PrepareY)},
            {PrepareX,sizeof(PrepareX)},{NativeRecover,sizeof(NativeRecover)},{RecoverFused,sizeof(RecoverFused)}};
        for(unsigned i=0;i<psos.size();++i) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature=root.Get();d.CS=values[i];
            check(d3d->CreateComputePipelineState(&d,IID_PPV_ARGS(&psos[i])),"Create frame shader pipeline");
        }
    }

    void geometry(const NRGeometry& g,ID3D12CommandQueue* target,DXGI_FORMAT format,bool fovea_active) {
        if(configured){
            stop_worker();
            engine_drain(*engine);
            engine.reset();
            slots.clear();data.clear();
            engine.reset(engine_open(d3d->GetAdapterLuid(),manifest.c_str(),ordinal));
            attach_gpu_sync();
        }
        geom=g;queue=target;output_format=format;use_fovea=fovea_active;
        recover_queue=target;
        if(mode==Pacing::Late){
            D3D12_COMMAND_QUEUE_DESC desc{D3D12_COMMAND_LIST_TYPE_DIRECT,D3D12_COMMAND_QUEUE_PRIORITY_NORMAL};
            check(d3d->CreateCommandQueue(&desc,IID_PPV_ARGS(recover_queue.ReleaseAndGetAddressOf())),"Create late recover queue");
        }
        prepare_clock.read(*queue.Get());recover_clock.read(*recover_queue.Get());
        LARGE_INTEGER freq{};
        if(!QueryPerformanceFrequency(&freq))throw std::runtime_error("QueryPerformanceFrequency failed");
        cpu_hz=uint64_t(freq.QuadPart);
        history=false;configured=false;next_slot=0;
        // The shader descriptor heap, allocators and resources belong to this geometry.
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                      descriptors*slot_count,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
        check(d3d->CreateDescriptorHeap(&hd,IID_PPV_ARGS(views.ReleaseAndGetAddressOf())),"Create frame views");
        step=d3d->GetDescriptorHandleIncrementSize(hd.Type);
        D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,bars_per_slot*slot_count,0};
        check(d3d->CreateQueryHeap(&qd,IID_PPV_ARGS(queries.ReleaseAndGetAddressOf())),"Create frame timestamps");
        ticks=buffer(size_t(slot_count)*bars_per_slot*sizeof(uint64_t),D3D12_HEAP_TYPE_READBACK);
        engine_configure(*engine,g.network.w,g.network.h,g.padded.w,g.padded.h);
        const auto n=size_t(up(g.network.w,4))*up(g.network.h,4);
        data.resize(mode==Pacing::EventShared?1:slot_count);
        const size_t io_stride=io16 ? 8u : 16u;
        for(auto& b:data){
            b.color=shared(n*io_stride);b.motion=shared(n*8);b.depth=shared(n*4);b.netout=shared(n*io_stride);
            if(g.render!=g.network)b.temp=buffer(size_t(g.render.w)*g.network.h*24,D3D12_HEAP_TYPE_DEFAULT,
                                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        push={};
        push.sizes[0]=g.network.w;push.sizes[1]=g.network.h;push.sizes[2]=g.render.w;push.sizes[3]=g.render.h;
        push.depth[2]=up(g.network.w,4);
        std::vector<uint32_t> filter;
        if(use_fovea){
            const double centre_frac=(foveated==2)?0.45:0.56;
            const auto axes=[&](unsigned* dst,unsigned a,unsigned b,unsigned c,unsigned d,unsigned type){
                const auto x=nr_filter_axis_foveated(filter,a,b,centre_frac,type);
                const auto y=nr_filter_axis_foveated(filter,c,d,centre_frac,type);
                dst[0]=x.offset;dst[1]=x.taps;dst[2]=y.offset;dst[3]=y.taps;
            };
            axes(push.colors,g.render.h,g.network.h,g.render.w,g.network.w,0);
            axes(push.motions,g.render.h,g.network.h,g.render.w,g.network.w,1);
            axes(push.cat,g.network.w,g.render.w,g.network.h,g.render.h,2);
            push.fovea[0]=nr_fovea_meta_axis(filter,g.render.w,g.network.w,centre_frac);
            push.fovea[1]=nr_fovea_meta_axis(filter,g.render.h,g.network.h,centre_frac);
            const unsigned post_flags=(io16?1u:0u)|(hud_fix?2u:0u)|(hdr_protect?4u:0u);
            push.fovea[2]=unsigned(colour_limit?1:0);push.fovea[3]=post_flags;
            std::fprintf(stderr,"[nrvk-l0] foveated mode=%d render=%ux%u network=%ux%u centre=%.2f\n",
                         foveated,g.render.w,g.render.h,g.network.w,g.network.h,centre_frac);
        }else{
            const auto axes=[&](unsigned* dst,unsigned a,unsigned b,unsigned c,unsigned d,unsigned type){
                const auto x=nr_filter_axis(filter,a,b,type),y=nr_filter_axis(filter,c,d,type);
                dst[0]=x.offset;dst[1]=x.taps;dst[2]=y.offset;dst[3]=y.taps;
            };
            axes(push.colors,g.render.h,g.network.h,g.render.w,g.network.w,0);
            axes(push.motions,g.render.h,g.network.h,g.render.w,g.network.w,1);
            axes(push.cat,g.network.w,g.render.w,g.network.h,g.render.h,2);
            push.fovea[0]=push.fovea[1]=0;
            const unsigned post_flags=(io16?1u:0u)|(hud_fix?2u:0u)|(hdr_protect?4u:0u);
            push.fovea[2]=unsigned(colour_limit?1:0);push.fovea[3]=post_flags;
        }
        std::fprintf(stderr,"[nrvk-l0] io16=%d colour_limit=%d hud_fix=%d hdr_protect=%d\n",
                     io16,colour_limit,hud_fix,hdr_protect);
        table_bytes=filter.size()*4;
        table_upload=buffer(table_bytes,D3D12_HEAP_TYPE_UPLOAD);
        table=buffer(table_bytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_NONE,D3D12_HEAP_FLAG_NONE,
                     D3D12_RESOURCE_STATE_COPY_DEST);
        table_uploaded=false;
        void* map=nullptr;D3D12_RANGE none{0,0};
        check(table_upload->Map(0,&none,&map),"Map filter table");
        std::memcpy(map,filter.data(),table_bytes);table_upload->Unmap(0,nullptr);
        slots.resize(slot_count);
        for(unsigned i=0;i<slot_count;++i){
            auto& slot=slots[i];
            check(d3d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&slot.allocator)),"Create frame allocator");
            for(auto cmd:{std::addressof(slot.prepare),std::addressof(slot.recover)}){
                check(d3d->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,slot.allocator.Get(),nullptr,IID_PPV_ARGS(cmd->GetAddressOf())),"Create frame list");
                check((*cmd)->Close(),"Close initial list");
            }
            auto d=buffer_desc(1,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS);
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Format=output_format;
            d.Width=g.render.w;d.Height=g.render.h;d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
            const auto hp=heap(D3D12_HEAP_TYPE_DEFAULT);
            check(d3d->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&slot.output)),"Create output ring texture");
            write_views(i,filter.size());
        }
        stopping=false;work_read=work_write=work_count=0;
        worker_failed.store(false,std::memory_order_relaxed);
        worker=std::thread([this]{run_worker();});
        configured=true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE cpu(unsigned i,unsigned slot) const {
        auto h=views->GetCPUDescriptorHandleForHeapStart();h.ptr+=size_t(i*descriptors+slot)*step;return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(unsigned i,unsigned slot) const {
        auto h=views->GetGPUDescriptorHandleForHeapStart();h.ptr+=uint64_t(i*descriptors+slot)*step;return h;
    }

    void write_views(unsigned i,size_t words) {
        D3D12_SHADER_RESOURCE_VIEW_DESC s{};
        s.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;s.Format=DXGI_FORMAT_R32_UINT;
        s.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;s.Buffer.NumElements=UINT(words);
        d3d->CreateShaderResourceView(table.Get(),&s,cpu(i,3));
        auto& b=buffers(i);
        const std::array<ID3D12Resource*,5> resources{b.color.resource.Get(),b.motion.resource.Get(),b.depth.resource.Get(),b.temp.Get(),b.netout.resource.Get()};
        for(unsigned j=0;j<resources.size();++j) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;u.Format=DXGI_FORMAT_R32_TYPELESS;
            u.Buffer.NumElements=resources[j]?UINT(resources[j]->GetDesc().Width/4):1;u.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
            d3d->CreateUnorderedAccessView(resources[j],nullptr,&u,cpu(i,4+j));
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;u.Format=output_format;
        d3d->CreateUnorderedAccessView(slots[i].output.Get(),nullptr,&u,cpu(i,9));
    }

    void bind_inputs(const NRB_Frame& f,unsigned i) {
        auto& slot=slots[i];
        slot.inputs={f.color,f.motion,f.depth};
        const unsigned bases_xy[][2]={{f.color_base_x,f.color_base_y},{f.motion_base_x,f.motion_base_y},{f.depth_base_x,f.depth_base_y}};
        for(unsigned j=0;j<3;++j){
            auto* resource=slot.inputs[j].Get();
            D3D12_SHADER_RESOURCE_VIEW_DESC s{};
            s.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            s.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
            if(resource){
                const auto d=resource->GetDesc();
                if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.SampleDesc.Count!=1 || d.DepthOrArraySize!=1 ||
                   uint64_t(bases_xy[j][0])+f.render_width>d.Width || uint64_t(bases_xy[j][1])+f.render_height>d.Height)
                    throw std::runtime_error("Input format or subrect outside texture");
                input_formats[j]=d.Format;input_widths[j]=unsigned(d.Width);input_heights[j]=d.Height;
                s.Format=srv_format(d.Format,j);
                if(j==2 && (d.Format==DXGI_FORMAT_D32_FLOAT || d.Format==DXGI_FORMAT_D24_UNORM_S8_UINT ||
                            d.Format==DXGI_FORMAT_D16_UNORM || (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))){
                    auto td=d;td.Flags=D3D12_RESOURCE_FLAG_NONE;td.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
                    if(s.Format==DXGI_FORMAT_R32_FLOAT)td.Format=DXGI_FORMAT_R32_TYPELESS;
                    if(s.Format==DXGI_FORMAT_R16_UNORM)td.Format=DXGI_FORMAT_R16_TYPELESS;
                    if(s.Format==DXGI_FORMAT_R24_UNORM_X8_TYPELESS)td.Format=DXGI_FORMAT_R24G8_TYPELESS;
                    const auto hp=heap(D3D12_HEAP_TYPE_DEFAULT);
                    check(d3d->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&td,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,
                                                        IID_PPV_ARGS(slot.depth_alias[j].ReleaseAndGetAddressOf())),"Shader-readable depth copy");
                    auto* c=slot.prepare.Get();
                    transition(c,resource,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
                    c->CopyResource(slot.depth_alias[j].Get(),resource);
                    transition(c,resource,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    transition(c,slot.depth_alias[j].Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    resource=slot.depth_alias[j].Get();
                }
            } else{
                input_formats[j]=input_widths[j]=input_heights[j]=0;
                s.Format=srv_format(DXGI_FORMAT_UNKNOWN,j);
            }
            d3d->CreateShaderResourceView(resource,&s,cpu(i,j));
        }
    }


    void dispatch(ID3D12GraphicsCommandList* c,unsigned i,Shader shader,unsigned w,unsigned h) {
        ID3D12DescriptorHeap* heaps[]{views.Get()};
        c->SetDescriptorHeaps(1,heaps);
        c->SetComputeRootSignature(root.Get());
        c->SetPipelineState(psos[shader].Get());
        c->SetComputeRoot32BitConstants(0,sizeof(Push)/4,&push,0);
        c->SetComputeRootDescriptorTable(1,gpu(i,0));
        c->SetComputeRootDescriptorTable(2,gpu(i,4));
        const unsigned gx=shader==PREPARE_Y?32u:16u;
        const unsigned gy=shader==RECOVER_FUSED?16u:(shader==PREPARE_Y||shader==PREPARE_X?4u:8u);
        c->Dispatch((w+gx-1)/gx,(h+gy-1)/gy,1);
    }

    void record(const NRB_Frame& f,unsigned i) {
        auto& s=slots[i];
        auto& data=buffers(i);
        const bool resize=geom.network!=geom.render;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto unordered=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        push.bases[0]=f.color_base_x;push.bases[1]=f.color_base_y;
        push.bases[2]=f.motion_base_x;push.bases[3]=f.motion_base_y;
        push.depth[0]=f.depth_base_x;push.depth[1]=f.depth_base_y;push.depth[3]=f.depth!=nullptr;
        check(s.allocator->Reset(),"Reset retired frame allocator");
        check(s.prepare->Reset(s.allocator.Get(),nullptr),"Reset prepare list");
        bind_inputs(f,i);
        auto* a=s.prepare.Get();
        if(!table_uploaded) {
            a->CopyBufferRegion(table.Get(),0,table_upload.Get(),0,table_bytes);
            transition(a,table.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            table_uploaded=true;
        }
        a->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*bars_per_slot);
        for(auto* r:{data.color.resource.Get(),data.motion.resource.Get(),data.depth.resource.Get()})transition(a,r,common,unordered);
        if(resize){
            transition(a,data.temp.Get(),common,unordered);
            dispatch(a,i,PREPARE_Y,geom.render.w,geom.network.h);
            uav(a,data.temp.Get());
            dispatch(a,i,PREPARE_X,push.depth[2],up(geom.network.h,4));
            transition(a,data.temp.Get(),unordered,common);
        }else dispatch(a,i,PREPARE,push.depth[2],up(geom.network.h,4));
        for(auto* r:{data.color.resource.Get(),data.motion.resource.Get(),data.depth.resource.Get()})transition(a,r,unordered,common);
        a->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*bars_per_slot+1);
        if(mode==Pacing::Late)
            a->ResolveQueryData(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*bars_per_slot,2,ticks.Get(),
                                size_t(i)*bars_per_slot*sizeof(uint64_t));
        check(a->Close(),"Close prepare list");
        check(s.recover->Reset(s.allocator.Get(),nullptr),"Reset recover list");
        auto* b=s.recover.Get();
        b->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*bars_per_slot+2);
        transition(b,data.netout.resource.Get(),common,unordered);
        transition(b,s.output.Get(),common,unordered);
        if(resize){
            transition(b,data.color.resource.Get(),common,unordered);
            dispatch(b,i,RECOVER_FUSED,geom.render.w,geom.render.h);
            transition(b,data.color.resource.Get(),unordered,common);
        }else dispatch(b,i,RECOVER,geom.render.w,geom.render.h);
        transition(b,s.output.Get(),unordered,common);
        transition(b,data.netout.resource.Get(),unordered,common);
        b->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*bars_per_slot+3);
        const auto begin=i*bars_per_slot+(mode==Pacing::Late?2:0);
        b->ResolveQueryData(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,begin,mode==Pacing::Late?2:bars_per_slot,
                            ticks.Get(),size_t(begin)*sizeof(uint64_t));
        check(b->Close(),"Close recover list");
    }

    void attach_gpu_sync() {
        gpu_sync=(mode!=Pacing::Late && prepared_nt.value && network_done_nt.value)
            ? engine_attach_fences(*engine,prepared_nt.value,network_done_nt.value) : false;
    }

    void init_fences() {
        const char* gs_env=std::getenv("NR_V08_GPU_SYNC");
        const bool want_gpu_sync=(mode!=Pacing::Late) && !(gs_env && std::strcmp(gs_env,"0")==0);
        check(d3d->CreateFence(0,want_gpu_sync?D3D12_FENCE_FLAG_SHARED:D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&prepared)),"Create prepared fence");
        if(mode!=Pacing::Late)
            check(d3d->CreateFence(0,want_gpu_sync?D3D12_FENCE_FLAG_SHARED:D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&network_done)),"Create network fence");
        check(d3d->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&output_ready)),"Create output fence");
        prepared_event.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!prepared_event.value)throw std::runtime_error("Create prepare event");
        if(want_gpu_sync){
            check(d3d->CreateSharedHandle(prepared.Get(),nullptr,GENERIC_ALL,nullptr,&prepared_nt.value),"Share prepared fence");
            check(d3d->CreateSharedHandle(network_done.Get(),nullptr,GENERIC_ALL,nullptr,&network_done_nt.value),"Share network fence");
            attach_gpu_sync();
        }
    }

    void submit(const NRB_Frame& f,unsigned i) {
        record(f,i);
        auto& s=slots[i];
        auto& b=buffers(i);
        const auto value=++frame_serial;
        EngineFrame io{};
        io.color=static_cast<const float*>(b.color.ze);io.motion=static_cast<const float*>(b.motion.ze);
        io.depth=static_cast<const float*>(b.depth.ze);io.output=static_cast<float*>(b.netout.ze);
        io.pitch=push.depth[2];
        io.io16=(io16!=0);
        io.seed=unsigned((f.frame_id*6364136223846793005ull+1442695040888963407ull)>>33);
        resolve_model_controls(io.controls,&f,geom.network);
        io.controls[8]=used_history?1.f:0.f;
        if(f.controls.history==NRB_HISTORY_ZERO_MOTION)io.controls[13]=io.controls[14]=0.f;

        ID3D12CommandList* prepare[]{s.prepare.Get()};
        queue->ExecuteCommandLists(1,prepare);
        check(queue->Signal(prepared.Get(),value),"Signal prepared fence");
        if(gpu_sync)engine_submit_gpu_sync(*engine,io,value,i);
        if(mode!=Pacing::Late){
            check(queue->Wait(network_done.Get(),value),"Queue wait on network signal");
            ID3D12CommandList* recover[]{s.recover.Get()};
            queue->ExecuteCommandLists(1,recover);
            check(queue->Signal(output_ready.Get(),value),"Signal output slot");
        }
        s.serial=value;s.frame_id=f.frame_id;s.temporal=used_history;s.in_flight=true;history=true;
        last_frame=f.frame_id;epoch=f.control_epoch;
        next_slot=(i+1)%slot_count;
        if(!gpu_sync){
            {
                std::lock_guard<std::mutex> lock(work_mutex);
                work[work_write]={i,value,io};
                work_write=(work_write+1)%unsigned(work.size());
                ++work_count;
            }
            work_cv.notify_one();
        }
    }

    unsigned live() const {
        return unsigned(std::count_if(slots.begin(),slots.end(),[](const auto& s){return s.in_flight;}));
    }

    void harvest(unsigned slot) {
        uint64_t network_qpc=0;
        if(gpu_sync){
            gpu_network=engine_read_slot_ms(*engine,slot);
        }else{
            std::lock_guard<std::mutex> lock(work_mutex);
            gpu_network=slots[slot].network_ms;
            network_qpc=slots[slot].network_qpc;
        }
        uint64_t q[4]{};
        void* map=nullptr;
        const size_t pos=size_t(slot)*sizeof(q);
        D3D12_RANGE range{pos,pos+sizeof(q)};
        check(ticks->Map(0,&range,&map),"Map D3D12 timestamps");
        std::memcpy(q,static_cast<const char*>(map)+pos,sizeof(q));
        D3D12_RANGE none{0,0};ticks->Unmap(0,&none);
        if(q[0]<=q[1]&&q[2]<=q[3]){
            gpu_prepare=(q[1]-q[0])*1000.0/prepare_clock.freq;
            gpu_recover=(q[3]-q[2])*1000.0/recover_clock.freq;
            if(log_gpu&&network_qpc)
                std::fprintf(stderr,"PACING_RECOVER_WAKE value=%llu post_network_ms=%.6f\n",
                             slots[slot].serial,recover_clock.ms(q[2],cpu_hz)-double(network_qpc)*1000.0/cpu_hz);
            gpu_chain=mode==Pacing::Late ?
                recover_clock.ms(q[3],cpu_hz)-prepare_clock.ms(q[0],cpu_hz) :
                (double(q[3])-double(q[0]))*1000.0/prepare_clock.freq;
        }
    }

    void report() {
        if(!writer)return;
        const auto& g=geom;
        char s[3072];
        const char* prof=engine ? engine_profile(*engine) : "level-zero-xe";
        const char* bid=engine ? engine_build_id(*engine) : "intel-nr-dx12-v0.8.1-xe";
        sprintf_s(s,
            "{\"init_state\":%d,\"processed_count\":%llu,\"last_process_ms\":%.3f,"
            "\"avg_process_ms\":%.3f,\"last_status\":%u,\"bypass\":%llu,\"ring_full\":%llu,"
            "\"converted_frames\":0,\"gpu_timeout\":%llu,\"slots_in_flight\":%u,\"slots_total\":%u,"
            "\"staging_groups\":0,\"staging_bytes\":0,\"profile\":\"%s\","
            "\"required_nrvk\":1,\"fallback\":0,\"build_id\":\"%s\",\"manifest_sha256\":\"%s\",\"runtime_sha256\":\"%s\","
            "\"input_contract\":{\"color_dxgi\":%u,\"color_extent\":[%u,%u],\"motion_dxgi\":%u,"
            "\"motion_extent\":[%u,%u],\"depth_dxgi\":%u,\"depth_extent\":[%u,%u]},"
            "\"output_contract\":{\"dxgi\":%u,\"extent\":[%u,%u]},"
            "\"dispatch_contract\":{\"gather\":[0,0,0],\"scatter\":[0,0,0]},"
            "\"history\":{\"committed_before\":%u,\"used\":%u,\"reset_requested\":%u,\"frame_id\":%llu,\"control_epoch\":%llu},"
            "\"first_wait_failure\":{\"present\":%s},\"first_wait_payloads\":null,"
            "\"geometry\":{\"render\":[%u,%u],\"network\":[%u,%u],\"padded\":[%u,%u],\"output\":[%u,%u]},"
            "\"gpu_ms\":{\"prepare\":%.4f,\"network\":%.4f,\"recover\":%.4f,\"chain\":%.4f}}\n",
            faulted?3:configured?2:1,processed,frame_ms,avg_ms,fps_status,bypassed,ring_full,timeouts,live(),slot_count,
            prof,bid,
            manifest_hash.c_str(),runtime_hash.c_str(),input_formats[0],input_widths[0],input_heights[0],input_formats[1],input_widths[1],input_heights[1],
            input_formats[2],input_widths[2],input_heights[2],unsigned(output_format),g.render.w,g.render.h,
            unsigned(history),unsigned(used_history),unsigned(reset_requested),last_frame,epoch,faulted?"true":"false",
            g.render.w,g.render.h,g.network.w,g.network.h,g.padded.w,g.padded.h,g.output.w,g.output.h,
            gpu_prepare,gpu_network,gpu_recover,gpu_chain);
        writer->publish(s);
    }
};

std::mutex mutex;
std::unique_ptr<Ctx> context;

void record_error(Ctx* c,const char* message){
    std::fprintf(stderr,"[nrvk-l0] %s\n",message);
    if(c){c->failure=message;c->fps_status=NRB_PROCESS_ERROR;c->report();}
}

int process(void* cookie,const NRB_Frame* f,NRB_Result* out){
    std::lock_guard<std::mutex> lock(mutex);
    if(!context||cookie!=context.get()||!f||!out||f->abi_size!=sizeof(NRB_Frame)||out->abi_size!=sizeof(NRB_Result))return -1;
    auto& c=*context;
    out->color=nullptr;out->ready_fence=nullptr;out->ready_value=0;
    const auto bypass=[&](NRB_Status status) {
        c.fps_status=status;++c.bypassed;c.report();return int(status);
    };
    if(c.faulted||c.worker_failed.load(std::memory_order_acquire))return bypass(NRB_PROCESS_ERROR);
    if(!f->controls.enabled)return bypass(NRB_BYPASS_DISABLED);
    if(f->controls.abi_size!=sizeof(NRB_Controls)||f->device!=c.d3d.Get()||!f->queue||!f->color||!f->motion||
       !f->render_width||!f->render_height||f->render_width>16384||f->render_height>16384)
        return bypass(NRB_BYPASS_UNSUPPORTED);
    const NRSize render{f->render_width,f->render_height},output{f->output_width,f->output_height};
    if(output.w<render.w||output.h<render.h)return bypass(NRB_BYPASS_UNSUPPORTED);
    NRSize net=nr_network_size(render,f->controls.input_height);
    bool fovea_active=false;
    if(c.foveated>0 && net==render && render.w>=640 && render.h>=480){
        const double wf=(c.foveated==2)?0.75:0.82;
        const uint32_t mw=(std::max)(320u,(uint32_t(std::lround(double(render.w)*wf))+1u)&~1u);
        const uint32_t mh=(std::max)(320u,(uint32_t(std::lround(double(render.h)*wf))+1u)&~1u);
        if(mw<render.w && mh<render.h){
            net={mw,mh};
            fovea_active=true;
        }
    }
    auto g=nr_geometry(render,net,output);
    // The shipped host leaves output null and expects an RGBA32F composite source.
    const auto format=f->output&&f->output->GetDesc().Format==DXGI_FORMAT_R16G16B16A16_FLOAT
        ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
    const auto time=std::chrono::steady_clock::now();
    bool submitted=false;
    try {
        if(!c.configured||c.geom.render!=g.render||c.geom.network!=g.network||c.use_fovea!=fovea_active||c.queue.Get()!=f->queue||c.output_format!=format){
            if(c.live())return bypass(NRB_BYPASS_UNSYNCED);
            c.geometry(g,f->queue,format,fovea_active);
        }
        c.geom.output=output;
        const auto index=c.next_slot;
        if(c.slots[index].in_flight){++c.ring_full;return bypass(NRB_BYPASS_UNSYNCED);}
        c.reset_requested=f->reset_history!=0;
        c.used_history=c.history&&!c.reset_requested&&f->controls.history!=NRB_HISTORY_RESET&&
            f->control_epoch==c.epoch&&f->frame_id==c.last_frame+1;
        submitted=true;
        c.submit(*f,index);
        const auto& slot=c.slots[index];
        out->color=slot.output.Get();out->color->AddRef();
        out->ready_fence=c.output_ready.Get();out->ready_fence->AddRef();out->ready_value=slot.serial;
        ++c.processed;
        c.frame_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-time).count();
        c.avg_ms+=(c.frame_ms-c.avg_ms)/c.processed;
        c.fps_status=NRB_OK;c.report();
        return NRB_OK;
    }catch(const std::exception& e){
        c.faulted=submitted||!c.configured;
        record_error(&c,e.what());
        return NRB_PROCESS_ERROR;
    }
}

int retire(void* cookie,ID3D12Fence* fence,uint64_t value){
    std::lock_guard<std::mutex> lock(mutex);
    if(!context||cookie!=context.get()||!fence)return -1;
    auto& c=*context;
    const auto completed=fence->GetCompletedValue();
    if(completed==UINT64_MAX)return NRB_PROCESS_ERROR;
    if(completed<value)return NRB_BYPASS_UNSYNCED;
    unsigned oldest=UINT_MAX;
    for(unsigned i=0;i<c.slots.size();++i)if(c.slots[i].in_flight&&
        (oldest==UINT_MAX||c.slots[i].serial<c.slots[oldest].serial))oldest=i;
    if(oldest==UINT_MAX)return -1;
    auto& slot=c.slots[oldest];
    const auto ready=c.output_ready->GetCompletedValue();
    if(ready==UINT64_MAX)return NRB_PROCESS_ERROR;
    if(ready<slot.serial)return NRB_BYPASS_UNSYNCED;
    try {
        c.harvest(oldest);
        if(c.log_gpu)
            std::fprintf(stderr,"[nrvk-l0] frame=%llu history=%u prepare_ms=%.6f network_ms=%.6f recover_ms=%.6f chain_ms=%.6f\n",
                         slot.frame_id,unsigned(slot.temporal),c.gpu_prepare,c.gpu_network,c.gpu_recover,c.gpu_chain);
        slot.in_flight=false;
        slot.inputs={};slot.depth_alias={};
        c.report();
        return NRB_OK;
    }catch(const std::exception& e){record_error(&c,e.what());return NRB_PROCESS_ERROR;}
}

int verify_model(const NRVK_Config* cfg, Ctx* c=nullptr) {
    if(!cfg||cfg->abi_size!=sizeof(NRVK_Config)||!cfg->manifest_dir)return -1;
    if(cfg->output_ring_slots>8)return -1;
    const fs::path m=fs::u8path(cfg->manifest_dir);
    for(const auto& p:{m/"port_network_manifest.json",m/"port_network_runtime.txt",m/"engine_matrices.tsv",
                       m/"engine_pools.tsv"})
        if(!fs::is_regular_file(p)||!fs::file_size(p))return -2;
    const auto parent=m.parent_path();
    bool has_kernel=false;
    if(const auto* ov=std::getenv("NR_V08_KERNEL_IMAGE"); ov && *ov){
        const fs::path p=fs::u8path(ov);
        has_kernel=fs::is_regular_file(p)&&fs::file_size(p)>0;
    } else {
        for(const auto& k:{parent/"ptl.zebin",parent/"kernels.spv",parent/".spv",parent/"bmg.zebin"})
            if(fs::is_regular_file(k)&&fs::file_size(k)>0){has_kernel=true;break;}
    }
    if(!has_kernel)return -2;
    const auto manifest=manifest_sha256(m/"port_network_manifest.json");
    const auto runtime=manifest_sha256(m/"port_network_runtime.txt");
#if defined(NR_SMALL)
    if(manifest!="a1f15043eae3179ee0d7cea1bfae56fc3361d7ae256ed394654c0a5a6570b9ac"||
       runtime!="f3d91ef3a1e90714e335df70c886fb22d9945785663b9894e35354be7fcec2c8")return -2;
#else
    if(manifest!="8f7443a3ebc4a978fc4311bcafefa7fa40a27c3f0cfc021c43f4b6a44f7d7888"||
       runtime!="ad0163fcf2b5cfacccf26e62f2479be833a411398547a9d3069d8086567fbea1")return -2;
#endif
    if(c){c->manifest_hash=manifest;c->runtime_hash=runtime;}
    return 0;
}
}

extern "C" __declspec(dllexport) int NRVK_ComponentSelfTest(const NRVK_Config* cfg,ID3D12Device*){
    try{return verify_model(cfg);}catch(...){return -2;}
}

extern "C" __declspec(dllexport)
int NRVK_AttachToBridge(ID3D12Device* dev,const NRVK_Config* cfg,NRB_RegisterFn host){
    std::lock_guard<std::mutex> lock(mutex);
    if(!dev||!host)return -1;
    auto c=std::make_unique<Ctx>();
    try{
        if(context)return context->d3d.Get()==dev?0:-1;
        if(const int rc=verify_model(cfg,c.get()))return rc;
        c->d3d=dev;c->host=host;c->manifest=cfg->manifest_dir;
        c->mode=select_pacing();c->ordinal=select_ordinal();c->foveated=select_foveated(c->manifest);
        c->colour_limit=select_ini_or_env_flag(c->manifest,"NR_V08_COLOUR_LIMIT","intelcolourlimit=",0);
        c->hud_fix=select_ini_or_env_flag(c->manifest,"NR_V08_HUD_FIX","intelhudfix=",0);
        c->hdr_protect=select_ini_or_env_flag(c->manifest,"NR_V08_HDR_PROTECT","intelhdrprotect=",0);
        c->io16=select_ini_or_env_flag(c->manifest,"NR_V08_IO16","",1);
        c->slot_count=cfg->output_ring_slots?cfg->output_ring_slots:3;
        if(cfg->status_json_path&&*cfg->status_json_path){
            c->status=cfg->status_json_path;c->writer=std::make_unique<AsyncStatusWriter>(c->status.c_str());
        }
        c->engine.reset(engine_open(dev->GetAdapterLuid(),c->manifest.c_str(),c->ordinal));
        c->pipelines();c->init_fences();
        NRB_Processor p{sizeof(NRB_Processor),c.get(),process,retire};
        const int registration=host(&p);
        if(registration!=1)return registration?registration:-3;
        c->report();context=std::move(c);
        return 0;
    }catch(const std::exception& e){c->faulted=true;record_error(c.get(),e.what());return -2;}
}

extern "C" __declspec(dllexport) int NRVK_Shutdown(){
    std::lock_guard<std::mutex> lock(mutex);
    if(!context)return 0;
    auto& c=*context;
    if(c.live())return 2;
    try {
        engine_drain(*c.engine);
        if(c.host(nullptr)!=1)return -2;
        c.configured=false;c.report();context.reset();
        return 0;
    }catch(const std::exception& e){record_error(&c,e.what());return -2;}
}

extern "C" __declspec(dllexport)
int NRVK_PreparedGpuOrderedV1(void* cookie,ID3D12Device* dev,ID3D12CommandQueue* q){
    std::lock_guard<std::mutex> lock(mutex);
    return context&&context.get()==cookie&&dev&&q&&context->d3d.Get()==dev&&context->prepared&&!context->faulted;
}
extern "C" __declspec(dllexport) void NRVK_DiagSetState(uint32_t,uint32_t,uint32_t){}

