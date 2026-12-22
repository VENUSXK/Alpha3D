#include "platform.slang"
import fullscreen;
import cloud_shadow_sampling;

static const int MAX_SPOT_LIGHTS = 3;
static const float PI = 3.14159265359;
static const int GOD_RAY_STEPS = 32;
static const int SPOT_BEAM_STEPS = 24;

struct GodRaysSpotGPU {
    float4x4 shadowViewProjection;
    float4 positionAndRange;      // xyz = position, w = range
    float4 rightAndIntensity;     // xyz = right,    w = intensity * 250.0
    float4 upAndBeamStrength;     // xyz = up,       w = beamStrength
    float4 directionAndPad;       // xyz = direction
    float4 barnTanAndPad;         // xyz = (tanX, tanY, barnSoftness)
    float4 sizeAndPad;            // xy  = (width, height)
    float4 colorAndPad;           // xyz = color
};

struct GodRaysPassUBO {
    float4x4 invProjection;
    float4x4 invView;
    float4x4 terrainShadowViewProjection;
    CloudShadowCSMParams cloudShadow;
    GodRaysSpotGPU spots[MAX_SPOT_LIGHTS];
    float3 cameraPos;
    float lightIntensity;
    float3 lightDirection;
    float godRayDensity;
    float3 lightColor;
    float godRayAnisotropy;
    float godRayMaxDistance;
    float godRayHeightFalloff;
    float cloudBottomY;
    int frameIndex;
    int enableSunGodRays;
    int hasSceneDepth;
    int useTerrainVolumeShadow;
    int spotLightCount;
    int useSpotShadows;
    int _pad0;
    int _pad1;
    int _pad2;
};

A3_UBO(1) ConstantBuffer<GodRaysPassUBO> g_rays;

A3_TEX(0) Sampler2D sceneDepthTex;
A3_TEX(1) Sampler2DArray cloudShadowMap;
A3_TEX(2) Sampler2DShadow terrainShadowMap;
A3_TEX(3) Sampler2DArray spotShadowMap;

float henyeyGreenstein(float g, float mu) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * mu, 1e-4), 1.5));
}

float3 GetViewDir(float2 uv) {
    float2 ndc = uv * 2.0 - 1.0;
    float4 viewPos = mul(g_rays.invProjection, float4(ndc, 0.0, 1.0));
    float3 viewDir = normalize(viewPos.xyz / viewPos.w);
    return normalize(mul(g_rays.invView, float4(viewDir, 0.0)).xyz);
}

