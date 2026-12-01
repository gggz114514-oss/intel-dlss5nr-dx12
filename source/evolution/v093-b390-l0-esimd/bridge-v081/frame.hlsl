cbuffer Constants : register(b0) {
    uint4 sizes;      // network width/height, render width/height
    uint4 bases;      // color xy, motion xy
    uint4 depthCfg;   // depth xy, network pitch, has depth
    uint4 colorAxis;  // vertical offset/taps, horizontal offset/taps
    uint4 motionAxis;
    uint4 catAxis;    // horizontal offset/taps, vertical offset/taps
    uint4 fovea;      // x meta offset, y meta offset, colourLimit (0=off, 1=on), unused
};
Texture2D<float4> colorImage : register(t0);
Texture2D<float2> motionImage : register(t1);
Texture2D<float> depthImage : register(t2);
Buffer<uint> weights : register(t3);
RWByteAddressBuffer netColor : register(u0);
RWByteAddressBuffer netMotion : register(u1);
RWByteAddressBuffer netDepth : register(u2);
RWByteAddressBuffer scratch : register(u3);
RWByteAddressBuffer netOutput : register(u4);
RWTexture2D<float4> outputImage : register(u5);

int3 xy(uint x, uint y, uint2 base) {return int3(uint2(x,y)+base,0);}
float3 half_round(float3 x) {return f16tof32(f32tof16(x));}
uint rowIndex(uint2 p) {return p.y*depthCfg.z+p.x;}

uint2 pack_half4(float4 v) {
    return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16), f32tof16(v.z)|(f32tof16(v.w)<<16));
}
float4 unpack_half4(uint2 p) {
    return float4(f16tof32(p.x&0xffffu), f16tof32(p.x>>16), f16tof32(p.y&0xffffu), f16tof32(p.y>>16));
}
void store_net_color(uint index, float4 c) {
    if((fovea.w&1u)!=0u) netColor.Store2(index*8u, pack_half4(c));
    else netColor.Store4(index*16u, asuint(c));
}
float3 load_net_color3(uint index) {
    if((fovea.w&1u)!=0u) return unpack_half4(netColor.Load2(index*8u)).rgb;
    return asfloat(netColor.Load3(index*16u));
}
float4 load_net_output4(uint index) {
    if((fovea.w&1u)!=0u) return unpack_half4(netOutput.Load2(index*8u));
    return asfloat(netOutput.Load4(index*16u));
}
float3 load_net_output3(uint index) {
    if((fovea.w&1u)!=0u) return unpack_half4(netOutput.Load2(index*8u)).rgb;
    return asfloat(netOutput.Load3(index*16u));
}

float hybrid_curve(float m) {
    if(m<=0.75f) return m;
    float e=(m-0.75f)*4.0f;
    return 0.75f+0.25f*(e*rsqrt(e*e+1.0f));
}
float3 hybrid_encode(float3 v) {
    v=max(v,0.0f);
    float m=max(v.r,max(v.g,v.b));
    if(m<=1e-6f) return v;
    return v*(hybrid_curve(m)/m);
}
float hybrid_inv(float y) {
    if(y<=0.75f) return y;
    float u=min((y-0.75f)*4.0f,0.999999f);
    float e=u*rsqrt(max(1.0f-u*u,1e-8f));
    return 0.75f+0.25f*e;
}
float3 hybrid_decode(float3 y) {
    y=max(y,0.0f);
    float m=max(y.r,max(y.g,y.b));
    if(m<=1e-6f) return y;
    return y*(hybrid_inv(m)/m);
}

[numthreads(16,8,1)]
void NativePrepare(uint3 p : SV_DispatchThreadID) {
    if(p.x>=depthCfg.z || p.y>=((sizes.y+3)&~3u))return;
    uint2 q=min(p.xy,sizes.xy-1);
    uint index=rowIndex(p.xy);
    float4 c=colorImage.Load(xy(q.x,q.y,bases.xy));
    if((fovea.w&4u)!=0u) c.rgb=hybrid_encode(c.rgb);
    store_net_color(index,c);
    netMotion.Store2(index*8,asuint(motionImage.Load(xy(q.x,q.y,bases.zw))));
    netDepth.Store(index*4,asuint(depthCfg.w!=0 ? depthImage.Load(xy(q.x,q.y,depthCfg.xy)) : 0.f));
}

