#pragma once
// Verbatim Magpie AmdOpticalFlowProvider.cpp shaders; GNU GPL version 3.
// See ../licenses/Magpie-GPL-3.0.txt and ../SOURCE-NOTICES.txt.
constexpr char PREPARE_INPUT_HLSL[] = R"(
Texture2D<float4> Source : register(t0);
RWTexture2D<float4> Target : register(u0);
cbuffer Params : register(b0) { uint2 SourceExtent; uint2 TargetExtent; };
[numthreads(8, 8, 1)]
void Prepare(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= TargetExtent)) return;
    uint2 begin = tid.xy * SourceExtent / TargetExtent;
    uint2 end = max(begin + 1, (tid.xy + 1) * SourceExtent / TargetExtent);
    end = min(end, SourceExtent);
    float4 value = 0;
    uint count = 0;
    for (uint y = begin.y; y < end.y; ++y) {
        for (uint x = begin.x; x < end.x; ++x) {
            value += Source.Load(int3(uint2(x, y), 0));
            ++count;
        }
    }
    Target[tid.xy] = value / max(count, 1);
}
)";

constexpr char DENSIFY_HLSL[] = R"(
Texture2D<int2> SparseFlow : register(t0);
RWTexture2D<float2> DenseMotion : register(u0);
RWTexture2D<float> DenseConfidence : register(u1);
cbuffer Params : register(b0) {
    uint2 SourceExtent;
    uint2 OpticalFlowExtent;
    uint2 SparseExtent;
    float2 VectorScale;
};
int2 LoadFlow(int2 p) {
    p = clamp(p, int2(0, 0), int2(SparseExtent) - 1);
    return SparseFlow.Load(int3(p, 0));
}
[numthreads(8, 8, 1)]
void Densify(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= SourceExtent)) return;
    float2 opticalPixel = (float2(tid.xy) + 0.5) *
        (float2(OpticalFlowExtent) / float2(SourceExtent));
    float2 sparsePos = opticalPixel / 8.0 - 0.5;
    int2 p0 = int2(floor(sparsePos));
    float2 f = frac(sparsePos);
    float2 a = float2(LoadFlow(p0));
    float2 b = float2(LoadFlow(p0 + int2(1, 0)));
    float2 c = float2(LoadFlow(p0 + int2(0, 1)));
    float2 d = float2(LoadFlow(p0 + int2(1, 1)));
    DenseMotion[tid.xy] = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y) *
        VectorScale;
    // FidelityFX OF does not expose a confidence surface. Preserve an honest,
    // conservative baseline; reset/first frames are cleared to zero instead.
    DenseConfidence[tid.xy] = 0.65;
}
)";
