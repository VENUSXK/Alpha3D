#include "platform.slang"
import fullscreen;

struct GTAOPassUBO {
    float4x4 invProjection;
    float4x4 projection;
    float2 fullResolution;
    float aoRadius;
    float aoStrength;
    float3 viewSunDir;
    float contactShadowLength;
    float contactShadowThickness;
    int enableGTAO;
    int enableContactShadows;
    int frameIndex;
};

A3_UBO(1) ConstantBuffer<GTAOPassUBO> g_gtao;
A3_TEX(0) Sampler2D sceneDepthTex;

static const float PI = 3.14159265359;
static const float HALF_PI = 1.57079632679;
static const int GTAO_SLICES = 2;
static const int GTAO_STEPS = 4;
static const int CONTACT_SHADOW_STEPS = 12;

float2 SnapToDepthTexelCenter(float2 uv, float2 invFullRes) {
    float2 texel = floor(clamp(uv, float2(0.0), float2(1.0 - 1e-6)) * g_gtao.fullResolution);
    return (texel + 0.5) * invFullRes;
}

float3 ReconstructViewPos(float2 snappedUV, out float depthOut) {
    depthOut = sceneDepthTex.SampleLevel(snappedUV, 0.0).r;
    float4 ndc = float4(snappedUV * 2.0 - 1.0, depthOut, 1.0);
    float4 viewH = mul(g_gtao.invProjection, ndc);
    return viewH.xyz / max(viewH.w, 1e-6);
}

float3 ReconstructViewNormal(float2 centerUV, float3 centerPos, float2 invFullRes) {
    float dDummy;
    float3 leftPos  = ReconstructViewPos(SnapToDepthTexelCenter(centerUV - float2(invFullRes.x, 0.0), invFullRes), dDummy);
    float3 rightPos = ReconstructViewPos(SnapToDepthTexelCenter(centerUV + float2(invFullRes.x, 0.0), invFullRes), dDummy);
    float3 downPos  = ReconstructViewPos(SnapToDepthTexelCenter(centerUV - float2(0.0, invFullRes.y), invFullRes), dDummy);
    float3 upPos    = ReconstructViewPos(SnapToDepthTexelCenter(centerUV + float2(0.0, invFullRes.y), invFullRes), dDummy);

    float3 dLeft  = centerPos - leftPos;
    float3 dRight = rightPos - centerPos;
    float3 dx = (dot(dLeft, dLeft) < dot(dRight, dRight)) ? dLeft : dRight;

    float3 dDown = centerPos - downPos;
    float3 dUp   = upPos - centerPos;
    float3 dy = (dot(dDown, dDown) < dot(dUp, dUp)) ? dDown : dUp;

    float3 n = cross(dx, dy);
    float len2 = dot(n, n);
    if (len2 < 1e-12) return float3(0.0, 0.0, 1.0);
    n *= rsqrt(len2);
    if (dot(n, -centerPos) < 0.0) n = -n;
    return n;
}

float IntegrateArc(float h1, float h2, float n) {
    float cosN = cos(n);
    float sinN = sin(n);
    float a = -cos(2.0 * h1 - n) + cosN + 2.0 * h1 * sinN;
    float b = -cos(2.0 * h2 - n) + cosN + 2.0 * h2 * sinN;
    return 0.25 * (a + b);
}