groupshared uint s_py_idx[4][32];
groupshared float s_py_w[4][32];

[numthreads(32,4,1)]
void PrepareY(uint3 p : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID) {
    bool rowOk=p.y<sizes.y;
    bool active=rowOk && p.x<sizes.z;
    precise float4 c=0;
    [loop] for(uint baseC=0;baseC<colorAxis.y;baseC+=32) {
        uint k=baseC+gtid.x;
        if(rowOk && k<colorAxis.y) {
            uint a=colorAxis.x+(p.y*colorAxis.y+k)*2;
            s_py_idx[gtid.y][gtid.x]=weights[a];
            s_py_w[gtid.y][gtid.x]=asfloat(weights[a+1]);
        }
        GroupMemoryBarrierWithGroupSync();
        if(active) {
            uint cnt=min(32u,colorAxis.y-baseC);
            [loop] for(uint iC=0;iC<cnt;++iC) {
                c=c+colorImage.Load(xy(p.x,s_py_idx[gtid.y][iC],bases.xy))*s_py_w[gtid.y][iC];
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    precise float2 m=0;
    [loop] for(uint baseM=0;baseM<motionAxis.y;baseM+=32) {
        uint j=baseM+gtid.x;
        if(rowOk && j<motionAxis.y) {
            uint a=motionAxis.x+(p.y*motionAxis.y+j)*2;
            s_py_idx[gtid.y][gtid.x]=weights[a];
            s_py_w[gtid.y][gtid.x]=asfloat(weights[a+1]);
        }
        GroupMemoryBarrierWithGroupSync();
        if(active) {
            uint cnt=min(32u,motionAxis.y-baseM);
            [loop] for(uint iM=0;iM<cnt;++iM) {
                m=m+motionImage.Load(xy(p.x,s_py_idx[gtid.y][iM],bases.zw))*s_py_w[gtid.y][iM];
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if(active) {
        uint px=p.y*sizes.z+p.x;
        uint motionBase=sizes.z*sizes.y*16;
        scratch.Store4(px*16,asuint(c));
        scratch.Store2(motionBase+px*8,asuint(m));
    }
}

groupshared float4 s_px_col[4][128];
groupshared float2 s_px_mot[4][128];

[numthreads(16,4,1)]
void PrepareX(uint3 p : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    bool active=(p.x<depthCfg.z) && (p.y<((sizes.y+3)&~3u));
    uint2 q=min(p.xy,sizes.xy-1);
    uint qy=min(p.y,sizes.y-1);
    uint x0=min(gid.x*16,sizes.x-1);
    uint x1=min(gid.x*16+15,sizes.x-1);
    uint sx_min=min(weights[colorAxis.z+x0*colorAxis.w*2],
                    weights[motionAxis.z+x0*motionAxis.w*2]);
    uint sx_max=max(weights[colorAxis.z+(x1*colorAxis.w+colorAxis.w-1)*2],
                    weights[motionAxis.z+(x1*motionAxis.w+motionAxis.w-1)*2]);
    uint span=sx_max-sx_min+1;
    uint motionBase=sizes.z*sizes.y*16;
    uint rowOffset=qy*sizes.z;
    precise float4 c=0;
    precise float2 m=0;
    if(span<=128) {
        [loop] for(uint i=gtid.x;i<span;i+=16) {
            uint colIdx=rowOffset+sx_min+i;
            s_px_col[gtid.y][i]=asfloat(scratch.Load4(colIdx*16));
            s_px_mot[gtid.y][i]=asfloat(scratch.Load2(motionBase+colIdx*8));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(active) {
        if(span<=128) {
            [loop] for(uint k=0;k<colorAxis.w;++k) {
                uint a=colorAxis.z+(q.x*colorAxis.w+k)*2;
                c=c+s_px_col[gtid.y][weights[a]-sx_min]*asfloat(weights[a+1]);
            }
            [loop] for(uint j=0;j<motionAxis.w;++j) {
                uint a=motionAxis.z+(q.x*motionAxis.w+j)*2;
                m=m+s_px_mot[gtid.y][weights[a]-sx_min]*asfloat(weights[a+1]);
            }
        } else {
            [loop] for(uint k2=0;k2<colorAxis.w;++k2) {
                uint a=colorAxis.z+(q.x*colorAxis.w+k2)*2;
                c=c+asfloat(scratch.Load4((rowOffset+weights[a])*16))*asfloat(weights[a+1]);
            }
            [loop] for(uint j2=0;j2<motionAxis.w;++j2) {
                uint a=motionAxis.z+(q.x*motionAxis.w+j2)*2;
                m=m+asfloat(scratch.Load2(motionBase+(rowOffset+weights[a])*8))*asfloat(weights[a+1]);
            }
        }
        uint2 d;
        if(fovea.x!=0) {
            uint ax=fovea.x+q.x*2;
            uint ay=fovea.y+q.y*2;
            m=m*float2(asfloat(weights[ax+1]),asfloat(weights[ay+1]));
            d=min(uint2(weights[ax],weights[ay]),sizes.zw-1);
        } else {
            m=m*(float2(sizes.xy)/float2(sizes.zw));
            d=min(uint2(floor((float2(q)+0.5f)*float2(sizes.zw)/float2(sizes.xy))),sizes.zw-1);
        }
        float depth=depthCfg.w!=0 ? depthImage.Load(xy(d.x,d.y,depthCfg.xy)) : 0.f;
        uint index=rowIndex(p.xy);
        float4 colOut=(fovea.w&4u)!=0u ? float4(hybrid_encode(c.rgb),saturate(c.a)) : saturate(c);
        store_net_color(index,colOut);
        netMotion.Store2(index*8,asuint(m));
        netDepth.Store(index*4,asuint(depth));
    }
}

float3 apply_hdr_resolve(float3 origPos, float3 proxyIn, float3 proxyOut) {
    float3 resolved=max(hybrid_decode(proxyOut),0.0f);
    float origY=dot(origPos,float3(0.212639f,0.715169f,0.072192f));
    float resY=dot(resolved,float3(0.212639f,0.715169f,0.072192f));
    if(origY>1e-4f) {
        float ratio=resY/origY;
        float clampedRatio=clamp(ratio,0.25f,4.0f);
        if(clampedRatio!=ratio && resY>1e-6f) resolved*=clampedRatio/ratio;
    }
    if(max(origPos.r,max(origPos.g,origPos.b))<=1.0f) {
        float3 inputEdit=abs(proxyOut-proxyIn);
        float limit=2.0f*max(inputEdit.r,max(inputEdit.g,inputEdit.b));
        float3 resid=resolved-origPos;
        float3 mag=abs(resid);
        float peak=max(mag.r,max(mag.g,mag.b));
        if(peak>limit && peak>1e-6f) resolved=origPos+resid*(limit/peak);
    }
    return resolved;
}

float3 apply_hud_fix(uint2 px, float3 orig, float3 candidate) {
    uint2 maxP=sizes.zw-1u;
    float3 cL=colorImage.Load(xy(px.x>0u?px.x-1u:0u,px.y,bases.xy)).rgb;
    float3 cR=colorImage.Load(xy(min(px.x+1u,maxP.x),px.y,bases.xy)).rgb;
    float3 cU=colorImage.Load(xy(px.x,px.y>0u?px.y-1u:0u,bases.xy)).rgb;
    float3 cD=colorImage.Load(xy(px.x,min(px.y+1u,maxP.y),bases.xy)).rgb;
    float3 nMin=min(min(cL,cR),min(cU,cD));
    float3 nMax=max(max(cL,cR),max(cU,cD));
    float3 sp=nMax-nMin;
    float edge=max(sp.r,max(sp.g,sp.b));
    float3 os=max(orig-nMax,nMin-orig);
    float peak=max(os.r,max(os.g,os.b));

    float mvSelf=length(motionImage.Load(xy(px.x,px.y,bases.zw)).xy);
    float3 outRgb=candidate;
    if(mvSelf<1e-4f) {
        float mvL=length(motionImage.Load(xy(px.x>1u?px.x-2u:0u,px.y,bases.zw)).xy);
        float mvR=length(motionImage.Load(xy(min(px.x+2u,maxP.x),px.y,bases.zw)).xy);
        float mvU=length(motionImage.Load(xy(px.x,px.y>1u?px.y-2u:0u,bases.zw)).xy);
        float mvD=length(motionImage.Load(xy(px.x,min(px.y+2u,maxP.y),bases.zw)).xy);
        float mvNb=max(max(mvL,mvR),max(mvU,mvD));
        float staticBoundary=saturate((mvNb-1e-3f)/3e-3f);
        float strokeProtect=smoothstep(0.08f,0.28f,peak)*saturate(mvNb*250.0f);
        float w=max(staticBoundary,strokeProtect);
        if(w>0.0f) outRgb=lerp(outRgb,orig,w);
        if(edge>0.25f) outRgb=clamp(outRgb,min(orig,nMin),max(orig,nMax));
    }
    return outRgb;
}

float3 apply_colour_limit(float3 P, float3 M, bool clip_sdr) {
    const float3 Pf = max(P, 1.0f / 1024.0f);
    const float3 lr = log2(max(M, 1.0f / 1024.0f)) - log2(Pf);
    const float l = dot(lr, float3(0.212639f, 0.715169f, 0.072192f));
    const float3 c = lr - l;
    if (any(abs(c) > 1.0f)) {
        M = Pf * exp2(l + clamp(c, -1.0f, 1.0f));
    }
    return clip_sdr ? saturate(M) : max(M, 0.0f);
}

[numthreads(16,8,1)]
void NativeRecover(uint3 p : SV_DispatchThreadID) {
    if(any(p.xy>=sizes.zw))return;
    float4 outPx=load_net_output4(rowIndex(p.xy));
    if(fovea.z!=0 || (fovea.w&6u)!=0u) {
        float3 orig=colorImage.Load(xy(p.x,p.y,bases.xy)).rgb;
        if((fovea.w&4u)!=0u) {
            float3 origPos=max(orig,0.0f);
            float3 proxyIn=hybrid_encode(origPos);
            float3 proxyOut=clamp(outPx.rgb,0.0f,0.999999f);
            outPx.rgb=apply_hdr_resolve(origPos,proxyIn,proxyOut);
        }
        if((fovea.w&2u)!=0u) {
            outPx.rgb=apply_hud_fix(p.xy,orig,outPx.rgb);
        }
        if(fovea.z!=0) {
            outPx.rgb=apply_colour_limit(orig,outPx.rgb,(fovea.w&4u)==0u);
        }
    }
    outputImage[p.xy]=outPx;
}

groupshared uint s_cx_idx[16][4];
groupshared float s_cx_w[16][4];
groupshared uint s_cy_idx[16][4];
groupshared float s_cy_w[16][4];
groupshared uint2 s_delta[20][20];
groupshared uint2 s_horiz[20][16];

uint2 pack_half3(float3 v) {
    return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16), f32tof16(v.z));
}
float3 unpack_half3(uint2 p) {
    return float3(f16tof32(p.x&0xffffu), f16tof32(p.x>>16), f16tof32(p.y));
}

[numthreads(16,16,1)]
void RecoverFused(uint3 p : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    uint flat=gtid.y*16+gtid.x;
    uint x0=gid.x*16;
    uint y0=gid.y*16;
    if(flat<64) {
        uint lx=flat>>2;
        uint k=flat&3;
        uint gx=min(x0+lx,sizes.z-1);
        if(k<catAxis.y) {
            uint a=catAxis.x+(gx*catAxis.y+k)*2;
            s_cx_idx[lx][k]=weights[a];
            s_cx_w[lx][k]=asfloat(weights[a+1]);
        } else {
            s_cx_idx[lx][k]=weights[catAxis.x+gx*catAxis.y*2];
            s_cx_w[lx][k]=0.f;
        }
    } else if(flat<128) {
        uint f2=flat-64;
        uint ly=f2>>2;
        uint k=f2&3;
        uint gy=min(y0+ly,sizes.w-1);
        if(k<catAxis.w) {
            uint a=catAxis.z+(gy*catAxis.w+k)*2;
            s_cy_idx[ly][k]=weights[a];
            s_cy_w[ly][k]=asfloat(weights[a+1]);
        } else {
            s_cy_idx[ly][k]=weights[catAxis.z+gy*catAxis.w*2];
            s_cy_w[ly][k]=0.f;
        }
    }
    GroupMemoryBarrierWithGroupSync();

    uint validX=min(16u,sizes.z-x0);
    uint validY=min(16u,sizes.w-y0);
    uint sx_min=s_cx_idx[0][0];
    uint sx_max=s_cx_idx[validX-1][catAxis.y-1];
    uint sy_min=s_cy_idx[0][0];
    uint sy_max=s_cy_idx[validY-1][catAxis.w-1];
    uint dx=sx_max-sx_min+1;
    uint dy=sy_max-sy_min+1;
    bool useSlm=(dx<=20u && dy<=20u);

    if(useSlm) {
        uint totalIn=dx*dy;
        [loop] for(uint t=flat;t<totalIn;t+=256) {
            uint ly=t/dx;
            uint lx=t-ly*dx;
            uint src=rowIndex(uint2(sx_min+lx,sy_min+ly));
            precise float3 d=load_net_output3(src)-load_net_color3(src);
            s_delta[ly][lx]=pack_half3(d);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if(useSlm) {
        uint totalH=dy*validX;
        [loop] for(uint t2=flat;t2<totalH;t2+=256) {
            uint ly=t2/validX;
            uint lx=t2-ly*validX;
            precise float3 acc=0;
            [loop] for(uint k=0;k<catAxis.y;++k) {
                float3 d=unpack_half3(s_delta[ly][s_cx_idx[lx][k]-sx_min]);
                acc=acc+d*s_cx_w[lx][k];
            }
            s_horiz[ly][lx]=pack_half3(acc);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if(p.x<sizes.z && p.y<sizes.w) {
        precise float3 acc=0;
        if(useSlm) {
            [loop] for(uint k=0;k<catAxis.w;++k) {
                float3 h=unpack_half3(s_horiz[s_cy_idx[gtid.y][k]-sy_min][gtid.x]);
                acc=acc+h*s_cy_w[gtid.y][k];
            }
        } else {
            [loop] for(uint ky=0;ky<catAxis.w;++ky) {
                uint ay=catAxis.z+(p.y*catAxis.w+ky)*2;
                uint sy=weights[ay];
                precise float3 hAcc=0;
                [loop] for(uint kx=0;kx<catAxis.y;++kx) {
                    uint ax=catAxis.x+(p.x*catAxis.y+kx)*2;
                    uint src=rowIndex(uint2(weights[ax],sy));
                    precise float3 d=load_net_output3(src)-load_net_color3(src);
                    hAcc=hAcc+half_round(d)*asfloat(weights[ax+1]);
                }
                acc=acc+half_round(hAcc)*asfloat(weights[ay+1]);
            }
        }
        precise float3 original=colorImage.Load(xy(p.x,p.y,bases.xy)).rgb;
        float3 outRgb;
        if((fovea.w&4u)!=0u) {
            float3 origPos=max(original,0.0f);
            float3 proxyIn=hybrid_encode(origPos);
            float3 proxyOut=clamp(proxyIn+acc,0.0f,0.999999f);
            outRgb=apply_hdr_resolve(origPos,proxyIn,proxyOut);
        } else {
            outRgb=saturate(original+acc);
        }
        if((fovea.w&2u)!=0u) outRgb=apply_hud_fix(p.xy,original,outRgb);
        if(fovea.z!=0) outRgb=apply_colour_limit(original,outRgb,(fovea.w&4u)==0u);
        outputImage[p.xy]=float4(outRgb,1.f);
    }
}
