#include "platform.slang"
import fullscreen;

struct TAAPassUBO {
    float4x4 invCurrViewProj;
    float4x4 prevViewProj;
    float4x4 invCurrProjection;
    float4x4 invCurrView;
    float3 prevCameraPos;
    float blendFactor;
    float varianceGamma;
    int historyValid;
    float2 _pad;
};

A3_UBO(1) ConstantBuffer<TAAPassUBO> g_taa;
A3_TEX(0) Sampler2D currentColorTex;
A3_TEX(1) Sampler2D historyColorTex;
A3_TEX(2) Sampler2D sceneDepthTex;

float3 RGBToYCoCg(float3 c) {
    return float3(
         0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
         0.5  * c.r             - 0.5  * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b
    );
}

float3 YCoCgToRGB(float3 c) {
    return float3(
        c.x + c.y - c.z,
        c.x + c.z,
        c.x - c.y - c.z
    );
}

float3 ToneCompress(float3 c) {
    float luma = dot(max(c, float3(0.0)), float3(0.2126, 0.7152, 0.0722));
    return max(c, float3(0.0)) / (1.0 + luma);
}

float3 ToneExpand(float3 c) {
    float luma = dot(max(c, float3(0.0)), float3(0.2126, 0.7152, 0.0722));
    return max(c, float3(0.0)) / max(1.0 - luma, 1e-4);
}

float3 SampleTextureCatmullRom(Sampler2D tex, float2 uv, float2 texSize) {
    float2 samplePos = uv * texSize;
    float2 texPos1 = floor(samplePos - 0.5) + 0.5;
    float2 f = samplePos - texPos1;

    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);

    float2 w12 = w1 + w2;
    float2 offset12 = w2 / max(w12, float2(1e-5));

    float2 texPos0 = (texPos1 - 1.0) / texSize;
    float2 texPos3 = (texPos1 + 2.0) / texSize;
    float2 texPos12 = (texPos1 + offset12) / texSize;

    float3 result = float3(0.0);
    result += tex.Sample(float2(texPos12.x, texPos0.y)).rgb * (w12.x * w0.y);
    result += tex.Sample(float2(texPos0.x, texPos12.y)).rgb * (w0.x * w12.y);
    result += tex.Sample(float2(texPos12.x, texPos12.y)).rgb * (w12.x * w12.y);
    result += tex.Sample(float2(texPos3.x, texPos12.y)).rgb * (w3.x * w12.y);
    result += tex.Sample(float2(texPos12.x, texPos3.y)).rgb * (w12.x * w3.y);

    float totalWeight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(result / max(totalWeight, 1e-5), float3(0.0));
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float3 currentColor = max(currentColorTex.Sample(screenUV).rgb, float3(0.0));
    if (g_taa.historyValid == 0) {
        return float4(currentColor, 1.0);
    }

    uint tw, th;
    currentColorTex.GetDimensions(tw, th);
    float2 texSize = float2(float(tw), float(th));
    float2 invTexSize = 1.0 / texSize;

    // 3x3 closest depth dilation to prevent silhouette ghosting
    float closestDepth = 1.0;
    float2 bestUV = screenUV;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 sampleUV = clamp(screenUV + float2(float(x), float(y)) * invTexSize, float2(0.0), float2(1.0));
            float d = sceneDepthTex.Sample(sampleUV).r;
            if (d < closestDepth) {
                closestDepth = d;
                bestUV = sampleUV;
            }
        }
    }

    // Reconstruct previous-frame UV
    float2 prevUV;
    if (closestDepth < 0.99999) {
        float4 clipPos = float4(bestUV * 2.0 - 1.0, closestDepth, 1.0);
        float4 worldH = mul(g_taa.invCurrViewProj, clipPos);
        float3 worldPos = worldH.xyz / worldH.w;
        float4 prevClip = mul(g_taa.prevViewProj, float4(worldPos, 1.0));
        if (prevClip.w <= 0.0) {
            return float4(currentColor, 1.0);
        }
        float2 prevBestUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
        float2 velocity = bestUV - prevBestUV;
        prevUV = screenUV - velocity;
    } else {
        float4 viewH = mul(g_taa.invCurrProjection, float4(screenUV * 2.0 - 1.0, 0.0, 1.0));
        float3 viewDir = normalize(viewH.xyz / viewH.w);
        float3 worldDir = normalize(mul(g_taa.invCurrView, float4(viewDir, 0.0)).xyz);
        float4 prevClip = mul(g_taa.prevViewProj, float4(g_taa.prevCameraPos + worldDir * 10000.0, 1.0));
        if (prevClip.w <= 0.0) {
            return float4(currentColor, 1.0);
        }
        prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
    }

    if (any(prevUV < float2(0.0)) || any(prevUV > float2(1.0))) {
        return float4(currentColor, 1.0);
    }

    // 3x3 neighborhood variance clipping in Karis-compressed YCoCg space
    float3 m1 = float3(0.0);
    float3 m2 = float3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 sampleUV = clamp(screenUV + float2(float(x), float(y)) * invTexSize, float2(0.0), float2(1.0));
            float3 c = RGBToYCoCg(ToneCompress(currentColorTex.Sample(sampleUV).rgb));
            m1 += c;
            m2 += c * c;
        }
    }
    m1 /= 9.0;
    float3 sigma = sqrt(max(m2 / 9.0 - m1 * m1, float3(0.0)));
    float3 boxMin = m1 - g_taa.varianceGamma * sigma;
    float3 boxMax = m1 + g_taa.varianceGamma * sigma;

    float3 historyRGB = SampleTextureCatmullRom(historyColorTex, prevUV, texSize);
    float3 historyYCoCg = clamp(RGBToYCoCg(ToneCompress(historyRGB)), boxMin, boxMax);
    float3 currentYCoCg = RGBToYCoCg(ToneCompress(currentColor));

    float3 resolvedYCoCg = lerp(historyYCoCg, currentYCoCg, clamp(g_taa.blendFactor, 0.005, 1.0));
    float3 resolvedRGB = ToneExpand(max(YCoCgToRGB(resolvedYCoCg), float3(0.0)));

    return float4(resolvedRGB, 1.0);
}
