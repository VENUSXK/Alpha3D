#include "platform.slang"
import fullscreen;

struct TonemapPushData {
    float bloomIntensity;
    float exposure;
    float gamma;
    int toneMappingMode; // 0 = Reinhard, 1 = ACES Filmic
    int enableBloom;
    int _pad0;
    int _pad1;
    int _pad2;
};

A3_PUSH_CONSTANT ConstantBuffer<TonemapPushData> g_push;
A3_TEX(0) Sampler2D hdrSceneTexture;
A3_TEX(1) Sampler2D bloomTexture;

float3 ACESFilm(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float3 hdrColor = max(hdrSceneTexture.Sample(input.screenUV).rgb, float3(0.0));
    if (g_push.enableBloom != 0 && g_push.bloomIntensity > 0.0) {
        float3 bloomColor = max(bloomTexture.Sample(input.screenUV).rgb, float3(0.0));
        hdrColor += bloomColor * g_push.bloomIntensity;
    }
    float3 color = hdrColor * exp2(g_push.exposure);
    if (g_push.toneMappingMode == 1) {
        color = ACESFilm(color * 0.6);
    } else {
        color = color / (color + float3(1.0));
    }
    color = pow(max(color, float3(0.0)), float3(1.0 / max(g_push.gamma, 0.0001)));
    return float4(color, 1.0);
}
