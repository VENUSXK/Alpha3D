#include "platform.slang"
import fullscreen;

struct CloudShadowPassUBO {
    float4x4 model;
    float4x4 inverseModel;
    float4 stratusProfile;
    float4 stratocumulusProfile;
    float4 cumulusProfile;
    float3 windDirection;
    float densityScale;
    float extinction;
    float cloudOpacity;
    float cloudTopOffset;
    float anvilBias;
    float cloudCoverageBlend;
    float coverageBlendAmplitude;
    float coverageBlendSpeed;
    float lowFreqNoiseScale;
    float cloudMapScale;
    float windSpeed;
    float noiseSpeed;
    float time;
    int animateCoverageBlend;
    int useLowFreqNoise;
    int useHeightProfile;
    int useBaseReduction;
};

struct CloudShadowPushData {
    float4x4 invCloudShadowViewProjection;
};

A3_UBO(1) ConstantBuffer<CloudShadowPassUBO> g_cloud;
A3_PUSH_CONSTANT ConstantBuffer<CloudShadowPushData> g_push;

A3_TEX(0) Sampler3D lowFreqNoiseTex;
A3_TEX(2) Sampler2D cloudMapTex;
A3_TEX(3) Sampler2D heightTex;

static const float EPSILON = 0.0001;
static const int CLOUD_SHADOW_STEPS = 12;

float remap(float value, float inMin, float inMax, float outMin, float outMax) {
    return outMin + (value - inMin) * (outMax - outMin) / (inMax - inMin);
}

float sampleCloudHeight(float height, float cloudType) {
    float type = saturate(cloudType);
    float4 heightProfile = type < 0.5 ? lerp(g_cloud.stratusProfile, g_cloud.stratocumulusProfile, type * 2.0)
        : lerp(g_cloud.stratocumulusProfile, g_cloud.cumulusProfile, (type - 0.5) * 2.0);
    float bottom = saturate(remap(height, heightProfile.x, heightProfile.y, 0.0, 1.0));
    float top = saturate(remap(height, heightProfile.z, heightProfile.w, 1.0, 0.0));
    return bottom * top;
}

