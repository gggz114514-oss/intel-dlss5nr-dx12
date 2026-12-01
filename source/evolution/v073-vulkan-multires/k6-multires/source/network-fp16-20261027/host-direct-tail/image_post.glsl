// F21 color and temporal math, called once by the F20 pixel owner.
layout(set=0,binding=6,std430) readonly buffer HistoryGain { float16_t history_gain[]; };
layout(set=0,binding=10) uniform sampler2D color_image;
layout(set=0,binding=11) uniform sampler2D motion_image;
#if NR_IMAGE_HALF
layout(set=0,binding=12,rgba16f) uniform writeonly image2D output_image;
#else
layout(set=0,binding=12,rgba32f) uniform writeonly image2D output_image;
#endif
#if NR_POST_HISTORY
layout(set=0,binding=8) uniform sampler2D old_history_image;
layout(set=0,binding=9,rgba32f) uniform writeonly image2D next_history_image;
#endif

// SSBO image interface: RGBA float32 in raster order. Source/motion/depth
// use texel-centre nearest sampling; history uses the recovered five linear taps.
float ctl(uint i) { return image_data[pc.p6.x+i]; }
int mirror(int i,int size) {
    int period=2*size;
    int j=i%period;
    if(j<0)j+=period;
    return j<size?j:period-1-j;
}
vec4 rgba(uint base,uint W,uint H,ivec2 xy) {
    return texelFetch(color_image,ivec2(mirror(xy.x,int(W)),mirror(xy.y,int(H)))+ivec2(floatBitsToUint(image_data[20]),floatBitsToUint(image_data[21])),0);
}
// Production reads history through its old-bank descriptor; direct standard
// reads the history prefix of its own F21 input exactly as before.
#if NR_POST_HISTORY
vec3 hist_linear(vec2 pos) {
    return textureLod(old_history_image,pos/vec2(ctl(9),ctl(10)),0.0).rgb;
}
#else
#define history_rgba rgba
vec3 hist_linear(vec2 pos) {
    uint W=uint(ctl(9)),H=uint(ctl(10));
    vec2 q=pos-0.5,fr=fract(q);
    ivec2 ij=ivec2(floor(q));
    ivec2 hi=ivec2(int(W)-1,int(H)-1);
    vec3 a=history_rgba(pc.p6.y,W,H,clamp(ij,ivec2(0),hi)).rgb;
    vec3 b=history_rgba(pc.p6.y,W,H,clamp(ij+ivec2(1,0),ivec2(0),hi)).rgb;
    vec3 c=history_rgba(pc.p6.y,W,H,clamp(ij+ivec2(0,1),ivec2(0),hi)).rgb;
    vec3 e=history_rgba(pc.p6.y,W,H,clamp(ij+ivec2(1),ivec2(0),hi)).rgb;
    return mix(mix(a,b,fr.x),mix(c,e,fr.x),fr.y);
}
#endif
vec3 history5(vec2 pos) {
    vec2 lo=vec2(0.5),hi=vec2(ctl(9),ctl(10))-0.5;
    vec2 c=floor(pos-0.5)+0.5,t=clamp(pos-c,vec2(0),vec2(1));
    vec2 t2=t*t,t3=t2*t;
    vec2 w0=(t+t3)*(-0.5)+t2;
    vec2 w1=1.5*t3-2.5*t2+1.0,w3=0.5*(t3-t2),w2=1.0-w0-w1-w3,wc=w1+w2;
    vec2 p0=clamp(c-1.0,lo,hi),pm=clamp(c+w2/wc,lo,hi),p2=clamp(c+2.0,lo,hi);
    float kl=w0.x*wc.y,ku=w0.y*wc.x,kc=wc.x*wc.y,kd=w3.y*wc.x,kr=w3.x*wc.y;
    return (kl*hist_linear(vec2(p0.x,pm.y))+ku*hist_linear(vec2(pm.x,p0.y))
        +kc*hist_linear(pm)+kd*hist_linear(vec2(pm.x,p2.y))+kr*hist_linear(vec2(p2.x,pm.y)))
        /(kl+ku+kc+kd+kr);
}
vec2 motion_uv(vec2 uv) {
    uint W=pc.p5.x,H=pc.p5.y;
    vec2 q=(uv*vec2(ctl(15),ctl(16))+vec2(ctl(17),ctl(18)))*vec2(W,H);
    ivec2 xy=ivec2(floor(q));
    vec2 m=texelFetch(motion_image,ivec2(mirror(xy.x,int(W)),mirror(xy.y,int(H)))+ivec2(floatBitsToUint(image_data[22]),floatBitsToUint(image_data[23])),0).xy;
    return vec2(m.x*ctl(13),m.y*ctl(14));
}

