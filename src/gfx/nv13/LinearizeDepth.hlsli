cbuffer AoParams : register(b0) { float4 depthParams; };

float LinearDepthFromReverseZ(float reverseZ) {
    // The profile inverts Z before evaluating the denominator and reciprocal.
    float z = 1.0f - reverseZ;
    float denominator = z * -depthParams.w + depthParams.y;
    return depthParams.z * (abs(denominator) > 1e-20f ? rcp(denominator) : 0.0f);
}
