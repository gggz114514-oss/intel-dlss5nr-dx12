#pragma once

namespace small {

ESIMD_INLINE unsigned pixel(unsigned x,unsigned y,unsigned tiles_x) {
    return (y/4*tiles_x+x/4)*16+(y%4)*4+x%4;
}

ESIMD_INLINE simd<half,32> pool_pair(H128 x) {
    const auto top=x.select<16,1>(0).read()+x.select<16,1>(16).read();
    const auto bottom=x.select<16,1>(64).read()+x.select<16,1>(80).read();
    const auto next_top=x.select<16,1>(32).read()+x.select<16,1>(48).read();
    const auto next_bottom=x.select<16,1>(96).read()+x.select<16,1>(112).read();
    const simd<half,16> first=top+bottom,second=next_top+next_bottom;
    simd<half,32> out;
    out.select<16,1>(0)=first*half(0.25f);
    out.select<16,1>(16)=second*half(0.25f);
    return out;
}

ESIMD_INLINE void front_pool(half* out,unsigned tiles_x,Window corner,unsigned token,HalfPair value) {
    constexpr auto props=es::properties{es::alignment<32>,
        es::cache_hint_L1<es::cache_hint::uncached>,es::cache_hint_L2<es::cache_hint::write_back>};
    half* dst=out+pixel(2*corner.x,2*corner.y+(token%16)/8,tiles_x)*32;
    auto left=pool_pair(value.left),right=pool_pair(value.right);
    es::block_store<half,16>(dst,left.select<16,1>(0).read(),props);
    es::block_store<half,16>(dst+16,right.select<16,1>(0).read(),props);
    es::block_store<half,16>(dst+32,left.select<16,1>(16).read(),props);
    es::block_store<half,16>(dst+48,right.select<16,1>(16).read(),props);
}

ESIMD_INLINE void downsample64(half* out,const half* w,Window win,int width,int height,
                               unsigned id,unsigned token,unsigned part,const HalfPair (&value)[2]){
    es::barrier();
    #pragma unroll
    for(unsigned i=0;i<2;++i){
        const unsigned row=token/32*8+token/16%2*2+i*4;
        auto l=pool_pair(value[i].left),r=pool_pair(value[i].right);
        es::slm_block_store<unsigned,16>(kv_tile(part*panel,row,0)*2,l.bit_cast_view<unsigned>().read());
        es::slm_block_store<unsigned,16>(kv_tile(part*panel,row,16)*2,r.bit_cast_view<unsigned>().read());
    }
    es::barrier();
    F128 acc[2]={0,0};
    #pragma unroll
    for(unsigned k=0;k<64;k+=16){
        const auto b=load_weight_fp16<128>(w,id*16,k);
        #pragma unroll
        for(unsigned i=0;i<2;++i) acc[i]=dot(acc[i],load_kv(k/32*panel,8*i,k%32),b);
    }
    #pragma unroll
    for(unsigned i=0;i<2;++i){
        const int x=2*win.x,y=2*win.y+2*i;
        if(x>=0 && x+3<width && y>=0 && y+1<height)
            store_c<128>(out,pixel(x,y,width/4),id*16,H128(acc[i]));
    }
}

ESIMD_INLINE H128 nearest_pair(simd<half,32> pair) {
    const auto left=pair.replicate_w<2,16>(0),right=pair.replicate_w<2,16>(16);
    H128 out;
    out.select<32,1>(0)=left;
    out.select<32,1>(32)=right;
    out.select<32,1>(64)=left;
    out.select<32,1>(96)=right;
    return out;
}

ESIMD_INLINE HalfPair gather_tail(const half* input,const half* skip,const half* gains,
                                 unsigned coarse_tiles,Window corner,int tile,unsigned token) {
    if (tile<0) return {H128(half(0)),H128(half(0))};
    constexpr auto aligned=es::properties{es::alignment<16>,
        es::cache_hint_L1<es::cache_hint::cached>,es::cache_hint_L2<es::cache_hint::cached>};
    const half* coarse=input+pixel(corner.x*2,corner.y*2+(token%16)/8,coarse_tiles)*32;
    auto scales=es::block_load<half,64>(gains,aligned);
    auto low=es::block_load<half,64>(coarse,aligned);
    auto weighted=rounded_half(simd<half,64>(low*scales.replicate_w<2,32>(32)));

    simd<half,32> left,right;
    left.select<16,1>(0)=weighted.select<16,1>(0);
    left.select<16,1>(16)=weighted.select<16,1>(32);
    right.select<16,1>(0)=weighted.select<16,1>(16);
    right.select<16,1>(16)=weighted.select<16,1>(48);

    const H128 hi0=rounded_half(H128(input_block<32>(skip,tile,token,0)*scales.replicate_w<8,16>(0)));
    const H128 hi1=rounded_half(H128(input_block<32>(skip,tile,token,16)*scales.replicate_w<8,16>(16)));
    return {nearest_pair(left)+hi0,nearest_pair(right)+hi1};
}

struct UpTile64 {
    HalfPair left, right;
};

ESIMD_INLINE UpTile64 up_project64(const half* input,const half* w,unsigned n) {
    F128 top0=0,bottom0=0,top1=0,bottom1=0;
    #pragma unroll 2
    for (unsigned k=0;k<128;k+=16) {
        const H256 wa=load_weight_fp16<64>(w,n,k),wb=load_weight_fp16<64>(w,n+16,k);
        const auto top=load_a<128>(input,0,k),bottom=load_a<128>(input,8,k);
        top0=dot(top0,top,wa);
        bottom0=dot(bottom0,bottom,wa);
        top1=dot(top1,top,wb);
        bottom1=dot(bottom1,bottom,wb);
    }
    return {{H128(top0),H128(bottom0)},{H128(top1),H128(bottom1)}};
}

ESIMD_INLINE H128 up_project32(const half* input,const half* w,unsigned row,unsigned n) {
    F128 out=0;
    #pragma unroll
    for (unsigned k=0;k<64;k+=16)
        out=dot(out,load_a<64>(input,row,k),load_weight_fp16<32>(w,n,k));
    return H128(out);
}

// Supply the same logical 4x4 coarse window for shifted and unshifted
// C32 fusion. A shifted row can cross two physical 4x4 storage tiles.
ESIMD_INLINE H128 up_project32_shifted(const half* input,const half* w,int origin_x,int origin_y,
                                     int width,int height,unsigned row,unsigned n) {
    F128 out=0;
    #pragma unroll 1
    for(unsigned k=0;k<64;k+=16) {
        H128 a(half(0));
        #pragma unroll
        for(unsigned i=0;i<8;++i){
            const int x=origin_x+int((row+i)%4),y=origin_y+int((row+i)/4);
            if(x>=0 && y>=0 && x<width && y<height){
                const unsigned at=((unsigned(y)/4)*(unsigned(width)/4)+unsigned(x)/4)*16
                                 +4*(unsigned(y)%4)+unsigned(x)%4;
                a.select<16,1>(16*i)=es::block_load<half,16>(input+at*64+k,cached_scale);
            }
        }
        out=dot(out,a,load_weight_fp16<32>(w,n,k));
    }
    return H128(out);
}

// Only two adjacent projected coarse pixels contribute to an M8 fine tile.
ESIMD_INLINE simd<half,32> coarse_pair(unsigned token,unsigned col) {
    const unsigned r=token/32*8+token%16/8*4+token/16%2*2;
    auto packed=es::slm_block_load<uint64_t,8>(kv_tile(0,r,col)*2);
    return packed.bit_cast_view<half>().read();
}

ESIMD_INLINE H128 up_blend(simd<half,32> projection,H128 skip,simd<half,16> gain) {
    const auto side=rounded_half(H128(skip*gain.replicate_w<8,16>(0)));
    return nearest_pair(projection)+side;
}

template<unsigned Start>
ESIMD_INLINE void store_up64_window(Window win,WindowGrid geom,UpTile64 projected,
        const half* skip,simd<half,16> gain0,simd<half,16> gain1,half* out,unsigned n){
    // Two adjacent 4x4 tiles, each containing two M8 subtiles.
    HalfPair data[4];int tiles[4];
    #pragma unroll
    for(unsigned i=0;i<4;++i){
        const unsigned t=Start+i*8;
        tiles[i]=win.corner(t).tile(geom);
        data[i]={input_block<64>(skip,tiles[i],t,n),input_block<64>(skip,tiles[i],t,n+16)};
    }
    #pragma unroll
    for(unsigned i=0;i<4;++i) if(tiles[i]>=0){
        const unsigned t=Start+i*8,row=t%16/8*4+t/16%2*2;
        auto a=Start==0?projected.left.left:projected.left.right;
        auto b=Start==0?projected.right.left:projected.right.right;
        const unsigned m=unsigned(tiles[i])*16+t%16;
        store_c<64>(out,m,n,up_blend(a.template select<32,1>(row*16).read(),data[i].left,gain0));
        store_c<64>(out,m,n+16,up_blend(b.template select<32,1>(row*16).read(),data[i].right,gain1));
    }
}

} // namespace small
