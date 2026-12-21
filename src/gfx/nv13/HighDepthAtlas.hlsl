cbuffer AoParams : register(b0) { float4 c[16]; };
Texture2D<float> linearDepth : register(t0);

float main(float4 pos : SV_Position) : SV_Target {
    uint2 tile = uint2(c[5].xy);
    uint2 pixel = uint2(pos.xy);
    uint2 phase = uint2(pos.xy * c[5].zw);
    uint2 src = 4 * (pixel - phase * tile) + phase;
    return linearDepth.Load(int3(min(src, uint2(c[1].xy) - 1), 0));
}
