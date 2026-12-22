#include "platform.slang"
import fullscreen;

struct GTAOBlurPushData {
    float4x4 invProjection;
    float2 blurDirection; // (1/w, 0) for horizontal, (0, 1/h) for vertical
    float2 _pad;
};

A3_PUSH_CONSTANT ConstantBuffer<GTAOBlurPushData> g_push;
A3_TEX(0) Sampler2D aoInputTex;
A3_TEX(1) Sampler2D sceneDepthTex;

float LinearViewDepth(float2 uv) {
    float d = sceneDepthTex.SampleLevel(uv, 0.0).r;
    if (d >= 0.99999) return 1e6;
    float4 ndc = float4(uv * 2.0 - 1.0, d, 1.0);
    float4 viewH = mul(g_push.invProjection, ndc);
    return -viewH.z / max(viewH.w, 1e-6);
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float2 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float2 centerSample = aoInputTex.SampleLevel(screenUV, 0.0).rg;
    float centerDepth = LinearViewDepth(screenUV);
    if (centerDepth >= 5e5) {
        return float2(1.0, 1.0);
    }

    const float spatialWeights[3] = { 0.40, 0.24, 0.06 };
    float depthThreshold = max(centerDepth * 0.04, 0.08);
    float invDepthThreshold = 1.0 / depthThreshold;

    float aoSum = centerSample.r * spatialWeights[0];
    float weightSum = spatialWeights[0];

    for (int i = 1; i <= 2; ++i) {
        float2 offset = g_push.blurDirection * float(i);

        float2 uvPos = clamp(screenUV + offset, float2(0.0), float2(1.0));
        float dPos = LinearViewDepth(uvPos);
        float wPos = spatialWeights[i] * exp(-abs(dPos - centerDepth) * invDepthThreshold);
        aoSum += aoInputTex.SampleLevel(uvPos, 0.0).r * wPos;
        weightSum += wPos;

        float2 uvNeg = clamp(screenUV - offset, float2(0.0), float2(1.0));
        float dNeg = LinearViewDepth(uvNeg);
        float wNeg = spatialWeights[i] * exp(-abs(dNeg - centerDepth) * invDepthThreshold);
        aoSum += aoInputTex.SampleLevel(uvNeg, 0.0).r * wNeg;
        weightSum += wNeg;
    }

    return float2(clamp(aoSum / max(weightSum, 1e-5), 0.0, 1.0), centerSample.g);
}
