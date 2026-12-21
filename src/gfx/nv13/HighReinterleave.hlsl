cbuffer AoParams : register(b0) { float4 c[16]; };
Texture2D<float> linearDepth : register(t0);

Texture2D<float> coarse : register(t1);
float2 main(float4 pos : SV_Position) : SV_Target {
    uint2 pixel = uint2(pos.xy);
    uint2 atlas = (pixel & 3) * uint2(c[5].xy) + (pixel >> 2);
    return float2(linearDepth.Load(int3(pixel, 0)) * c[7].y, coarse.Load(int3(atlas, 0)));
}
