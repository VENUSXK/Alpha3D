module surface_shadow;

public static const int SURFACE_SHADOW_CASCADES = 4;
static const int PCSS_NUM_SAMPLES = 16;

static const float2 PCSS_POISSON_DISK[PCSS_NUM_SAMPLES] = {
    // First 4 entries span all 4 outer quadrants for fast early-out probing
    float2(-0.94201624, -0.39906216), float2( 0.94558609, -0.76890725),
    float2( 0.97484398,  0.75648379), float2(-0.81409955,  0.91437590),
    // Next 2 entries span opposite inner quadrants for solid-umbra early-out
    float2(-0.26496911, -0.41893023), float2( 0.34495938,  0.29387760),
    // Remaining 10 stratified Poisson samples for penumbra estimation & PCF
    float2(-0.09418410, -0.92938870), float2(-0.91588581,  0.45771432),
    float2(-0.81544232, -0.87912464), float2(-0.38277543,  0.27676845),
    float2( 0.44323325, -0.97511554), float2( 0.53742981, -0.47373420),
    float2( 0.79197514,  0.19090188), float2(-0.24188840,  0.99706507),
    float2( 0.19984126,  0.78641367), float2( 0.14383161, -0.14100790)
};

public struct SurfaceShadowParams {
    public float4x4 viewProjections[SURFACE_SHADOW_CASCADES];
    public float4 splits;
    public float4 texelSizes;
    public float4 depthRanges;
    public int useSurfaceShadow;
    public int usePCSS;
    public float pcssLightSize;
    public int frameIndex;
};

public struct AnalyticCloudShadowParams {
    public float4x4 volumeInverseModel;
    public float4 stratusProfile;
    public float4 stratocumulusProfile;
    public float4 cumulusProfile;
    public float3 sunDir;
    public float shadowStrength;
    public float3 windDirection;
    public float groundShadowScale;
    public float groundShadowThreshold;
    public float groundShadowMin;
    public float volumeCenterY;
    public float volumeHeight;
    public float effectiveExtinction;
    public float topOffset;
    public float anvilBias;
    public float coverageBlend;
    public float coverageBlendAmplitude;
    public float coverageBlendSpeed;
    public float lowFreqNoiseScale;
    public float cloudMapScale;
    public float windSpeed;
    public float noiseSpeed;
    public float time;
    public int enabled;
    public int animateCoverageBlend;
    public int useLowFreqNoise;
    public int useHeightProfile;
    public int useBaseReduction;
};

float CloudShadowRemap(float value, float inMin, float inMax, float outMin, float outMax) {
    return outMin + (value - inMin) * (outMax - outMin) / (inMax - inMin);
}

float SampleAnalyticCloudHeight(AnalyticCloudShadowParams cp, float height, float cloudType) {
    float type = clamp(cloudType, 0.0, 1.0);
    float4 heightProfile = type < 0.5 ? lerp(cp.stratusProfile, cp.stratocumulusProfile, type * 2.0)
        : lerp(cp.stratocumulusProfile, cp.cumulusProfile, (type - 0.5) * 2.0);
    float bottom = clamp(CloudShadowRemap(height, heightProfile.x, heightProfile.y, 0.0, 1.0), 0.0, 1.0);
    float top = clamp(CloudShadowRemap(height, heightProfile.z, heightProfile.w, 1.0, 0.0), 0.0, 1.0);
    return bottom * top;
}