float SampleSpotVolumeShadow(int index, float3 worldPos) {
    if (g_rays.useSpotShadows == 0) return 1.0;
    float4 sp = mul(g_rays.spots[index].shadowViewProjection, float4(worldPos, 1.0));
    if (sp.w <= 0.0) return 0.0;
    float3 spNdc = sp.xyz / sp.w;
    float3 sc = float3(spNdc.xy * 0.5 + 0.5, spNdc.z);
    if (any(sc.xy < float2(0.0)) || any(sc.xy > float2(1.0))) return 0.0;
    if (sc.z <= 0.0 || sc.z >= 1.0) return 0.0;
    float mapDepth = spotShadowMap.Sample(float3(sc.xy, float(index))).r;
    return (sc.z - 0.0005 <= mapDepth) ? 1.0 : 0.0;
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    float2 fragCoordXY = input.svPosition.xy;
    float3 worldRayDir = GetViewDir(screenUV);
    float3 sunDir = normalize(g_rays.lightDirection);

    float sceneDist = max(g_rays.godRayMaxDistance, 1.0);
    if (g_rays.hasSceneDepth != 0) {
        float depth = sceneDepthTex.Sample(screenUV).r;
        if (depth < 0.99999) {
            float4 clipPos = float4(screenUV * 2.0 - 1.0, depth, 1.0);
            float4 viewPos = mul(g_rays.invProjection, clipPos);
            float3 viewP = viewPos.xyz / viewPos.w;
            sceneDist = min(sceneDist, length(viewP));
        }
    }

    float ign = frac(52.9829189 * frac(dot(fragCoordXY, float2(0.06711056, 0.00583715))));
    float jitter = frac(ign + float(g_rays.frameIndex % 64) * 0.61803399);

    float3 inScatter = float3(0.0);
    float transmittance = 1.0;
    float heightFalloff = max(g_rays.godRayHeightFalloff, 1.0);

    // 1) Sun + Cloud volumetric god rays
    if (g_rays.enableSunGodRays != 0 && g_rays.godRayDensity > 0.0) {
        float minDist = 0.0;
        float maxDist = sceneDist;
        if (g_rays.cameraPos.y < g_rays.cloudBottomY) {
            if (worldRayDir.y > 0.001) {
                maxDist = min(maxDist, (g_rays.cloudBottomY - g_rays.cameraPos.y) / worldRayDir.y);
            }
        } else {
            if (worldRayDir.y < -0.001) {
                minDist = (g_rays.cloudBottomY - g_rays.cameraPos.y) / worldRayDir.y;
            } else {
                maxDist = 0.0;
            }
        }

        float marchLen = maxDist - minDist;
        if (marchLen > 1.0) {
            float mu = clamp(dot(worldRayDir, sunDir), -1.0, 1.0);
            float phase = henyeyGreenstein(clamp(g_rays.godRayAnisotropy, 0.0, 0.95), mu);
            float invSteps = 1.0 / float(GOD_RAY_STEPS);

            for (int i = 0; i < GOD_RAY_STEPS; ++i) {
                float u0 = (float(i) + jitter) * invSteps;
                float u1 = min((float(i + 1) + jitter) * invSteps, 1.0);
                if (u0 >= 1.0) break;

                float t0 = minDist + marchLen * (0.4 * u0 + 0.6 * u0 * u0);
                float t1 = minDist + marchLen * (0.4 * u1 + 0.6 * u1 * u1);
                float dt = t1 - t0;
                if (dt <= 0.01) continue;

                float tMid = 0.5 * (t0 + t1);
                float3 worldPos = g_rays.cameraPos + worldRayDir * tMid;

                float belowCloudFade = smoothstep(g_rays.cloudBottomY, g_rays.cloudBottomY - 150.0, worldPos.y);
                float fogDensity = g_rays.godRayDensity * exp(-max(worldPos.y, 0.0) / heightFalloff) * belowCloudFade;
                if (fogDensity <= 1e-7) continue;

                float visibility = SampleCloudShadow(g_rays.cloudShadow, cloudShadowMap, worldPos);
                if (g_rays.useTerrainVolumeShadow != 0) {
                    float4 sp = mul(g_rays.terrainShadowViewProjection, float4(worldPos, 1.0));
                    float3 terrainNdc = sp.xyz / sp.w;
                    float3 sc = float3(terrainNdc.xy * 0.5 + 0.5, terrainNdc.z);
                    if (!any(sc < float3(0.0)) && !any(sc > float3(1.0))) {
                        visibility *= terrainShadowMap.SampleCmp(sc.xy, sc.z - 0.0001);
                    }
                }

                float sigmaE = fogDensity;
                float sigmaS = fogDensity;
                float3 S = g_rays.lightColor * (g_rays.lightIntensity * phase * visibility * sigmaS);
                float stepT = exp(-sigmaE * dt);
                float3 Sint = (S - S * stepT) / max(sigmaE, 1e-7);

                inScatter += transmittance * Sint;
                transmittance *= stepT;
                if (transmittance < 0.01) break;
            }
        }
    }

    // 2) Near-field volumetric spotlight cones (flood lights)
    int activeSpots = min(g_rays.spotLightCount, MAX_SPOT_LIGHTS);
    if (activeSpots > 0) {
        float spotMaxDist = min(sceneDist, 260.0);
        if (spotMaxDist > 0.5) {
            float invSpotSteps = 1.0 / float(SPOT_BEAM_STEPS);
            float baseFog = max(g_rays.godRayDensity, 0.00004) * 3.5;

            for (int i = 0; i < SPOT_BEAM_STEPS; ++i) {
                float u0 = (float(i) + jitter) * invSpotSteps;
                float u1 = min((float(i + 1) + jitter) * invSpotSteps, 1.0);
                if (u0 >= 1.0) break;

                float t0 = spotMaxDist * (0.35 * u0 + 0.65 * u0 * u0);
                float t1 = spotMaxDist * (0.35 * u1 + 0.65 * u1 * u1);
                float dt = t1 - t0;
                if (dt <= 0.01) continue;

                float tMid = 0.5 * (t0 + t1);
                float3 worldPos = g_rays.cameraPos + worldRayDir * tMid;

                for (int s = 0; s < MAX_SPOT_LIGHTS; ++s) {
                    if (s >= activeSpots) break;
                    GodRaysSpotGPU spot = g_rays.spots[s];
                    float spotIntensity = spot.rightAndIntensity.w;
                    float beamStrength = spot.upAndBeamStrength.w;
                    if (spotIntensity <= 0.0 || beamStrength <= 0.0) continue;

                    float3 spotPos = spot.positionAndRange.xyz;
                    float3 toLight = spotPos - worldPos;
                    float dist2 = dot(toLight, toLight);
                    float dist = sqrt(max(dist2, 1e-5));
                    float range = max(spot.positionAndRange.w, 1.0);
                    if (dist >= range) continue;

                    float3 localOffset = worldPos - spotPos;
                    float z = dot(localOffset, spot.directionAndPad.xyz);
                    if (z <= 0.01) continue;

                    float3 barn = spot.barnTanAndPad.xyz;
                    float halfW = spot.sizeAndPad.x * 0.5 + z * barn.x;
                    float halfH = spot.sizeAndPad.y * 0.5 + z * barn.y;
                    float lx = abs(dot(localOffset, spot.rightAndIntensity.xyz));
                    float ly = abs(dot(localOffset, spot.upAndBeamStrength.xyz));
                    float softX = max(halfW * barn.z, 0.05);
                    float softY = max(halfH * barn.z, 0.05);
                    float spotFactor = (1.0 - smoothstep(halfW - softX, halfW, lx))
                                     * (1.0 - smoothstep(halfH - softY, halfH, ly));
                    if (spotFactor <= 0.0) continue;

                    float3 lightDir = toLight / dist;
                    float ratio = dist / range;
                    float ratio2 = ratio * ratio;
                    float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
                    window *= window;

                    float shadow = SampleSpotVolumeShadow(s, worldPos);
                    if (shadow <= 0.001) continue;

                    float muSpot = clamp(dot(worldRayDir, lightDir), -1.0, 1.0);
                    float phaseSpot = lerp(1.0 / (4.0 * PI), henyeyGreenstein(0.6, muSpot), 0.7);
                    float attenuation = (window * spotFactor) / (dist2 + 2.0);
                    float3 beamLight = spot.colorAndPad.xyz * (spotIntensity * beamStrength * attenuation * shadow * phaseSpot);
                    inScatter += beamLight * baseFog * dt;
                }
            }
        }
    }

    return float4(inScatter, transmittance);
}
