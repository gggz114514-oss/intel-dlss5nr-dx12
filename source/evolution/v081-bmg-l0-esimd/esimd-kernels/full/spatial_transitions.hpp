#pragma once

namespace spatial_deep {

ESIMD_INLINE unsigned token_row(unsigned x,unsigned y,unsigned width) {
    return ((y/4)*(width/4)+x/4)*16+4*(y%4)+x%4;
}

template<int C> class UpBlend;
template<int C>
void up_blend(StageQueue& q,const Bindings& b) {
    constexpr int K=2*C;
    const auto g=geometry(b);
    const unsigned low_width=b.pc[26];
    const auto* x=b.slot[11];
    const auto* skip=b.slot[9]+b.pc[18];
    const auto* scale=b.slot[8]+b.pc[22];
    const auto* w=b.w[6];
    auto* dst=b.slot[10];
    q.parallel_for<UpBlend<C>>(spatial_range(b,C/16,2),small_grf,
      [=](sycl::nd_item<3> it) SYCL_ESIMD_KERNEL {
        const unsigned n=it.get_group(2)*16,m=it.get_local_id(2)*32;
        const H128 gain=es::block_load<half,16>(scale+n,raw_gain_hint).replicate_w<8,16>(0);
        int row[4];unsigned left[4],right[4];
        F128 acc[4]={0,0,0,0};
        const unsigned wx=g.one_window?g.sx:it.get_group(1),wy=g.one_window?g.sy:it.get_group(0);
        #pragma unroll
        for(unsigned i=0;i<4;++i){
            const unsigned token=m+8*i;
            row[i]=image_row(g,it,token);
            const unsigned xx=2*(2*int(wx)+g.dx+int(token/16%2));
            const unsigned yy=2*(2*int(wy)+g.dy+int(token/32))+token/8%2;
            // Invalid corners use a valid, discarded source. No out-of-range speculative reads.
            left[i]=row[i]>=0?token_row(xx,yy,low_width):0;
            right[i]=row[i]>=0?token_row(xx+1,yy,low_width):0;
        }
        if(row[0]<0 && row[2]<0) return;
        for(unsigned k=0;k<K;k+=16){
            const auto weight=load_weight_fp16<C>(w,n,k);
            H128 tile[4];
            #pragma unroll
            for(unsigned i=0;i<4;++i){
                auto a=es::block_load<half,16>(x+left[i]*K+k,cached_scale).replicate_w<2,16>(0);
                auto b=es::block_load<half,16>(x+right[i]*K+k,cached_scale).replicate_w<2,16>(0);
                tile[i]=0;
                tile[i].template select<32,1>(0)=a;
                tile[i].template select<32,1>(32)=b;
                tile[i].template select<32,1>(64)=a;
                tile[i].template select<32,1>(96)=b;
            }
            #pragma unroll
            for(unsigned i=0;i<4;++i) acc[i]=dot(acc[i],tile[i],weight);
        }
        #pragma unroll
        for(unsigned i=0;i<4;++i) if(row[i]>=0){
            const H128 residual=rounded_half(H128(load_a<C>(skip,row[i],n)*gain));
            store_c<C>(dst,row[i],n,H128(acc[i])+residual);
        }
    });
}

template<int C> class PoolDown;
template<int C>
void pool_down(StageQueue& q,const Bindings& b) {
    const unsigned width=b.pc[21], height=b.pc[22];
    const unsigned valid_width=b.pc[28], valid_height=b.pc[29];
    const unsigned source_width=unsigned(b.pc[0])*4;
    const auto* src=b.slot[3];
    auto* means=b.scratch;
    q.parallel_for<PoolDown<C>>(sycl::nd_range<3>{{height/4,width/4,2*C/16},{1,1,2}},small_grf,
      [=](sycl::nd_item<3> it) SYCL_ESIMD_KERNEL {
        const unsigned tx=it.get_group(1),ty=it.get_group(0),n=it.get_group(2)*16;
        const unsigned sub=it.get_local_id(2)*8,first=(ty*(width/4)+tx)*16+sub;
        H128 result(0);
        #pragma unroll
        for (int i=0;i<8;++i) {
            const unsigned x=tx*4+(i%4),y=ty*4+(sub+i)/4;
            if (x>=valid_width || y>=valid_height) continue;
            const unsigned sx=x*2,sy=y*2;
            const unsigned at=token_row(sx,sy,source_width)*C+n;
            const auto a=es::block_load<half,16>(src+at,cached_scale);
            const auto c=es::block_load<half,16>(src+at+4*C,cached_scale);
            const simd<half,16> top=a+es::block_load<half,16>(src+at+C,cached_scale);
            const simd<half,16> bottom=c+es::block_load<half,16>(src+at+5*C,cached_scale);
            const simd<half,16> sum=top+bottom;
            result.template select<16,1>(16*i)=sum*half(0.25f);
        }
        store_c<C>(means,first,n,result);
    });
}

template<int C> class DownProjection;
template<int C>
void down_projection(StageQueue& q,const Bindings& b) {
    constexpr int N=2*C;
    const auto* means=b.scratch;
    const auto* w=b.w[5];
    auto* dst=b.slot[9]+b.pc[26];
    const unsigned rows=unsigned(b.pc[21])*unsigned(b.pc[22]);
    q.parallel_for<DownProjection<C>>(sycl::nd_range<2>{{aligned_items(rows,32,1),N/16},{1,2}},small_grf,
      [=](sycl::nd_item<2> it) SYCL_ESIMD_KERNEL {
        const unsigned row=it.get_global_id(0)*32,n=it.get_global_id(1)*16;
        F128 acc[4]={0,0,0,0};
        for (unsigned k=0;k<C;k+=16) {
            const auto weight=load_weight_fp16<N>(w,n,k);
            #pragma unroll
            for (int i=0;i<4;++i)
                acc[i]=dot(acc[i],load_a<C>(means,clamp_rows(row+8*i,rows-8),k),weight);
        }
        #pragma unroll
        for (int i=0;i<4;++i)
            if(row+8*i<rows) store_c<N>(dst,row+8*i,n,H128(acc[i]));
    });
}

template<int C>
void downsample(StageQueue& q,const Bindings& b) {
    output<C,false,false>(q,b,b.slot[6],b.slot[7],b.w[4],b.slot[0]+b.pc[18],b.slot[3]);
    b.barrier();
    pool_down<C>(q,b);
    b.barrier();
    down_projection<C>(q,b);
}

} // namespace spatial_deep