float SampleAnalyticCloudDensityAt(
    AnalyticCloudShadowParams cp,
    Sampler3D cloudLowFreqNoiseTex,
    Sampler2D cloudMapTex,
    Sampler2D cloudHeightTex,
    float3 worldPos,
    float uvwY,
    float3 normalizedWind,
    float animatedCoverage
) {
    float3 localPos = mul(cp.volumeInverseModel, float4(worldPos, 1.0)).xyz;
    if (abs(localPos.x) > 0.5 || abs(localPos.z) > 0.5) return 0.0;

    float3 windDrift = normalizedWind + float3(0.0, 0.1, 0.0);
    float3 shearedWorldPos = worldPos + uvwY * normalizedWind * cp.topOffset;
    float3 cloudMapWorldPos = shearedWorldPos + windDrift * (cp.time * cp.windSpeed);
    float4 cloudMap = cloudMapTex.Sample(cloudMapWorldPos.xz / cp.cloudMapScale + 0.5);

    float anvilAmount = clamp(CloudShadowRemap(uvwY, 0.7, 0.8, 0.0, 1.0) + cp.anvilBias, 0.0, 1.0);
    float anvilExponent = lerp(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(lerp(cloudMap.r, 1.0, animatedCoverage), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (cp.useHeightProfile != 0) cloud *= SampleAnalyticCloudHeight(cp, uvwY, lerp(cloudMap.b, 1.0, animatedCoverage));
    if (cloud <= 0.0) return 0.0;
    if (cp.useBaseReduction != 0) cloud *= cloudHeightTex.Sample(float2(0.5, 1.0 - uvwY)).a;
    if (cloud <= 0.0) return 0.0;

    if (cp.useLowFreqNoise != 0) {
        float3 noiseWorldPos = shearedWorldPos + windDrift * (cp.time * cp.noiseSpeed);
        float4 lowFrequencyNoises = cloudLowFreqNoiseTex.SampleLevel(noiseWorldPos / cp.lowFreqNoiseScale, 0.0);
        float3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = clamp(puffRGB.r * 1.25, 0.0, 1.0);
        float lowFrequencyFBM = clamp(dot(float3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), float3(0.5, 0.25, 0.25)), 0.0, 1.0);
        float lowFrequencyShape = clamp(CloudShadowRemap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(CloudShadowRemap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    return max(baseCloudWithCoverage * cloudCoverage, 0.0);
}

public float EvaluateAnalyticCloudShadow(
    AnalyticCloudShadowParams cp,
    Sampler3D cloudLowFreqNoiseTex,
    Sampler2D cloudMapTex,
    Sampler2D cloudHeightTex,
    float3 worldPosition
) {
    if (cp.enabled == 0 || cp.shadowStrength <= 0.0 || cp.sunDir.y <= 0.03) return 1.0;

    float cloudBottomY = cp.volumeCenterY - cp.volumeHeight * 0.5;
    float cloudTopY = cp.volumeCenterY + cp.volumeHeight * 0.5;
    if (worldPosition.y >= cloudTopY) return 1.0;

    float3 normalizedWind = length(cp.windDirection) > 0.0001 ? normalize(cp.windDirection) : float3(1.0, 0.0, 0.0);
    float animatedCoverage = cp.coverageBlend;
    if (cp.animateCoverageBlend != 0) {
        float maxAmplitude = min(cp.coverageBlend, 1.0 - cp.coverageBlend);
        animatedCoverage += sin(cp.time * cp.coverageBlendSpeed) * min(cp.coverageBlendAmplitude, maxAmplitude);
    }

    const float sampleHeights[2] = { 0.25, 0.55 };
    float slantThickness = min(cp.volumeHeight / cp.sunDir.y, cp.volumeHeight * 3.0);
    float segmentLen = slantThickness * 0.5 * max(cp.groundShadowScale, 0.0);
    float opticalDepth = 0.0;

    float effectiveThreshold = cp.groundShadowThreshold * (1.0 - animatedCoverage);

    for (int i = 0; i < 2; ++i) {
        float h = sampleHeights[i];
        float targetY = lerp(cloudBottomY, cloudTopY, h);
        if (targetY <= worldPosition.y) continue;
        float tHit = (targetY - worldPosition.y) / cp.sunDir.y;
        float3 cloudWorldPos = worldPosition + cp.sunDir * tHit;
        float density = SampleAnalyticCloudDensityAt(cp, cloudLowFreqNoiseTex, cloudMapTex, cloudHeightTex, cloudWorldPos, h, normalizedWind, animatedCoverage);
        density = max(density - effectiveThreshold, 0.0);
        opticalDepth += cp.effectiveExtinction * density * segmentLen;
    }

    float minLight = clamp(cp.groundShadowMin, 0.0, 1.0);
    float transmittance = max(exp(-opticalDepth), minLight);
    transmittance = lerp(transmittance, minLight, animatedCoverage * animatedCoverage);
    return lerp(1.0, transmittance, cp.shadowStrength);
}

float2 RotatePoissonDisk(float2 disk, float c, float s) {
    return float2(c * disk.x + s * disk.y, -s * disk.x + c * disk.y);
}

float SampleShadowCascadePCF(Sampler2DArray surfaceShadowMap, int cascade, float3 shadowCoords, float depthBias, float2 texelSize) {
    float sum = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float2 offset = float2(float(x), float(y)) * texelSize;
            float mapDepth = surfaceShadowMap.Sample(float3(shadowCoords.xy + offset, float(cascade))).r;
            sum += (shadowCoords.z - depthBias <= mapDepth) ? 1.0 : 0.0;
        }
    }
    return sum / 9.0;
}

float SampleShadowCascadePCSS(
    SurfaceShadowParams sp,
    Sampler2DArray surfaceShadowMap,
    float2 fragCoordXY,
    int cascade,
    float3 shadowCoords,
    float depthBias,
    float2 texelSize,
    float mapSize
) {
    float cascadeWorldWidth = max(sp.texelSizes[cascade] * mapSize, 1.0);
    float lightSize = max(sp.pcssLightSize, 0.001);

    float searchRadiusUV = clamp((lightSize * 18.0) / cascadeWorldWidth, texelSize.x * 2.0, texelSize.x * 24.0);
    float ign = frac(52.9829189 * frac(dot(fragCoordXY, float2(0.06711056, 0.00583715))));
    float angle = frac(ign + float(sp.frameIndex % 64) * 0.61803399) * 6.2831853;
    float s = sin(angle);
    float c = cos(angle);

    float blockerSum = 0.0;
    int blockerCount = 0;
    float receiverDepth = shadowCoords.z - depthBias;

    // 4 outer-quadrant taps + center tap early-out: skips 85% of shadow fetches in fully lit regions
    float centerDepth = surfaceShadowMap.SampleLevel(float3(shadowCoords.xy, float(cascade)), 0.0).r;
    bool centerBlocked = (centerDepth < receiverDepth);
    for (int i = 0; i < 4; ++i) {
        float2 offset = RotatePoissonDisk(PCSS_POISSON_DISK[i], c, s) * searchRadiusUV;
        float sampleDepth = surfaceShadowMap.SampleLevel(float3(shadowCoords.xy + offset, float(cascade)), 0.0).r;
        if (sampleDepth < receiverDepth) {
            blockerSum += sampleDepth;
            blockerCount++;
        }
    }
    if (blockerCount == 0 && !centerBlocked) return 1.0;

    int startIdx = 4;
    if (blockerCount == 4 && centerBlocked) {
        for (int i = 4; i < 6; ++i) {
            float2 offset = RotatePoissonDisk(PCSS_POISSON_DISK[i], c, s) * searchRadiusUV;
            float sampleDepth = surfaceShadowMap.SampleLevel(float3(shadowCoords.xy + offset, float(cascade)), 0.0).r;
            if (sampleDepth < receiverDepth) {
                blockerSum += sampleDepth;
                blockerCount++;
            }
        }
        if (blockerCount == 6) {
            float avgProbeDepth = (blockerSum + centerDepth) / 7.0;
            float probeDistWorld = max(receiverDepth - avgProbeDepth, 0.0) * sp.depthRanges[cascade];
            float probeFilterUV = clamp((probeDistWorld * lightSize) / cascadeWorldWidth, texelSize.x * 0.75, texelSize.x * 28.0);
            if (probeFilterUV <= searchRadiusUV) return 0.0;
        }
        startIdx = 6;
    }

    for (int i = startIdx; i < PCSS_NUM_SAMPLES; ++i) {
        float2 offset = RotatePoissonDisk(PCSS_POISSON_DISK[i], c, s) * searchRadiusUV;
        float sampleDepth = surfaceShadowMap.SampleLevel(float3(shadowCoords.xy + offset, float(cascade)), 0.0).r;
        if (sampleDepth < receiverDepth) {
            blockerSum += sampleDepth;
            blockerCount++;
        }
    }

    if (blockerCount == 0) return 1.0;

    float avgBlockerDepth = blockerSum / float(blockerCount);
    float blockerDistWorld = max(receiverDepth - avgBlockerDepth, 0.0) * sp.depthRanges[cascade];
    float penumbraWorld = blockerDistWorld * lightSize;
    float filterRadiusUV = clamp(penumbraWorld / cascadeWorldWidth, texelSize.x * 0.75, texelSize.x * 28.0);

    float sum = 0.0;
    for (int i = 0; i < PCSS_NUM_SAMPLES; ++i) {
        float2 offset = RotatePoissonDisk(PCSS_POISSON_DISK[i], c, s) * filterRadiusUV;
        float sampleDepth = surfaceShadowMap.Sample(float3(shadowCoords.xy + offset, float(cascade))).r;
        sum += (receiverDepth <= sampleDepth) ? 1.0 : 0.0;
    }
    return sum / float(PCSS_NUM_SAMPLES);
}

float SampleShadowCascade(
    SurfaceShadowParams sp,
    Sampler2DArray surfaceShadowMap,
    float2 fragCoordXY,
    int cascade,
    float3 worldPosition,
    float3 normal,
    float3 lightDir
) {
    float NdotL = clamp(dot(normal, lightDir), 0.0, 1.0);
    float normalOffset = sp.texelSizes[cascade] * lerp(1.5, 0.35, NdotL);
    float3 biasedWorldPos = worldPosition + normal * normalOffset;

    float4 shadowPosition = mul(sp.viewProjections[cascade], float4(biasedWorldPos, 1.0));
    float3 shadowNdc = shadowPosition.xyz / shadowPosition.w;
    float3 shadowCoordinates = float3(shadowNdc.xy * 0.5 + 0.5, shadowNdc.z);
    if (any(shadowCoordinates.xy < float2(0.0)) || any(shadowCoordinates.xy > float2(1.0))) return 1.0;
    if (shadowCoordinates.z <= 0.0 || shadowCoordinates.z >= 1.0) return 1.0;

    float worldBias = max(sp.texelSizes[cascade] * (1.25 * (1.0 - NdotL) + 0.25), 0.02);
    float depthBias = worldBias / max(sp.depthRanges[cascade], 1.0);
    uint mw = 1, mh = 1, ml = 1;
    surfaceShadowMap.GetDimensions(mw, mh, ml);
    float2 texelSize = 1.0 / float2(float(mw), float(mh));

    if (sp.usePCSS != 0 && cascade <= 1) {
        return SampleShadowCascadePCSS(sp, surfaceShadowMap, fragCoordXY, cascade, shadowCoordinates, depthBias, texelSize, float(mw));
    }
    return SampleShadowCascadePCF(surfaceShadowMap, cascade, shadowCoordinates, depthBias, texelSize);
}

public float EvaluateSurfaceShadow(
    SurfaceShadowParams sp,
    AnalyticCloudShadowParams cp,
    Sampler2DArray surfaceShadowMap,
    Sampler3D cloudLowFreqNoiseTex,
    Sampler2D cloudMapTex,
    Sampler2D cloudHeightTex,
    float2 fragCoordXY,
    float3 worldPosition,
    float3 normal,
    float3 lightDir,
    float3 cameraPos
) {
    float visibility = 1.0;
    if (sp.useSurfaceShadow != 0) {
        // Select the finest cascade whose light-space projection strictly contains worldPosition.
        // Cascades 0..2 cover near/mid camera frusta; Cascade 3 covers the entire world-space terrain.
        int cascade = -1;
        float edgeCoord = 0.0;
        for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
            float4 spClip = mul(sp.viewProjections[c], float4(worldPosition, 1.0));
            float3 spNdc = spClip.xyz / spClip.w;
            float maxXY = max(abs(spNdc.x), abs(spNdc.y));
            float limit = (c < SURFACE_SHADOW_CASCADES - 1) ? 0.96 : 1.0;
            if (maxXY <= limit && spNdc.z > 0.0 && spNdc.z < 1.0) {
                cascade = c;
                edgeCoord = maxXY / limit;
                break;
            }
        }

        if (cascade >= 0) {
            visibility = SampleShadowCascade(sp, surfaceShadowMap, fragCoordXY, cascade, worldPosition, normal, lightDir);

            // Smoothly blend outer 15% margin of cascades 0..2 into the next coarser cascade (no far cutoff on cascade 3)
            if (cascade < SURFACE_SHADOW_CASCADES - 1 && edgeCoord > 0.85) {
                float blendFactor = clamp((edgeCoord - 0.85) / 0.15, 0.0, 1.0);
                float nextShadow = SampleShadowCascade(sp, surfaceShadowMap, fragCoordXY, cascade + 1, worldPosition, normal, lightDir);
                visibility = lerp(visibility, nextShadow, blendFactor);
            }
        }
    }
    visibility *= EvaluateAnalyticCloudShadow(cp, cloudLowFreqNoiseTex, cloudMapTex, cloudHeightTex, worldPosition);
    return visibility;
}