uint half_rne(float x) {
    uint b=floatBitsToUint(x),sign=(b>>16)&0x8000u,e=(b>>23)&255u,m=b&0x7fffffu;
    if(e==255u)return sign|0x7c00u|(m!=0u?0x200u:0u);
    if(e<102u)return sign;
    if(e<113u) {
        uint v=m|0x800000u,s=126u-e,q=v>>s,r=v&((1u<<s)-1u),tie=1u<<(s-1u);
        return sign|(q+uint(r>tie||(r==tie&&(q&1u)!=0u)));
    }
    if(e>142u)return sign|0x7c00u;
    uint rounded=m+0xfffu+((m>>13)&1u);
    return sign|(((e-112u)<<10)+(rounded>>13));
}

void image_post(uint px,uint py,vec4 residual) {
    uint i=py*pc.p5.z+px;
    vec4 base=rgba(pc.p6.w,pc.p5.x,pc.p5.y,ivec2(px,py));
    vec3 rgb=clamp(base.rgb+residual.rgb*0.25,vec3(0),vec3(1));
    float blend=0.0;
    if(ctl(8)!=0.0) {
        vec2 uv=(vec2(px,py)+0.5)/vec2(pc.p5.xy);
        vec3 hist=history5((uv+motion_uv(uv))*vec2(ctl(9),ctl(10)));
        float history_param=ctl(19)*float(history_gain[pc.p7.w]);
        blend=clamp(1.0/(1.0+exp(-residual.w))*clamp(history_param,0.0,1.0),0.0,1.0);
        rgb=mix(rgb,hist,blend);
    }
    // N02-F21: the record is complete here (rgb + blend); write it as one 16B fragment.
#if NR_POST_HISTORY
    imageStore(next_history_image,ivec2(px,py),vec4(rgb,blend));
#else
    uint history_slot=(uint(pc.p7.y)>>2u)+i; // p7.y is the float4-image base (float index)
    surface4[history_slot]=vec4(rgb,blend);
#endif
    rgb=clamp(fma(vec3(min(ctl(7),1.0)),rgb-base.rgb,base.rgb),vec3(0),vec3(1));
    if(ctl(7)>1.0) {
        vec3 luma=vec3(0.2126,0.7152,0.0722);
        float ratio=(dot(rgb,luma)+1.0/512.0)/(dot(base.rgb,luma)+1.0/512.0);
        float amp=clamp(pow(max(ratio,1e-6),ctl(7)),0.5,2.0);
        rgb=clamp(rgb*(amp/max(ratio,1e-6)),vec3(0),vec3(1));
    }
    // N02-F21: same for the final record; one store, values unchanged.
    vec4 c=vec4(rgb,(uint(pc.p7.z)&1u)!=0u?base.a:1.0);
#if NR_IMAGE_HALF
    c=vec4(unpackHalf2x16(half_rne(c.x)|(half_rne(c.y)<<16)),
           unpackHalf2x16(half_rne(c.z)|(half_rne(c.w)<<16)));
#endif
    imageStore(output_image,ivec2(px,py)+ivec2(floatBitsToUint(image_data[26]),floatBitsToUint(image_data[27])),c);
}
