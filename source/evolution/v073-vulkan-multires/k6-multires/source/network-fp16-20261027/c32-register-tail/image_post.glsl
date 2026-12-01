// F21 color and temporal math, called once by the F20 pixel owner.
layout(set=0,binding=6,std430) readonly buffer HistoryGain { float16_t history_gain[]; };
layout(set=0,binding=7,std430) writeonly buffer ImageOutput { vec4 surface4[]; };
#if NR_POST_HISTORY
layout(set=0,binding=8,std430) readonly buffer OldHistory { float old_history[]; };
layout(set=0,binding=9,std430) writeonly buffer NextHistory { vec4 next_history[]; };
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
    uint a=base+uint(mirror(xy.y,int(H)))*W*4u+uint(mirror(xy.x,int(W)))*4u;
    return vec4(image_data[a],image_data[a+1u],image_data[a+2u],image_data[a+3u]);
}
// Production reads history through its old-bank descriptor; direct standard
// reads the history prefix of its own F21 input exactly as before.
#if NR_POST_HISTORY
vec4 history_rgba(uint base,uint W,uint H,ivec2 xy) {
    uint a=base+uint(mirror(xy.y,int(H)))*W*4u+uint(mirror(xy.x,int(W)))*4u;
    return vec4(old_history[a],old_history[a+1u],old_history[a+2u],old_history[a+3u]);
}
#else
#define history_rgba rgba
#endif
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
    uint a=pc.p6.z+(uint(mirror(xy.y,int(H)))*W+uint(mirror(xy.x,int(W))))*2u;
    return vec2(image_data[a]*ctl(13),image_data[a+1u]*ctl(14));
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
    uint history_slot=(uint(pc.p7.y)>>2u)+i; // p7.y is the float4-image base (float index)
#if NR_POST_HISTORY
    next_history[history_slot]=vec4(rgb,blend);
#else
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
    surface4[i]=vec4(rgb,(uint(pc.p7.z)&1u)!=0u?base.a:1.0);
}
