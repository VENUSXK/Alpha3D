#version 460 core

in vec2 screenUV;
out vec4 FragColor;

uniform mat4 model;
uniform mat4 inverseModel;
uniform mat4 invCloudShadowViewProjection;

uniform float densityScale;
uniform float extinction;
uniform float cloudOpacity;
uniform float cloudTopOffset;
uniform float anvilBias;
uniform float cloudCoverageBlend;
uniform bool animateCoverageBlend;
uniform float coverageBlendAmplitude;
uniform float coverageBlendSpeed;

uniform bool useLowFreqNoise;
uniform bool useHeightProfile;
uniform bool useBaseReduction;
uniform vec4 stratusProfile;
uniform vec4 stratocumulusProfile;
uniform vec4 cumulusProfile;
uniform float lowFreqNoiseScale;
uniform float cloudMapScale;

uniform vec3 windDirection;
uniform float windSpeed;
uniform float noiseSpeed;
uniform float time;

uniform sampler3D lowFreqNoiseTex;
uniform sampler2D cloudMapTex;
uniform sampler2D heightTex;

const float EPSILON = 0.0001;
const int CLOUD_SHADOW_STEPS = 12;

vec3 g_topShearDir;
vec3 g_windVelocityOffset;
vec3 g_noiseVelocityOffset;
float g_animatedCoverageBlend;

float remap(float value, float inMin, float inMax, float outMin, float outMax) {
    return outMin + (value - inMin) * (outMax - outMin) / (inMax - inMin);
}
float saturate(float value) { return clamp(value, 0.0, 1.0); }

float sampleCloudHeight(float height, float cloudType) {
    float type = saturate(cloudType);
    vec4 heightProfile = type < 0.5 ? mix(stratusProfile, stratocumulusProfile, type * 2.0)
        : mix(stratocumulusProfile, cumulusProfile, (type - 0.5) * 2.0);
    float bottom = saturate(remap(height, heightProfile.x, heightProfile.y, 0.0, 1.0));
    float top = saturate(remap(height, heightProfile.z, heightProfile.w, 1.0, 0.0));
    return bottom * top;
}

