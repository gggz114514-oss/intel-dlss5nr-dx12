#pragma once

template<int Rows> class SplitL0;
template<int Rows>
void split_l0(StageQueue& q, const half* x, const half* w0, const half* w1,
              const half* w2, half* f,unsigned split_rows) {
    static_assert(Rows == 8);
    constexpr int Blocks = Rows / 8;
    q.parallel_for<SplitL0<Rows>>(sycl::nd_range<1>{(split_rows / Rows) * 8, 8}, small_grf,
      [=](sycl::nd_item<1> it) SYCL_ESIMD_KERNEL {
        const unsigned tile = it.get_global_linear_id();
        const unsigned m = tile / 8 * Rows, n = tile % 8 * 64;
        H128 input[Blocks][4];
        {
            F128 projected[Blocks][4];
            #pragma unroll
            for (int i = 0; i < Blocks; ++i)
                #pragma unroll
                for (int j = 0; j < 4; ++j) projected[i][j] = 0;
            #pragma unroll 2
            for (unsigned k = 0; k < 512; k += 16) {
                #pragma unroll
                for (int j = 0; j < 4; ++j)
                    prefetch_weight_fp16<512>(w0,n+16*j,(k+32)&511);
                H256 weights[4];
                #pragma unroll
                for(unsigned j=0;j<4;++j) weights[j]=load_weight_fp16<512>(w0,n+16*j,k);
                const H128 a=load_a<512>(x,m,k);
                #pragma unroll
                for(unsigned j=0;j<4;++j) projected[0][j]=dot(projected[0][j],a,weights[j]);
            }
            #pragma unroll
            for (int i = 0; i < Blocks; ++i)
                #pragma unroll
                for (int j = 0; j < 4; ++j) input[i][j] = projected[i][j];
        }
        F128 result[Blocks][4];
        #pragma unroll
        for (int i = 0; i < Blocks; ++i)
            #pragma unroll
            for (int j = 0; j < 4; ++j) result[i][j] = 0;
        for (unsigned k=0;k<256;k+=32){
            H256 el[4],eh[4];
            #pragma unroll
            for(unsigned j=0;j<4;++j){
                el[j]=load_weight_fp16<2048>(w1,4*n+k,16*j);
                eh[j]=load_weight_fp16<2048>(w1,4*n+k+16,16*j);
            }
            F128 z_lo=0,z_hi=0;
            #pragma unroll
            for(unsigned j=0;j<4;++j){
                z_lo=dot(z_lo,input[0][j],el[j]);
                z_hi=dot(z_hi,input[0][j],eh[j]);
                prefetch_weight_fp16<2048>(w1,4*n+((k+32)&255),16*j);
                prefetch_weight_fp16<512>(w2,n+16*j,(k+32)&255);
                prefetch_weight_fp16<2048>(w1,4*n+((k+48)&255),16*j);
                prefetch_weight_fp16<512>(w2,n+16*j,(k+48)&255);
            }
            const H128 act_lo=cubic(H128(z_lo)),act_hi=cubic(H128(z_hi));
            #pragma unroll
            for(unsigned j=0;j<4;++j) result[0][j]=dot(result[0][j],act_lo,load_weight_fp16<512>(w2,n+16*j,k));
            #pragma unroll
            for(unsigned j=0;j<4;++j) result[0][j]=dot(result[0][j],act_hi,load_weight_fp16<512>(w2,n+16*j,k+16));
        }
        #pragma unroll
        for (int i = 0; i < Blocks; ++i)
            #pragma unroll
            for (int j = 0; j < 4; ++j)
                store_c<512>(f,m+8*i,n+16*j,H128(result[i][j]));
    });
}

