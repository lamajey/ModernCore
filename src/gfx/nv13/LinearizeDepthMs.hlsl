
Texture2DMS<float> depth : register(t0);
float NearestDepth(int2 pixel) {
    uint width, height, samples;
    depth.GetDimensions(width, height, samples);
    float nearest = 0;
    [branch] if (samples == 8) {
        [unroll] for (uint s = 0; s < 8; ++s) nearest = max(nearest, depth.Load(pixel, s));
    } else {
        for (uint s = 0; s < samples; ++s) nearest = max(nearest, depth.Load(pixel, s));
    }
    return nearest;
}

cbuffer D3D9ConstF : register(b0) { float4 parameters; };
float main(float4 pos : SV_Position) : SV_Target {
    return parameters.x * parameters.y / (parameters.x + NearestDepth(int2(pos.xy)) * (parameters.y - parameters.x));
}