float ComputeContactShadow(float3 viewPos, float3 viewNormal, float viewDist, float2 invFullRes, float stepJitter) {
    if (g_gtao.enableContactShadows == 0 || g_gtao.contactShadowLength <= 0.001 || viewDist > 60.0) return 1.0;
    if (dot(viewNormal, g_gtao.viewSunDir) <= 0.02) return 1.0;

    float distFade = 1.0 - smoothstep(45.0, 60.0, viewDist);
    float rayLen = g_gtao.contactShadowLength * lerp(1.0, 2.5, clamp(viewDist / 40.0, 0.0, 1.0));
    float stepLen = rayLen / float(CONTACT_SHADOW_STEPS);
    float depthBias = max(viewDist * 0.0018, 0.005);
    float thickness = max(g_gtao.contactShadowThickness * lerp(1.0, 2.0, clamp(viewDist / 40.0, 0.0, 1.0)), depthBias * 3.0);

    float3 rayStart = viewPos + viewNormal * (depthBias * 0.6);
    float occlusion = 0.0;

    for (int i = 0; i < CONTACT_SHADOW_STEPS; ++i) {
        float t = (float(i) + 0.25 + 0.75 * stepJitter) * stepLen;
        float3 sampleViewPos = rayStart + g_gtao.viewSunDir * t;
        float4 clip = mul(g_gtao.projection, float4(sampleViewPos, 1.0));
        if (clip.w <= 0.0) break;
        float2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (any(uv < float2(0.0)) || any(uv > float2(1.0))) break;

        float2 snappedUV = SnapToDepthTexelCenter(uv, invFullRes);
        float sampleDepth = 1.0;
        float3 surfViewPos = ReconstructViewPos(snappedUV, sampleDepth);
        if (sampleDepth >= 0.99999) continue;

        float rayDepth = -sampleViewPos.z;
        float surfDepth = -surfViewPos.z;
        float delta = rayDepth - surfDepth;

        if (delta > depthBias && delta < thickness) {
            float endFade = 1.0 - smoothstep(rayLen * 0.7, rayLen, t);
            float thickFade = 1.0 - smoothstep(thickness * 0.6, thickness, delta);
            occlusion = max(occlusion, endFade * thickFade);
            if (occlusion >= 0.99) break;
        }
    }

    return 1.0 - occlusion * distFade;
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float2 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float2 fragCoord = input.svPosition.xy;
    float2 invFullRes = 1.0 / max(g_gtao.fullResolution, float2(1.0));
    float2 centerUV = SnapToDepthTexelCenter(screenUV, invFullRes);
    float centerDepth = 1.0;
    float3 viewPos = ReconstructViewPos(centerUV, centerDepth);
    if (centerDepth >= 0.99999) {
        return float2(1.0, 1.0);
    }

    float viewDist = max(-viewPos.z, 0.05);
    float3 viewDir = normalize(-viewPos);
    float3 viewNormal = ReconstructViewNormal(centerUV, viewPos, invFullRes);

    // Spatiotemporal IGN + Golden Ratio rotation for TAA accumulation
    float ign = frac(52.9829189 * frac(dot(fragCoord.xy, float2(0.06711056, 0.00583715))));
    float temporalOffset = float(g_gtao.frameIndex % 64) * 0.61803399;
    float angleNoise = frac(ign + temporalOffset);
    float stepNoise = frac(52.9829189 * frac(dot(fragCoord.yx, float2(0.06711056, 0.00583715))) + temporalOffset);

    float contactShadow = ComputeContactShadow(viewPos, viewNormal, viewDist, invFullRes, stepNoise);

    float projScale = 0.5 * g_gtao.projection[1][1] * g_gtao.fullResolution.y;
    float rawRadiusPixels = (g_gtao.aoRadius * projScale) / viewDist;
    if (g_gtao.enableGTAO == 0 || rawRadiusPixels < 1.5) {
        return float2(1.0, contactShadow);
    }
    float radiusPixels = clamp(rawRadiusPixels, 2.0, 96.0);

    float falloffStart = g_gtao.aoRadius * 0.65;
    float falloffRange = max(g_gtao.aoRadius - falloffStart, 1e-4);
    float invFalloffRange = 1.0 / falloffRange;
    float invRadius = 1.0 / max(g_gtao.aoRadius, 1e-4);

    float visibility = 0.0;
    float weightSum = 0.0;
    for (int slice = 0; slice < GTAO_SLICES; ++slice) {
        float phi = (float(slice) + angleNoise) * (PI / float(GTAO_SLICES));
        float2 omega = float2(cos(phi), sin(phi));
        float3 directionVec = float3(omega.x, omega.y, 0.0);

        float3 orthoDir = directionVec - dot(directionVec, viewDir) * viewDir;
        float3 axisVec = normalize(cross(orthoDir, viewDir));
        float3 projectedNormal = viewNormal - axisVec * dot(viewNormal, axisVec);
        float projectedNormalLen = length(projectedNormal);
        if (projectedNormalLen < 1e-5) {
            continue;
        }

        float signNorm = sign(dot(orthoDir, projectedNormal));
        float cosNorm = clamp(dot(projectedNormal, viewDir) / projectedNormalLen, -1.0, 1.0);
        float n = signNorm * acos(cosNorm);

        float lowHorizonCos0 = cos(n + HALF_PI);
        float lowHorizonCos1 = cos(n - HALF_PI);
        float maxCos0 = lowHorizonCos0;
        float maxCos1 = lowHorizonCos1;

        for (int stepIdx = 0; stepIdx < GTAO_STEPS; ++stepIdx) {
            float s = (float(stepIdx) + stepNoise) / float(GTAO_STEPS);
            s = s * s;
            float2 sampleOffsetUV = omega * max(s * radiusPixels, 1.0) * invFullRes;

            float2 rawUV0 = centerUV + sampleOffsetUV;
            if (!any(rawUV0 < float2(0.0)) && !any(rawUV0 > float2(1.0))) {
                float2 uv0 = SnapToDepthTexelCenter(rawUV0, invFullRes);
                float d0 = 1.0;
                float3 samplePos0 = ReconstructViewPos(uv0, d0);
                if (d0 < 0.99999) {
                    float3 diff0 = samplePos0 - viewPos;
                    float dist0 = length(diff0);
                    if (dist0 > 1e-4 && dot(viewNormal, diff0) > 0.015 * dist0) {
                        float horizonCos = dot(diff0, viewDir) / dist0;
                        float falloff = clamp((g_gtao.aoRadius - dist0) * invFalloffRange, 0.0, 1.0);
                        float thickness = clamp(1.0 - max(dist0 * invRadius - 1.0, 0.0), 0.0, 1.0);
                        maxCos0 = max(maxCos0, lerp(lowHorizonCos0, horizonCos, falloff * thickness));
                    }
                }
            }

            float2 rawUV1 = centerUV - sampleOffsetUV;
            if (!any(rawUV1 < float2(0.0)) && !any(rawUV1 > float2(1.0))) {
                float2 uv1 = SnapToDepthTexelCenter(rawUV1, invFullRes);
                float d1 = 1.0;
                float3 samplePos1 = ReconstructViewPos(uv1, d1);
                if (d1 < 0.99999) {
                    float3 diff1 = samplePos1 - viewPos;
                    float dist1 = length(diff1);
                    if (dist1 > 1e-4 && dot(viewNormal, diff1) > 0.015 * dist1) {
                        float horizonCos = dot(diff1, viewDir) / dist1;
                        float falloff = clamp((g_gtao.aoRadius - dist1) * invFalloffRange, 0.0, 1.0);
                        float thickness = clamp(1.0 - max(dist1 * invRadius - 1.0, 0.0), 0.0, 1.0);
                        maxCos1 = max(maxCos1, lerp(lowHorizonCos1, horizonCos, falloff * thickness));
                    }
                }
            }
        }

        float h1 = -acos(clamp(maxCos1, -1.0, 1.0));
        float h2 =  acos(clamp(maxCos0, -1.0, 1.0));
        h1 = n + max(h1 - n, -HALF_PI);
        h2 = n + min(h2 - n,  HALF_PI);

        float unoccludedArc = max(IntegrateArc(n - HALF_PI, n + HALF_PI, n), 1e-4);
        visibility += projectedNormalLen * clamp(IntegrateArc(h1, h2, n) / unoccludedArc, 0.0, 1.0);
        weightSum += projectedNormalLen;
    }

    visibility = (weightSum > 1e-5) ? clamp(visibility / weightSum, 0.0, 1.0) : 1.0;
    return float2(pow(visibility, max(g_gtao.aoStrength, 0.0)), contactShadow);
}
