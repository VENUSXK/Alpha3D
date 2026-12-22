#include "platform.slang"
import fullscreen;

struct BloomDownsamplePushData {
    float2 srcTexelSize;
    int mipLevel;
    float bloomThreshold;
    float bloomSoftKnee;
    float bloomMaxBrightness;
    float _pad1;
    float _pad2;
};

A3_PUSH_CONSTANT ConstantBuffer<BloomDownsamplePushData> g_push;
A3_TEX(0) Sampler2D srcTexture;

float3 SoftThreshold(float3 color) {
    color = max(color, float3(0.0));
    float maxBright = g_push.bloomMaxBrightness;
    if (maxBright > 0.0) {
        float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
        if (luma > maxBright) {
            // Preserve chromaticity (warm sunset orange/gold) while capping extreme fireflies
            color *= maxBright / max(luma, 1e-5);
        }
    }
    float brightness = max(max(color.r, color.g), color.b);
    float knee = max(g_push.bloomThreshold * g_push.bloomSoftKnee, 1e-4);
    float soft = clamp(brightness - g_push.bloomThreshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contribution = max(soft, brightness - g_push.bloomThreshold) / max(brightness, 1e-5);
    return color * max(contribution, 0.0);
}

float KarisWeight(float3 c) {
    float luma = dot(max(c, float3(0.0)), float3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + luma * 0.25);
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float x = g_push.srcTexelSize.x;
    float y = g_push.srcTexelSize.y;

    // 13-tap COD: Advanced Warfare downsample pattern
    float3 a = srcTexture.Sample(float2(screenUV.x - 2.0 * x, screenUV.y + 2.0 * y)).rgb;
    float3 b = srcTexture.Sample(float2(screenUV.x,           screenUV.y + 2.0 * y)).rgb;
    float3 c = srcTexture.Sample(float2(screenUV.x + 2.0 * x, screenUV.y + 2.0 * y)).rgb;

    float3 d = srcTexture.Sample(float2(screenUV.x - 2.0 * x, screenUV.y)).rgb;
    float3 e = srcTexture.Sample(float2(screenUV.x,           screenUV.y)).rgb;
    float3 f = srcTexture.Sample(float2(screenUV.x + 2.0 * x, screenUV.y)).rgb;

    float3 g = srcTexture.Sample(float2(screenUV.x - 2.0 * x, screenUV.y - 2.0 * y)).rgb;
    float3 h = srcTexture.Sample(float2(screenUV.x,           screenUV.y - 2.0 * y)).rgb;
    float3 i = srcTexture.Sample(float2(screenUV.x + 2.0 * x, screenUV.y - 2.0 * y)).rgb;

    float3 j = srcTexture.Sample(float2(screenUV.x - x, screenUV.y + y)).rgb;
    float3 k = srcTexture.Sample(float2(screenUV.x + x, screenUV.y + y)).rgb;
    float3 l = srcTexture.Sample(float2(screenUV.x - x, screenUV.y - y)).rgb;
    float3 m = srcTexture.Sample(float2(screenUV.x + x, screenUV.y - y)).rgb;

    float3 result;
    if (g_push.mipLevel == 0) {
        // Apply soft threshold + Karis average on first mip to suppress HDR fireflies
        a = SoftThreshold(a); b = SoftThreshold(b); c = SoftThreshold(c);
        d = SoftThreshold(d); e = SoftThreshold(e); f = SoftThreshold(f);
        g = SoftThreshold(g); h = SoftThreshold(h); i = SoftThreshold(i);
        j = SoftThreshold(j); k = SoftThreshold(k); l = SoftThreshold(l); m = SoftThreshold(m);

        float3 g0 = (a + b + d + e) * 0.25;
        float3 g1 = (b + c + e + f) * 0.25;
        float3 g2 = (d + e + g + h) * 0.25;
        float3 g3 = (e + f + h + i) * 0.25;
        float3 g4 = (j + k + l + m) * 0.25;

        float w0 = KarisWeight(g0) * 0.125;
        float w1 = KarisWeight(g1) * 0.125;
        float w2 = KarisWeight(g2) * 0.125;
        float w3 = KarisWeight(g3) * 0.125;
        float w4 = KarisWeight(g4) * 0.500;

        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-5);
    } else {
        result  = e * 0.125;
        result += (a + c + g + i) * 0.03125;
        result += (b + d + f + h) * 0.0625;
        result += (j + k + l + m) * 0.125;
    }

    return float4(max(result, float3(0.0)), 1.0);
}
