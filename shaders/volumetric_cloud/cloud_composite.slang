#include "platform.slang"
import fullscreen;

struct CloudCompositePushData {
    float2 halfSize;
    float2 halfTexelSize;
};

A3_PUSH_CONSTANT ConstantBuffer<CloudCompositePushData> g_push;

A3_TEX(0) Sampler2D cloudHalfTex;
A3_TEX(1) Sampler2D sceneDepthTex;

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float centerDepth = sceneDepthTex.SampleLevel(screenUV, 0.0).r;

    float2 uvScaled = screenUV * g_push.halfSize - 0.5;
    float2 baseTexel = floor(uvScaled);
    float2 f = frac(uvScaled);

    float2 minUV = 0.5 * g_push.halfTexelSize;
    float2 maxUV = 1.0 - 0.5 * g_push.halfTexelSize;

    float2 uv0 = clamp((baseTexel + float2(0.0, 0.0) + 0.5) * g_push.halfTexelSize, minUV, maxUV);
    float2 uv1 = clamp((baseTexel + float2(1.0, 0.0) + 0.5) * g_push.halfTexelSize, minUV, maxUV);
    float2 uv2 = clamp((baseTexel + float2(0.0, 1.0) + 0.5) * g_push.halfTexelSize, minUV, maxUV);
    float2 uv3 = clamp((baseTexel + float2(1.0, 1.0) + 0.5) * g_push.halfTexelSize, minUV, maxUV);

    float d0 = sceneDepthTex.SampleLevel(uv0, 0.0).r;
    float d1 = sceneDepthTex.SampleLevel(uv1, 0.0).r;
    float d2 = sceneDepthTex.SampleLevel(uv2, 0.0).r;
    float d3 = sceneDepthTex.SampleLevel(uv3, 0.0).r;

    // Fast path: pure sky quad (95%+ of visible cloud pixels) -> single hardware bilinear fetch!
    float minD = min(centerDepth, min(min(d0, d1), min(d2, d3)));
    if (minD >= 0.999995) {
        return cloudHalfTex.SampleLevel(screenUV, 0.0);
    }

    // Depth-guided 4-tap bilateral upsample along mountain & foreground object silhouettes
    float invCenter = max(1.0 - centerDepth, 0.0);
    float invD[4] = {
        max(1.0 - d0, 0.0),
        max(1.0 - d1, 0.0),
        max(1.0 - d2, 0.0),
        max(1.0 - d3, 0.0)
    };
    float wBi[4] = {
        (1.0 - f.x) * (1.0 - f.y),
        f.x * (1.0 - f.y),
        (1.0 - f.x) * f.y,
        f.x * f.y
    };
    float2 uvs[4] = { uv0, uv1, uv2, uv3 };

    float4 accum = float4(0.0);
    float weightSum = 0.0;

    for (int i = 0; i < 4; ++i) {
        float denom = max(max(invCenter, invD[i]), 1e-6);
        float relDiff = abs(invD[i] - invCenter) / denom;
        float wDepth = exp(-relDiff * 14.0);
        float w = wBi[i] * wDepth;
        accum += cloudHalfTex.SampleLevel(uvs[i], 0.0) * w;
        weightSum += w;
    }

    if (weightSum > 1e-5) {
        return accum / weightSum;
    }
    return cloudHalfTex.SampleLevel(screenUV, 0.0);
}
