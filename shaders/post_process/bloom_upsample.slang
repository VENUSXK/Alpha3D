#include "platform.slang"
import fullscreen;

struct BloomUpsamplePushData {
    float2 srcTexelSize;
    float filterRadius;
    float scatter;
};

A3_PUSH_CONSTANT ConstantBuffer<BloomUpsamplePushData> g_push;
A3_TEX(0) Sampler2D srcTexture;

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    // Scale 3x3 tent kernel in source-mip texel units so every pyramid level
    // (from Mip 6 to Mip 1) reconstructs smoothly without bilinear blockiness or 3x3 ghosts.
    float x = g_push.srcTexelSize.x * g_push.filterRadius;
    float y = g_push.srcTexelSize.y * g_push.filterRadius;

    // 3x3 tent filter for smooth, artifact-free upsampling
    float3 a = srcTexture.Sample(float2(screenUV.x - x, screenUV.y + y)).rgb;
    float3 b = srcTexture.Sample(float2(screenUV.x,     screenUV.y + y)).rgb;
    float3 c = srcTexture.Sample(float2(screenUV.x + x, screenUV.y + y)).rgb;

    float3 d = srcTexture.Sample(float2(screenUV.x - x, screenUV.y)).rgb;
    float3 e = srcTexture.Sample(float2(screenUV.x,     screenUV.y)).rgb;
    float3 f = srcTexture.Sample(float2(screenUV.x + x, screenUV.y)).rgb;

    float3 g = srcTexture.Sample(float2(screenUV.x - x, screenUV.y - y)).rgb;
    float3 h = srcTexture.Sample(float2(screenUV.x,     screenUV.y - y)).rgb;
    float3 i = srcTexture.Sample(float2(screenUV.x + x, screenUV.y - y)).rgb;

    float3 upsample = e * 4.0;
    upsample += (b + d + f + h) * 2.0;
    upsample += (a + c + g + i);
    upsample *= (1.0 / 16.0);

    float s = clamp(g_push.scatter, 0.0, 0.99);
    return float4(max(upsample, float3(0.0)) * s, 1.0 - s);
}
