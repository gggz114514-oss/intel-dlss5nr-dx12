layout(local_size_x=256) in;
#include "vit_common.glsl"
#define MH coopmat<float16_t,gl_ScopeSubgroup,8,16,gl_MatrixUseAccumulator>

// Stages 1 (ffn_contract) and 3/4 (projection) only: direct FP32 fragment ->
// single half narrowing -> fragment store.  No shared array is declared, so the
// kernel's workgroup shared footprint is 0.
void vit_direct_epilogue(MC acc,uint m,uint side,uint n0,uint lane) {
    MH res;
    uint col=n0+side*16u+(lane&15u);
    uint row0=m+(lane>>4u);
    for(uint ci=0u;ci<acc.length();++ci) {
        uint t=row0+2u*ci;
        res[ci]=float16_t(fma(float(w[pc.p2.x+col]),
                              float(x[pc.p5.x+vit_at(t,col,1024u)]),acc[ci]));
    }
    coopMatStore(res,y,pc.p5.w+vit_at(m,n0+side*16u,1024u),16u,RM);
}

void main() {
    uint sg=gl_SubgroupID,lane=gl_SubgroupInvocationID;
    uint side=sg>>2u;
    uint mA=gl_WorkGroupID.x*64u+(sg&3u)*8u,mB=mA+32u,n0=gl_WorkGroupID.y*32u;
    if(mA>=pc.p0.x)return;
    const uint K=4096u;
    uint aA=pc.p5.z+vit_at(mA,0u,K);
    uint b=vit_wbase(pc.p1.y,n0+16u*side,0u,K);
    MC accA=MC(0.0);
    if(mB<pc.p0.x) {
        uint aB=pc.p5.z+vit_at(mB,0u,K);
        MC accB=MC(0.0);
        MB firstB;
        MA firstA,firstAB;
        coopMatLoad(firstB,w,b,16u,CM);
        coopMatLoad(firstA,aHidden,aA,16u,RM);
        coopMatLoad(firstAB,aHidden,aB,16u,RM);
        [[dont_unroll]] for(uint k=0u;k<K-64u;k+=64u) {
            uint ak=k*16u,bk=k*32u;
            accA=coopMatMulAdd(firstA,firstB,accA);
            accB=coopMatMulAdd(firstAB,firstB,accB);
            { // K offset=16
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+512u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+256u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+256u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
            { // K offset=32
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+1024u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+512u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+512u,16u,RM);
                // Issue the next window before consuming the last two K16 groups.
                coopMatLoad(firstB,w,b+bk+2048u,16u,CM);
                coopMatLoad(firstA,aHidden,aA+ak+1024u,16u,RM);
                coopMatLoad(firstAB,aHidden,aB+ak+1024u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
            { // K offset=48
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+1536u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+768u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+768u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
        }
        { // Last window consumes the carried first step.
            const uint k=K-64u;
            uint ak=k*16u,bk=k*32u;
            accA=coopMatMulAdd(firstA,firstB,accA);
            accB=coopMatMulAdd(firstAB,firstB,accB);
            { // K offset=16
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+512u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+256u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+256u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
            { // K offset=32
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+1024u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+512u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+512u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
            { // K offset=48
                MB w0;
                MA af,bf;
                coopMatLoad(w0,w,b+bk+1536u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+768u,16u,RM);
                coopMatLoad(bf,aHidden,aB+ak+768u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
                accB=coopMatMulAdd(bf,w0,accB);
            }
        }
        vit_direct_epilogue(accA,mA,side,n0,lane);
        vit_direct_epilogue(accB,mB,side,n0,lane);
    } else {
        MB firstB;
        MA firstA;
        coopMatLoad(firstB,w,b,16u,CM);
        coopMatLoad(firstA,aHidden,aA,16u,RM);
        [[dont_unroll]] for(uint k=0u;k<K-64u;k+=64u) {
            uint ak=k*16u,bk=k*32u;
            accA=coopMatMulAdd(firstA,firstB,accA);
            { // K offset=16
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+512u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+256u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
            { // K offset=32
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+1024u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+512u,16u,RM);
                // Issue the next window before consuming the last two K16 groups.
                coopMatLoad(firstB,w,b+bk+2048u,16u,CM);
                coopMatLoad(firstA,aHidden,aA+ak+1024u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
            { // K offset=48
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+1536u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+768u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
        }
        { // Last window consumes the carried first step.
            const uint k=K-64u;
            uint ak=k*16u,bk=k*32u;
            accA=coopMatMulAdd(firstA,firstB,accA);
            { // K offset=16
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+512u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+256u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
            { // K offset=32
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+1024u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+512u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
            { // K offset=48
                MB w0;
                MA af;
                coopMatLoad(w0,w,b+bk+1536u,16u,CM);
                coopMatLoad(af,aHidden,aA+ak+768u,16u,RM);
                accA=coopMatMulAdd(af,w0,accA);
            }
        }
        vit_direct_epilogue(accA,mA,side,n0,lane);
    }
}
