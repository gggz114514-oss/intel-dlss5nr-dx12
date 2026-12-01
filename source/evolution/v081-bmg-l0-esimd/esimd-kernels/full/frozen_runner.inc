#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ze_api.h>
#include <sycl/sycl.hpp>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <iostream>
#include "materials.hpp"
#include "graph.hpp"
#include "c32_stripes.hpp"
#include "recorded_stage2.hpp"
#include "native.hpp"
#include "window_attention.hpp"
#include "split_round1.hpp"
#include "vit.hpp"
#include "bindings.hpp"
#include "image_boundary.hpp"
#include "deep.hpp"
#include "small.hpp"
#include "spatial.hpp"
#include "endpoint_tensor.hpp"
#include "image_test.hpp"
#include "endpoint_gold.hpp"

namespace {
thread_local NativeList* current_list=nullptr;
void barrier(){if(current_list)current_list->barrier();}
struct DeviceOrCpu {
    NativeList* gpu;
    std::vector<std::unique_ptr<unsigned char[]>> host;
    half* reserve(size_t bytes){
        if(gpu)return reinterpret_cast<half*>(gpu->alloc<unsigned char>(bytes));
        // Reserve addressable objects for the real recording closures; offline
        // only forms pointers and never executes a walker.
        auto& buf=host.emplace_back(new unsigned char[bytes]);return reinterpret_cast<half*>(buf.get());
    }
    template<class T> half* upload(const std::vector<T>& w){
        auto* dst=reserve(w.size()*sizeof(T));
        if(gpu)gpu->copy(dst,w.data(),w.size()*sizeof(T));
        return dst;
    }
};
#include "endpoint_memory.hpp"
// The two Split intervals restart phase numbering at ordinals 41 and 115.
bool matrix_packed_u8(unsigned ordinal) {
    if (ordinal>=72 && ordinal<=114) return true;
    return deep_ordinal(ordinal) && (deep_split_phase(ordinal)%2==1);
}
struct C32StripePorts {
    std::vector<unsigned> live_ins;
    std::vector<unsigned> exits;
};

C32StripePorts c32_stripe_ports(const Graph& g,unsigned entry) {
    const auto& input=g.passes.at(entry).desc;
    const auto& output=g.passes.at(entry+3).desc;
    if(entry==1)
        return {{input.at(2).resource},{output.at(3).resource,output.at(6).resource}};
    return {{input.at(5).resource,input.at(6).resource},{output.at(3).resource}};
}
struct Runner{
    EndpointMemory endpoints;
    const Graph& g;
    std::vector<half*> mem;
    std::vector<Bindings> frames;
    std::map<unsigned,C32Stripes> stripes;
    half *stripe_a{},*stripe_b{};
    size_t l3_bytes=0;
    Runner(const Graph& graph,DeviceOrCpu& dev,bool need_images,unsigned first=0,unsigned last=192,
           const std::string& stripe_option="0"):g(graph),mem(g.resources.size()),frames(g.passes.size()){
        if(need_images)endpoints.reserve(dev);
        std::map<int,half*> pools;
        for(auto [pool,bytes]:g.pools)pools[pool]=dev.reserve(bytes);
        // Across ordinals the two C128 window planes and the pool means
        // have disjoint lifetimes. Within an ordinal Y and T cannot alias.
        const auto pool_bytes=[&](unsigned ordinal, unsigned channels) {
            const auto& pc=g.passes.at(ordinal).pc;
            return size_t(pc[21])*pc[22]*channels*sizeof(half);
        };
        size_t scratch_bytes=std::max(pool_bytes(16,128),pool_bytes(40,256));
        for(unsigned i=0;i<g.passes.size();++i){
            if((i>=9 && i<=13) || (i>=178 && i<=182)){
                const auto& grid=g.passes[i].grid;
                scratch_bytes=std::max(scratch_bytes,size_t(grid[0])*grid[1]*64*128*2*sizeof(half));
            }
        }
        const size_t queried_l3=dev.gpu && stripe_option=="auto" ? dev.gpu->l3_cache_bytes() : 0;
        l3_bytes=queried_l3 ? queried_l3 : fallback_l3;
        size_t words_a=0,words_b=0;
        for(unsigned entry:{1u,188u}) {
            if(first>entry || last<entry+3) continue;
            auto plan=plan_c32_stripes(g.passes,entry,l3_bytes,stripe_option);
            if(plan.stripes.empty()) continue;
            words_a=std::max(words_a,plan.words_a);
            words_b=std::max(words_b,plan.words_b);
            stripes.emplace(entry,std::move(plan));
        }
        scratch_bytes=std::max(scratch_bytes,(words_a+words_b)*sizeof(half));
        half* scratch=dev.reserve(scratch_bytes);
        stripe_a=scratch;
        stripe_b=scratch+words_a;
        using Key=std::tuple<std::string,size_t,int,int,std::string,bool>;
        std::map<Key,const half*> packed;
        std::map<std::string,half*> cold;
        // Keep descriptor offsets for auxiliary data. Only upload material spans outside
        // the matrices: the walkers access every matrix through its packed binding.
        std::map<std::string,std::set<std::pair<size_t,size_t>>> matrix_spans;
        for(const auto& pass:g.passes) for(const auto& v:pass.matrices){
            const auto& bind=pass.desc.at(v.slot);
            const size_t begin=bind.offset/2+v.offset;
            matrix_spans[g.resources.at(bind.resource).file].emplace(begin,begin+size_t(v.k)*v.n);
        }
        size_t unique=0,words=0,u8_bytes=0,u8_views=0,fp16_views=0;std::set<std::string> verified_files;
        for(size_t id=0;id<g.resources.size();++id){
            const auto& res=g.resources[id];
            if(res.pool>=0){mem[id]=pools.at(res.pool);continue;}
            std::vector<std::pair<int,MatrixView>> views;
            bool bound=false;
            for(unsigned i=0;i<frames.size();++i){
                const auto& p=g.passes[i];
                for(const auto& [s,b]:p.desc) bound|=b.resource==id;
                for(const auto& v:p.matrices) if(p.desc.at(v.slot).resource==id)views.emplace_back(i,v);
            }
            if(!bound) continue;
            if(res.file=="-"||res.bytes%2)throw std::runtime_error("Missing mutable pool or halfword alignment: "+res.name);
            auto raw=read_exact<Word>(res.file,res.bytes/2);
            Words recovered=raw;
            auto found=cold.find(res.file);
            if(found==cold.end()){
                auto* dst=dev.reserve(res.bytes);
                size_t pos=0;
                for(auto [begin,end]:matrix_spans[res.file]){
                    if(end>raw.size())throw std::runtime_error("Matrix outside frozen material");
                    if(dev.gpu && pos<begin)dev.gpu->copy(dst+pos,raw.data()+pos,2*(begin-pos));
                    pos=std::max(pos,end);
                }
                if(dev.gpu && pos<raw.size())dev.gpu->copy(dst+pos,raw.data()+pos,2*(raw.size()-pos));
                found=cold.emplace(res.file,dst).first;
            }
            mem[id]=found->second;
            for(auto [ord,v]:views){
                const auto byte_offset=g.passes[ord].desc.at(v.slot).offset;
                const bool compressed=matrix_packed_u8(ord);
                const Key key={res.file,byte_offset/2+v.offset,v.k,v.n,v.layout,compressed};
                auto it=packed.find(key);
                if(it==packed.end() || (v.dest>=0 && !it->second)){
                    const half* ptr=nullptr;
                    if(!compressed){
                        auto data=pack_view(raw,v,byte_offset/2,&recovered);
                        if(v.dest>=0)ptr=dev.upload(data);
                    }else{
                        auto data=pack_view<uint8_t>(raw,v,byte_offset/2,&recovered);
                        if(v.dest>=0)ptr=dev.upload(data);
                    }
                    if(it==packed.end()){
                        it=packed.emplace(key,ptr).first;
                        ++unique;words+=size_t(v.k)*v.n;
                        if(!compressed)++fp16_views;else{++u8_views;u8_bytes+=size_t(v.k)*v.n;}
                    }else it->second=ptr;
                }
                if(v.dest>=0)frames[ord].w.at(v.dest)=it->second;
            }
            if(recovered!=raw)throw std::runtime_error("Entire material roundtrip failed: "+res.name);verified_files.insert(res.file);
        }
        // Pool lifetimes were colored per ordinal. With stripes, every exit
        // write happens while the entry's full-frame inputs still have readers.
        for(const auto& [entry,plan]:stripes) {
            const auto ports=c32_stripe_ports(g,entry);
            for(unsigned rid:ports.exits) {
                if(std::any_of(ports.live_ins.begin(),ports.live_ins.end(),
                               [&](unsigned input){return mem.at(input)==mem.at(rid);})) {
                    mem.at(rid)=dev.reserve(g.resources.at(rid).bytes);
                    std::cout<<"STRIPE_LIVE_IN_PROTECTION entry="<<entry
                             <<" exit="<<g.resources.at(rid).name
                             <<" bytes="<<g.resources.at(rid).bytes<<"\n";
                }
            }
        }
        for(unsigned i=0;i<frames.size();++i){
            auto& b=frames[i];const auto& p=g.passes[i];
            b.grid=p.grid;b.pc=p.pc;b.scratch=scratch;b.barrier=barrier;
            for(auto [slot,desc]:p.desc)b.slot.at(slot)=mem.at(desc.resource)+desc.offset/2;
            if(deep_ordinal(i))deep_bind(b,i);
        }
        if(unique!=360 || u8_views!=66 || fp16_views!=294 || u8_bytes!=110100480 || words!=143832064)
            throw std::runtime_error("Unexpected encoded matrix inventory");
        std::cout<<"WEIGHT_STORAGE u8_views="<<u8_views<<" u8_bytes="<<u8_bytes<<" fp16_views="<<fp16_views
                 <<" fp16_bytes="<<2*(words-u8_bytes)<<" total_bytes="<<u8_bytes+2*(words-u8_bytes)<<"\n";
        std::cout<<"MATERIALS files="<<cold.size()<<" verified_file_roundtrips="<<verified_files.size()<<" unique_matrix_views="<<unique<<" fp16_words_roundtrip="<<words<<" scratch_bytes="<<scratch_bytes<<"\n";
    }
    void record(StageQueue& q,unsigned i,bool fuse) {
        auto& b=frames.at(i); b.fused=fuse && (i<=8 || i>=183);
        if(i==0){
            endpoint_front(q,b,endpoints.parameters);
        } else if(i==192){
            endpoint_tail(q,b,endpoints.parameters);
        } else if(!record_deep(q,i,b)&&!record_spatial(q,i,b))throw std::runtime_error("No native body for ordinal "+std::to_string(i));
        barrier();
    }
    // Return the last ordinal whose output is materialized at this point.
    unsigned record_step(StageQueue& q,unsigned i,bool fuse,bool striping) {
        auto it=stripes.find(i);
        if(!striping || it==stripes.end()){
            record(q,i,fuse);
            return i;
        }
        for(const auto& stripe:it->second.stripes){
            for(unsigned pass=0;pass<4;++pass){
                auto b=frames.at(i+pass);
                if(pass>0) b.slot[2]=(pass==2 ? stripe_a : stripe_b);
                if(pass<3) b.slot[3]=(pass==1 ? stripe_a : stripe_b);
                const int in_base=pass ? stripe[pass-1].tile_base : 0;
                const int out_base=pass==3 ? 0 : stripe[pass].tile_base;
                if(!record_small(q,i+pass,b,stripe[pass].first,in_base,out_base,stripe[pass].count))
                    throw std::runtime_error("Missing C32 stripe kernel");
                barrier();
            }
        }
        return i+3;
    }
    bool stripe_intermediate(unsigned ordinal) const {
        for(const auto& [first,plan]:stripes)
            if(ordinal>=first && ordinal<first+3) return true;
        return false;
    }
    unsigned stripe_count(unsigned entry) const {
        const auto it=stripes.find(entry);
        return it==stripes.end() ? 0u : unsigned(it->second.stripes.size());
    }

};
void check_stripe_coverage(const Graph& g,unsigned first,const C32Stripes& plan) {
    const unsigned tx=g.passes[first].pc[0],ty=g.passes[first].pc[14];
    std::vector<unsigned> exits(tx*ty);
    for(const auto& stripe:plan.stripes){
        std::set<unsigned> previous;
        for(unsigned stage=0;stage<4;++stage){
            const auto& p=g.passes[first+stage];
            const auto& slice=stripe[stage];
            small::WindowGrid geom{p.pc[0],p.pc[14],p.pc[1],p.pc[15]};
            std::set<unsigned> produced;
            for(unsigned wy=slice.first;wy<slice.first+slice.count;++wy)
                for(unsigned wx=0;wx<p.grid[0];++wx){
                    const small::Window win{2*int(wx)+geom.shift_x,2*int(wy)+geom.shift_y};
                    for(unsigned token=0;token<64;token+=16){
                        const int tile=win.corner(token).tile(geom);
                        if(tile<0) continue;
                        if(!produced.insert(unsigned(tile)).second || (stage && !previous.count(tile)))
                            throw std::runtime_error("C32 stripe tile coverage or producer ordering");
                        const size_t capacity=stage==1 ? plan.words_a : plan.words_b;
                        if(stage<3 && (tile<slice.tile_base*int(tx) ||
                           (size_t(tile-slice.tile_base*tx)+1)*16*32>capacity))
                            throw std::runtime_error("C32 stripe store outside scratch arena");
                        if(stage==3) ++exits.at(tile);
                    }
                }
            previous.swap(produced);
        }
    }
    if(std::any_of(exits.begin(),exits.end(),[](unsigned n){return n!=1;}))
        throw std::runtime_error("C32 stripe exits must cover the frame exactly once");
}

}
