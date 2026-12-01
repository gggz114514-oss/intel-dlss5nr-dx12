layout(local_size_x=256u) in;
#include "vit_common.glsl"
#define MH coopmat<float16_t,gl_ScopeSubgroup,8,16,gl_MatrixUseAccumulator>
void store_tile(MC accumulator, uint m, uint n) {
    MH result=MH(accumulator);
    for(uint c=0u;c<result.length();++c)result[c]=vit_cubic(result[c]);
    coopMatStore(result,aHidden,pc.p5.z+vit_at(m,n,4096u),16u,RM);
}
void main() {
    uint sg=gl_SubgroupID;
    uint m=gl_WorkGroupID.x*64u+(sg/4u)*32u;
    uint n=gl_WorkGroupID.y*128u+(sg%4u)*32u;
    if(m>=pc.p0.x)return;
    const uint K=1024u;
    uint wb=pc.p1.x;
    MC acc00=MC(0.0),acc01=MC(0.0);
    MC acc10=MC(0.0),acc11=MC(0.0);
    MC acc20=MC(0.0),acc21=MC(0.0);
    MC acc30=MC(0.0),acc31=MC(0.0);
    if(m+24u<pc.p0.x) {
        for(uint k=0u;k<K;k+=32u) {
            {
                MB b0,b1;
                coopMatLoad(b0,w,vit_wbase(wb,n+0u,k,K),16u,CM);
                coopMatLoad(b1,w,vit_wbase(wb,n+16u,k,K),16u,CM);
                MA a;
                coopMatLoad(a,x,pc.p5.x+vit_at(m+0u,k,K),16u,RM);
                acc00=coopMatMulAdd(a,b0,acc00);
                acc01=coopMatMulAdd(a,b1,acc01);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+8u,k,K),16u,RM);
                acc10=coopMatMulAdd(a,b0,acc10);
                acc11=coopMatMulAdd(a,b1,acc11);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+16u,k,K),16u,RM);
                acc20=coopMatMulAdd(a,b0,acc20);
                acc21=coopMatMulAdd(a,b1,acc21);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+24u,k,K),16u,RM);
                acc30=coopMatMulAdd(a,b0,acc30);
                acc31=coopMatMulAdd(a,b1,acc31);
            }
            {
                MB b0,b1;
                coopMatLoad(b0,w,vit_wbase(wb,n+0u,k+16u,K),16u,CM);
                coopMatLoad(b1,w,vit_wbase(wb,n+16u,k+16u,K),16u,CM);
                MA a;
                coopMatLoad(a,x,pc.p5.x+vit_at(m+0u,k+16u,K),16u,RM);
                acc00=coopMatMulAdd(a,b0,acc00);
                acc01=coopMatMulAdd(a,b1,acc01);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+8u,k+16u,K),16u,RM);
                acc10=coopMatMulAdd(a,b0,acc10);
                acc11=coopMatMulAdd(a,b1,acc11);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+16u,k+16u,K),16u,RM);
                acc20=coopMatMulAdd(a,b0,acc20);
                acc21=coopMatMulAdd(a,b1,acc21);
                coopMatLoad(a,x,pc.p5.x+vit_at(m+24u,k+16u,K),16u,RM);
                acc30=coopMatMulAdd(a,b0,acc30);
                acc31=coopMatMulAdd(a,b1,acc31);
            }
        }
        store_tile(acc00,m+0u,n+0u);
        store_tile(acc01,m+0u,n+16u);
        store_tile(acc10,m+8u,n+0u);
        store_tile(acc11,m+8u,n+16u);
        store_tile(acc20,m+16u,n+0u);
        store_tile(acc21,m+16u,n+16u);
        store_tile(acc30,m+24u,n+0u);
        store_tile(acc31,m+24u,n+16u);
    } else {
        bool has1=(m+8u)<pc.p0.x;
        bool has2=(m+16u)<pc.p0.x;
        for(uint k=0u;k<K;k+=16u) {
            MB b0,b1;
            coopMatLoad(b0,w,vit_wbase(wb,n+0u,k,K),16u,CM);
            coopMatLoad(b1,w,vit_wbase(wb,n+16u,k,K),16u,CM);
            MA a;
            coopMatLoad(a,x,pc.p5.x+vit_at(m+0u,k,K),16u,RM);
            acc00=coopMatMulAdd(a,b0,acc00);
            acc01=coopMatMulAdd(a,b1,acc01);
            if(has1) {
                coopMatLoad(a,x,pc.p5.x+vit_at(m+8u,k,K),16u,RM);
                acc10=coopMatMulAdd(a,b0,acc10);
                acc11=coopMatMulAdd(a,b1,acc11);
            }
            if(has2) {
                coopMatLoad(a,x,pc.p5.x+vit_at(m+16u,k,K),16u,RM);
                acc20=coopMatMulAdd(a,b0,acc20);
                acc21=coopMatMulAdd(a,b1,acc21);
            }
        }
        store_tile(acc00,m+0u,n+0u);
        store_tile(acc01,m+0u,n+16u);
        if(has1) {
            store_tile(acc10,m+8u,n+0u);
            store_tile(acc11,m+8u,n+16u);
        }
        if(has2) {
            store_tile(acc20,m+16u,n+0u);
            store_tile(acc21,m+16u,n+16u);
        }
    }
}