float sampleCheapCloudDensity(
    float3 localPos,
    float3 topShearDir,
    float3 windVelocityOffset,
    float3 noiseVelocityOffset,
    float animatedCoverageBlend
) {
    float3 uvw = localPos + 0.5;
    if (any(uvw < float3(0.0)) || any(uvw > float3(1.0))) return 0.0;

    float3 worldPos = mul(g_cloud.model, float4(localPos, 1.0)).xyz;
    float3 shearedWorldPos = worldPos + uvw.y * topShearDir;
    float3 cloudMapWorldPos = shearedWorldPos + windVelocityOffset;
    float4 cloudMap = cloudMapTex.Sample(cloudMapWorldPos.xz / g_cloud.cloudMapScale + 0.5);

    float anvilAmount = saturate(remap(uvw.y, 0.7, 0.8, 0.0, 1.0) + g_cloud.anvilBias);
    float anvilExponent = lerp(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(lerp(cloudMap.r, 1.0, animatedCoverageBlend), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (g_cloud.useHeightProfile != 0) cloud *= sampleCloudHeight(uvw.y, lerp(cloudMap.b, 1.0, animatedCoverageBlend));
    if (cloud <= 0.0) return 0.0;
    if (g_cloud.useBaseReduction != 0) cloud *= heightTex.Sample(float2(0.5, 1.0 - uvw.y)).a;
    if (cloud <= 0.0) return 0.0;

    if (g_cloud.useLowFreqNoise != 0) {
        float3 noiseWorldPos = shearedWorldPos + noiseVelocityOffset;
        float4 lowFrequencyNoises = lowFreqNoiseTex.SampleLevel(noiseWorldPos / g_cloud.lowFreqNoiseScale, 0.0);
        float3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = saturate(puffRGB.r * 1.25);
        float lowFrequencyFBM = saturate(dot(float3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), float3(0.5, 0.25, 0.25)));
        float lowFrequencyShape = clamp(remap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(remap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    return max(baseCloudWithCoverage * cloudCoverage, 0.0);
}

float2 calculateVolumeIntersection(float3 rayOrigin, float3 rayDirection) {
    float3 safeDir = float3(
        abs(rayDirection.x) < 1e-7 ? (rayDirection.x < 0.0 ? -1e-7 : 1e-7) : rayDirection.x,
        abs(rayDirection.y) < 1e-7 ? (rayDirection.y < 0.0 ? -1e-7 : 1e-7) : rayDirection.y,
        abs(rayDirection.z) < 1e-7 ? (rayDirection.z < 0.0 ? -1e-7 : 1e-7) : rayDirection.z
    );
    float3 t0 = (-0.5 - rayOrigin) / safeDir;
    float3 t1 = ( 0.5 - rayOrigin) / safeDir;
    float3 nearValues = min(t0, t1);
    float3 farValues = max(t0, t1);
    return float2(max(max(nearValues.x, nearValues.y), nearValues.z), min(min(farValues.x, farValues.y), farValues.z));
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 ndc = input.screenUV * 2.0 - 1.0;
    float4 nearWorldH = mul(g_push.invCloudShadowViewProjection, float4(ndc, 0.0, 1.0));
    float4 farWorldH  = mul(g_push.invCloudShadowViewProjection, float4(ndc, 1.0, 1.0));
    float3 rayOriginWorld = nearWorldH.xyz / nearWorldH.w;
    float3 rayEndWorld    = farWorldH.xyz / farWorldH.w;

    float3 rayVecWorld = rayEndWorld - rayOriginWorld;
    float rayTotalLength = length(rayVecWorld);
    if (rayTotalLength <= EPSILON) {
        return float4(1.0, 0.0, 0.0, 1.0);
    }
    float3 rayDirWorld = rayVecWorld / rayTotalLength;

    float3 rayOriginLocal = mul(g_cloud.inverseModel, float4(rayOriginWorld, 1.0)).xyz;
    float3 rayDirLocal    = mul(g_cloud.inverseModel, float4(rayDirWorld, 0.0)).xyz;

    float2 hit = calculateVolumeIntersection(rayOriginLocal, rayDirLocal);
    float t0 = max(hit.x, 0.0);
    float t1 = min(hit.y, rayTotalLength);
    if (t1 <= t0) {
        return float4(1.0, 0.0, 0.0, 1.0);
    }

    float3 normalizedWind = length(g_cloud.windDirection) > EPSILON ? normalize(g_cloud.windDirection) : float3(1.0, 0.0, 0.0);
    float3 topShearDir = normalizedWind * g_cloud.cloudTopOffset;
    float3 windDriftDir = normalizedWind + float3(0.0, 0.1, 0.0);
    float3 windVelocityOffset = windDriftDir * (g_cloud.time * g_cloud.windSpeed);
    float3 noiseVelocityOffset = windDriftDir * (g_cloud.time * g_cloud.noiseSpeed);

    float animatedCoverageBlend = g_cloud.cloudCoverageBlend;
    if (g_cloud.animateCoverageBlend != 0) {
        float maxAmplitude = min(g_cloud.cloudCoverageBlend, 1.0 - g_cloud.cloudCoverageBlend);
        animatedCoverageBlend += sin(g_cloud.time * g_cloud.coverageBlendSpeed) * min(g_cloud.coverageBlendAmplitude, maxAmplitude);
    }

    float stepSize = (t1 - t0) / float(CLOUD_SHADOW_STEPS);
    float frontT = rayTotalLength;
    float backT = 0.0;
    float opticalDepth = 0.0;
    float effectiveExtinction = g_cloud.extinction * g_cloud.densityScale * clamp(g_cloud.cloudOpacity, 0.0, 1.0);

    for (int i = 0; i < CLOUD_SHADOW_STEPS; ++i) {
        float t = t0 + (float(i) + 0.5) * stepSize;
        float3 pos = rayOriginLocal + rayDirLocal * t;
        float density = sampleCheapCloudDensity(pos, topShearDir, windVelocityOffset, noiseVelocityOffset, animatedCoverageBlend);
        if (density > 0.001) {
            frontT = min(frontT, t);
            backT = max(backT, t + stepSize);
            opticalDepth += effectiveExtinction * density * stepSize;
        }
    }

    if (opticalDepth <= 0.0001) {
        return float4(1.0, 0.0, 0.0, 1.0);
    }

    float frontDepth = clamp(frontT / rayTotalLength, 0.0, 1.0);
    float thickness = max(backT - frontT, stepSize);
    float meanExtinction = opticalDepth / thickness;
    return float4(frontDepth, meanExtinction, opticalDepth, 1.0);
}
