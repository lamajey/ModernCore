struct VsToPs {
    float4 pos : SV_Position;
    float4 col0 : COLOR0;
    float4 col1 : COLOR1;
    float4 uv : TEXCOORD0;
};

cbuffer AoParams : register(b0) { float4 depthParams; };
Texture2D<float> depth : register(t0);
SamplerState pointClamp : register(s0);

[earlydepthstencil]
float main(VsToPs inp) : SV_Target {
    // Preserve the DX9 profile's inversion and reciprocal order for single-sample depth.
    float z = 1.0f - depth.Sample(pointClamp, inp.uv.xy);
    float denominator = z * -depthParams.w + depthParams.y;
    return depthParams.z * (abs(denominator) > 1e-20f ? rcp(denominator) : 0.0f);
}