float sampleCheapCloudDensity(vec3 localPos) {
    vec3 uvw = localPos + 0.5;
    if (any(lessThan(uvw, vec3(0.0))) || any(greaterThan(uvw, vec3(1.0)))) return 0.0;

    vec3 worldPos = (model * vec4(localPos, 1.0)).xyz;
    vec3 shearedWorldPos = worldPos + uvw.y * g_topShearDir;
    vec3 cloudMapWorldPos = shearedWorldPos + g_windVelocityOffset;
    vec4 cloudMap = texture(cloudMapTex, cloudMapWorldPos.xz / cloudMapScale + 0.5);

    float anvilAmount = saturate(remap(uvw.y, 0.7, 0.8, 0.0, 1.0) + anvilBias);
    float anvilExponent = mix(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(mix(cloudMap.r, 1.0, g_animatedCoverageBlend), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (useHeightProfile) cloud *= sampleCloudHeight(uvw.y, mix(cloudMap.b, 1.0, g_animatedCoverageBlend));
    if (cloud <= 0.0) return 0.0;
    if (useBaseReduction) cloud *= texture(heightTex, vec2(0.5, 1.0 - uvw.y)).a;
    if (cloud <= 0.0) return 0.0;

    if (useLowFreqNoise) {
        vec3 noiseWorldPos = shearedWorldPos + g_noiseVelocityOffset;
        vec4 lowFrequencyNoises = textureLod(lowFreqNoiseTex, noiseWorldPos / lowFreqNoiseScale, 0.0).rgba;
        vec3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = saturate(puffRGB.r * 1.25);
        float lowFrequencyFBM = saturate(dot(vec3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), vec3(0.5, 0.25, 0.25)));
        float lowFrequencyShape = clamp(remap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(remap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    return max(baseCloudWithCoverage * cloudCoverage, 0.0);
}

vec2 calculateVolumeIntersection(vec3 rayOrigin, vec3 rayDirection) {
    vec3 safeDir = vec3(
        abs(rayDirection.x) < 1e-7 ? (rayDirection.x < 0.0 ? -1e-7 : 1e-7) : rayDirection.x,
        abs(rayDirection.y) < 1e-7 ? (rayDirection.y < 0.0 ? -1e-7 : 1e-7) : rayDirection.y,
        abs(rayDirection.z) < 1e-7 ? (rayDirection.z < 0.0 ? -1e-7 : 1e-7) : rayDirection.z
    );
    vec3 t0 = (-0.5 - rayOrigin) / safeDir;
    vec3 t1 = ( 0.5 - rayOrigin) / safeDir;
    vec3 nearValues = min(t0, t1);
    vec3 farValues = max(t0, t1);
    return vec2(max(max(nearValues.x, nearValues.y), nearValues.z), min(min(farValues.x, farValues.y), farValues.z));
}

void main() {
    vec2 ndc = screenUV * 2.0 - 1.0;
    vec4 nearWorldH = invCloudShadowViewProjection * vec4(ndc, -1.0, 1.0);
    vec4 farWorldH  = invCloudShadowViewProjection * vec4(ndc,  1.0, 1.0);
    vec3 rayOriginWorld = nearWorldH.xyz / nearWorldH.w;
    vec3 rayEndWorld    = farWorldH.xyz / farWorldH.w;

    vec3 rayVecWorld = rayEndWorld - rayOriginWorld;
    float rayTotalLength = length(rayVecWorld);
    if (rayTotalLength <= EPSILON) {
        FragColor = vec4(1.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 rayDirWorld = rayVecWorld / rayTotalLength;

    vec3 rayOriginLocal = (inverseModel * vec4(rayOriginWorld, 1.0)).xyz;
    vec3 rayDirLocal = (inverseModel * vec4(rayDirWorld, 0.0)).xyz;

    vec2 hit = calculateVolumeIntersection(rayOriginLocal, rayDirLocal);
    float t0 = max(hit.x, 0.0);
    float t1 = min(hit.y, rayTotalLength);
    if (t1 <= t0) {
        FragColor = vec4(1.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 normalizedWind = length(windDirection) > EPSILON ? normalize(windDirection) : vec3(1.0, 0.0, 0.0);
    g_topShearDir = normalizedWind * cloudTopOffset;
    vec3 windDriftDir = normalizedWind + vec3(0.0, 0.1, 0.0);
    g_windVelocityOffset = windDriftDir * (time * windSpeed);
    g_noiseVelocityOffset = windDriftDir * (time * noiseSpeed);

    g_animatedCoverageBlend = cloudCoverageBlend;
    if (animateCoverageBlend) {
        float maxAmplitude = min(cloudCoverageBlend, 1.0 - cloudCoverageBlend);
        g_animatedCoverageBlend += sin(time * coverageBlendSpeed) * min(coverageBlendAmplitude, maxAmplitude);
    }

    float stepSize = (t1 - t0) / float(CLOUD_SHADOW_STEPS);
    float frontT = rayTotalLength;
    float backT = 0.0;
    float opticalDepth = 0.0;
    float effectiveExtinction = extinction * densityScale * clamp(cloudOpacity, 0.0, 1.0);

    for (int i = 0; i < CLOUD_SHADOW_STEPS; ++i) {
        float t = t0 + (float(i) + 0.5) * stepSize;
        vec3 pos = rayOriginLocal + rayDirLocal * t;
        float density = sampleCheapCloudDensity(pos);
        if (density > 0.001) {
            frontT = min(frontT, t);
            backT = max(backT, t + stepSize);
            opticalDepth += effectiveExtinction * density * stepSize;
        }
    }

    if (opticalDepth <= 0.0001) {
        FragColor = vec4(1.0, 0.0, 0.0, 1.0);
        return;
    }

    float frontDepth = clamp(frontT / rayTotalLength, 0.0, 1.0);
    float thickness = max(backT - frontT, stepSize);
    float meanExtinction = opticalDepth / thickness;
    FragColor = vec4(frontDepth, meanExtinction, opticalDepth, 1.0);
}
