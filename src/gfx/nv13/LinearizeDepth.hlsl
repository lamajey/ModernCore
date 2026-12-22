struct VsToPs {
    float4 pos : SV_Position;
    float4 col0 : COLOR0;
    float4 col1 : COLOR1;
    float4 uv : TEXCOORD0;
};

#include "LinearizeDepth.hlsli"
Texture2D<float> depth : register(t0);
SamplerState pointClamp : register(s0);

[earlydepthstencil]
float main(VsToPs inp) : SV_Target {
    return LinearDepthFromReverseZ(depth.Sample(pointClamp, inp.uv.xy));
}
