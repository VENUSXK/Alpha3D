#ifndef FRAME_INDEX_UNIFORM
#define FRAME_INDEX_UNIFORM
uniform int frameIndex;
#endif

const int SURFACE_SHADOW_CASCADES = 4;
uniform bool useSurfaceShadow;
uniform bool usePCSS;
uniform float pcssLightSize;
uniform mat4 surfaceShadowViewProjections[SURFACE_SHADOW_CASCADES];
uniform float surfaceShadowSplits[SURFACE_SHADOW_CASCADES];
uniform float surfaceShadowTexelSizes[SURFACE_SHADOW_CASCADES];
uniform float surfaceShadowDepthRanges[SURFACE_SHADOW_CASCADES];
uniform sampler2DArray surfaceShadowMap;

const int PCSS_NUM_SAMPLES = 16;
const vec2 PCSS_POISSON_DISK[PCSS_NUM_SAMPLES] = vec2[PCSS_NUM_SAMPLES](
    vec2(-0.94201624, -0.39906216), vec2( 0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870), vec2( 0.34495938,  0.29387760),
    vec2(-0.91588581,  0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543,  0.27676845), vec2( 0.97484398,  0.75648379),
    vec2( 0.44323325, -0.97511554), vec2( 0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023), vec2( 0.79197514,  0.19090188),
    vec2(-0.24188840,  0.99706507), vec2(-0.81409955,  0.91437590),
    vec2( 0.19984126,  0.78641367), vec2( 0.14383161, -0.14100790)
);

// Analytic pixel-sharp cloud shadow projection onto ground/objects
uniform bool useAnalyticCloudShadow;
uniform float cloudShadowStrength;
uniform float cloudGroundShadowScale;
uniform float cloudGroundShadowThreshold;
uniform float cloudGroundShadowMin;
uniform vec3 cloudShadowSunDir;
uniform mat4 cloudVolumeInverseModel;
uniform float cloudVolumeCenterY;
uniform float cloudVolumeHeight;
uniform float cloudEffectiveExtinction;
uniform float cloudTopOffset;
uniform float cloudAnvilBias;
uniform float cloudCoverageBlend;
uniform bool cloudAnimateCoverageBlend;
uniform float cloudCoverageBlendAmplitude;
uniform float cloudCoverageBlendSpeed;
uniform bool cloudUseLowFreqNoise;
uniform bool cloudUseHeightProfile;
uniform bool cloudUseBaseReduction;
uniform vec4 cloudStratusProfile;
uniform vec4 cloudStratocumulusProfile;
uniform vec4 cloudCumulusProfile;
uniform float cloudLowFreqNoiseScale;
uniform float cloudMapScale;
uniform vec3 cloudWindDirection;
uniform float cloudWindSpeed;
uniform float cloudNoiseSpeed;
uniform float cloudTime;

uniform sampler3D cloudLowFreqNoiseTex;
uniform sampler2D cloudMapTex;
uniform sampler2D cloudHeightTex;

float CloudShadowRemap(float value, float inMin, float inMax, float outMin, float outMax) {
    return outMin + (value - inMin) * (outMax - outMin) / (inMax - inMin);
}

float SampleAnalyticCloudHeight(float height, float cloudType) {
    float type = clamp(cloudType, 0.0, 1.0);
    vec4 heightProfile = type < 0.5 ? mix(cloudStratusProfile, cloudStratocumulusProfile, type * 2.0)
        : mix(cloudStratocumulusProfile, cloudCumulusProfile, (type - 0.5) * 2.0);
    float bottom = clamp(CloudShadowRemap(height, heightProfile.x, heightProfile.y, 0.0, 1.0), 0.0, 1.0);
    float top = clamp(CloudShadowRemap(height, heightProfile.z, heightProfile.w, 1.0, 0.0), 0.0, 1.0);
    return bottom * top;
}

float SampleAnalyticCloudDensityAt(vec3 worldPos, float uvwY, vec3 normalizedWind, float animatedCoverage) {
    vec3 localPos = (cloudVolumeInverseModel * vec4(worldPos, 1.0)).xyz;
    if (abs(localPos.x) > 0.5 || abs(localPos.z) > 0.5) return 0.0;

    vec3 windDrift = normalizedWind + vec3(0.0, 0.1, 0.0);
    vec3 shearedWorldPos = worldPos + uvwY * normalizedWind * cloudTopOffset;
    vec3 cloudMapWorldPos = shearedWorldPos + windDrift * (cloudTime * cloudWindSpeed);
    vec4 cloudMap = texture(cloudMapTex, cloudMapWorldPos.xz / cloudMapScale + 0.5);

    float anvilAmount = clamp(CloudShadowRemap(uvwY, 0.7, 0.8, 0.0, 1.0) + cloudAnvilBias, 0.0, 1.0);
    float anvilExponent = mix(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(mix(cloudMap.r, 1.0, animatedCoverage), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (cloudUseHeightProfile) cloud *= SampleAnalyticCloudHeight(uvwY, mix(cloudMap.b, 1.0, animatedCoverage));
    if (cloud <= 0.0) return 0.0;
    if (cloudUseBaseReduction) cloud *= texture(cloudHeightTex, vec2(0.5, 1.0 - uvwY)).a;
    if (cloud <= 0.0) return 0.0;

    if (cloudUseLowFreqNoise) {
        vec3 noiseWorldPos = shearedWorldPos + windDrift * (cloudTime * cloudNoiseSpeed);
        vec4 lowFrequencyNoises = textureLod(cloudLowFreqNoiseTex, noiseWorldPos / cloudLowFreqNoiseScale, 0.0).rgba;
        vec3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = clamp(puffRGB.r * 1.25, 0.0, 1.0);
        float lowFrequencyFBM = clamp(dot(vec3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), vec3(0.5, 0.25, 0.25)), 0.0, 1.0);
        float lowFrequencyShape = clamp(CloudShadowRemap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(CloudShadowRemap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    return max(baseCloudWithCoverage * cloudCoverage, 0.0);
}

float EvaluateAnalyticCloudShadow(vec3 worldPosition) {
    if (!useAnalyticCloudShadow || cloudShadowStrength <= 0.0 || cloudShadowSunDir.y <= 0.03) return 1.0;

    float cloudBottomY = cloudVolumeCenterY - cloudVolumeHeight * 0.5;
    float cloudTopY = cloudVolumeCenterY + cloudVolumeHeight * 0.5;
    if (worldPosition.y >= cloudTopY) return 1.0;

    vec3 normalizedWind = length(cloudWindDirection) > 0.0001 ? normalize(cloudWindDirection) : vec3(1.0, 0.0, 0.0);
    float animatedCoverage = cloudCoverageBlend;
    if (cloudAnimateCoverageBlend) {
        float maxAmplitude = min(cloudCoverageBlend, 1.0 - cloudCoverageBlend);
        animatedCoverage += sin(cloudTime * cloudCoverageBlendSpeed) * min(cloudCoverageBlendAmplitude, maxAmplitude);
    }

    // 2-slice projection along sunDir onto the cloud layer (pixel-sharp, no shadow map texel limit)
    const float sampleHeights[2] = float[2](0.25, 0.55);
    float slantThickness = min(cloudVolumeHeight / cloudShadowSunDir.y, cloudVolumeHeight * 3.0);
    float segmentLen = slantThickness * 0.5 * max(cloudGroundShadowScale, 0.0);
    float opticalDepth = 0.0;

    float effectiveThreshold = cloudGroundShadowThreshold * (1.0 - animatedCoverage);

    for (int i = 0; i < 2; ++i) {
        float h = sampleHeights[i];
        float targetY = mix(cloudBottomY, cloudTopY, h);
        if (targetY <= worldPosition.y) continue;
        float tHit = (targetY - worldPosition.y) / cloudShadowSunDir.y;
        vec3 cloudWorldPos = worldPosition + cloudShadowSunDir * tHit;
        float density = SampleAnalyticCloudDensityAt(cloudWorldPos, h, normalizedWind, animatedCoverage);
        density = max(density - effectiveThreshold, 0.0);
        opticalDepth += cloudEffectiveExtinction * density * segmentLen;
    }

    float minLight = clamp(cloudGroundShadowMin, 0.0, 1.0);
    float transmittance = max(exp(-opticalDepth), minLight);
    transmittance = mix(transmittance, minLight, animatedCoverage * animatedCoverage);
    return mix(1.0, transmittance, cloudShadowStrength);
}

mat2 ShadowRotationMatrix(vec2 fragCoord) {
    float ign = fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
    float angle = fract(ign + float(frameIndex % 64) * 0.61803399) * 6.2831853;
    float s = sin(angle);
    float c = cos(angle);
    return mat2(c, -s, s, c);
}

float SampleShadowCascadePCF(int cascade, vec3 shadowCoords, float depthBias, vec2 texelSize) {
    float sum = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            vec2 offset = vec2(float(x), float(y)) * texelSize;
            float mapDepth = texture(surfaceShadowMap, vec3(shadowCoords.xy + offset, float(cascade))).r;
            sum += (shadowCoords.z - depthBias <= mapDepth) ? 1.0 : 0.0;
        }
    }
    return sum / 9.0;
}

float SampleShadowCascadePCSS(int cascade, vec3 shadowCoords, float depthBias, vec2 texelSize) {
    float mapSize = float(textureSize(surfaceShadowMap, 0).x);
    float cascadeWorldWidth = max(surfaceShadowTexelSizes[cascade] * mapSize, 1.0);
    float lightSize = max(pcssLightSize, 0.001);

    // 1) Blocker search (Three.js PCSS style, adapted to orthographic CSM)
    float searchRadiusUV = clamp((lightSize * 18.0) / cascadeWorldWidth, texelSize.x * 2.0, texelSize.x * 24.0);
    mat2 rot = ShadowRotationMatrix(gl_FragCoord.xy);

    float blockerSum = 0.0;
    int blockerCount = 0;
    float receiverDepth = shadowCoords.z - depthBias;

    for (int i = 0; i < PCSS_NUM_SAMPLES; ++i) {
        vec2 offset = (rot * PCSS_POISSON_DISK[i]) * searchRadiusUV;
        float sampleDepth = texture(surfaceShadowMap, vec3(shadowCoords.xy + offset, float(cascade))).r;
        if (sampleDepth < receiverDepth) {
            blockerSum += sampleDepth;
            blockerCount++;
        }
    }

    if (blockerCount == 0) return 1.0;

    // 2) Penumbra width estimation in world meters -> cascade UV radius
    float avgBlockerDepth = blockerSum / float(blockerCount);
    float blockerDistWorld = max(receiverDepth - avgBlockerDepth, 0.0) * surfaceShadowDepthRanges[cascade];
    float penumbraWorld = blockerDistWorld * lightSize;
    float filterRadiusUV = clamp(penumbraWorld / cascadeWorldWidth, texelSize.x * 0.75, texelSize.x * 28.0);

    // 3) Variable-radius Poisson PCF
    float sum = 0.0;
    for (int i = 0; i < PCSS_NUM_SAMPLES; ++i) {
        vec2 offset = (rot * PCSS_POISSON_DISK[i]) * filterRadiusUV;
        float sampleDepth = texture(surfaceShadowMap, vec3(shadowCoords.xy + offset, float(cascade))).r;
        sum += (receiverDepth <= sampleDepth) ? 1.0 : 0.0;
    }
    return sum / float(PCSS_NUM_SAMPLES);
}

float SampleShadowCascade(int cascade, vec3 worldPosition, vec3 normal, vec3 lightDir) {
    float NdotL = clamp(dot(normal, lightDir), 0.0, 1.0);
    // Normal offset bias prevents both shadow acne and Peter Panning
    float normalOffset = surfaceShadowTexelSizes[cascade] * mix(1.5, 0.35, NdotL);
    vec3 biasedWorldPos = worldPosition + normal * normalOffset;

    vec4 shadowPosition = surfaceShadowViewProjections[cascade] * vec4(biasedWorldPos, 1.0);
    vec3 shadowCoordinates = shadowPosition.xyz / shadowPosition.w * 0.5 + 0.5;
    if (any(lessThan(shadowCoordinates.xy, vec2(0.0))) || any(greaterThan(shadowCoordinates.xy, vec2(1.0)))) return 1.0;
    if (shadowCoordinates.z <= 0.0 || shadowCoordinates.z >= 1.0) return 1.0;

    float depthBias = max(0.0004 * (1.0 - NdotL), 0.00008);
    vec2 texelSize = 1.0 / vec2(textureSize(surfaceShadowMap, 0).xy);

    // Use full PCSS on near cascades (0 & 1) where contact-hardening is visible; fast PCF on far cascades
    if (usePCSS && cascade <= 1) {
        return SampleShadowCascadePCSS(cascade, shadowCoordinates, depthBias, texelSize);
    }
    return SampleShadowCascadePCF(cascade, shadowCoordinates, depthBias, texelSize);
}

float EvaluateSurfaceShadow(vec3 worldPosition, vec3 normal, vec3 lightDir, vec3 cameraPos) {
    float visibility = 1.0;
    if (useSurfaceShadow) {
        float viewDist = length(worldPosition - cameraPos);
        int cascade = SURFACE_SHADOW_CASCADES - 1;
        for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
            if (viewDist < surfaceShadowSplits[c]) {
                cascade = c;
                break;
            }
        }

        if (viewDist < surfaceShadowSplits[SURFACE_SHADOW_CASCADES - 1]) {
            visibility = SampleShadowCascade(cascade, worldPosition, normal, lightDir);

            // Smooth cascade transition in the outer 15% of each cascade
            float splitFar = surfaceShadowSplits[cascade];
            float splitNear = cascade > 0 ? surfaceShadowSplits[cascade - 1] : 0.0;
            float blendStart = mix(splitNear, splitFar, 0.85);
            if (viewDist > blendStart) {
                float blendFactor = clamp((viewDist - blendStart) / max(splitFar - blendStart, 1e-4), 0.0, 1.0);
                float nextShadow = (cascade + 1 < SURFACE_SHADOW_CASCADES)
                    ? SampleShadowCascade(cascade + 1, worldPosition, normal, lightDir)
                    : 1.0;
                visibility = mix(visibility, nextShadow, blendFactor);
            }
        }
    }
    visibility *= EvaluateAnalyticCloudShadow(worldPosition);
    return visibility;
}
