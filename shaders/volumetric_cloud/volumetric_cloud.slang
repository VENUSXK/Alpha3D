#include "platform.slang"

struct VolumetricCloudUBO {
    float4x4 model;
    float4x4 inverseModel;
    float4x4 view;
    float4x4 projection;
    float4x4 invProjection;
    float4x4 invView;
    float4 viewportRect;
    float4 stratusProfile;
    float4 stratocumulusProfile;
    float4 cumulusProfile;
    float3 cameraPos;
    float exposure;
    float3 lightDirection;
    float gamma;
    float3 lightColor;
    float lightIntensity;
    float3 windDirection;
    float groundIntersectionAngle;
    float3 skyIblScale;
    float densityScale;
    float extinction;
    float cloudOpacity;
    float cloudTopOffset;
    float anvilBias;
    float cloudCoverageBlend;
    float coverageBlendAmplitude;
    float coverageBlendSpeed;
    float lowFreqNoiseScale;
    float highFreqNoiseScale;
    float erosionStrength;
    float cloudMapScale;
    float windSpeed;
    float noiseSpeed;
    float time;
    float rayJitterStrength;
    float transmittanceCutoff;
    float phaseG;
    float silverIntensity;
    float silverSpread;
    float multiScatterAttenuation;
    float multiScatterExtinction;
    float multiScatterEccentricity;
    float heightExponentTop;
    float lightingDensityLodScale;
    float aerialPerspectiveMaxDistance;
    float aerialPerspectiveDistanceScale;
    float skyIblSlice0;
    float skyIblSlice1;
    float skyIblBlend;
    int primarySteps;
    int lightSteps;
    int frameIndex;
    int multiScatterOctaves;
    int aerialPerspectiveSliceCount;
    int outputLinear;
    int animateCoverageBlend;
    int useLowFreqNoise;
    int useHighFreqNoise;
    int useHeightProfile;
    int useBaseReduction;
    int useVerticalProbability;
    int useAerialPerspective;
    int useSkyIBL;
    int hasSceneDepth;
};

A3_UBO(1) ConstantBuffer<VolumetricCloudUBO> g_cloud;

A3_TEX(0) Sampler3D lowFreqNoiseTex;
A3_TEX(1) Sampler3D highFreqNoiseTex;
A3_TEX(2) Sampler2D cloudMapTex;
A3_TEX(3) Sampler2D heightTex;
A3_TEX(4) Sampler3D aerialPerspectiveVolume;
A3_TEX(5) SamplerCubeArray skyIrradianceArray;
A3_TEX(6) Sampler2D sceneDepthTex;

static const float PI = 3.14159265359;
static const float EPSILON = 0.0001;
static const float EMPTY_STEP_MULTIPLIER = 2.0;
static const int ZERO_DENSITY_EXIT_COUNT = 6;
static const int NUBIS_LIGHT_STEPS = 6;
static const int MAX_SCATTER_OCTAVES = 4;

static const float2 LIGHT_CONE_OFFSETS[NUBIS_LIGHT_STEPS] = {
    float2( 0.000000,  0.000000),
    float2( 0.500000,  0.000000),
    float2(-0.309017,  0.587785),
    float2(-0.630988, -0.458440),
    float2( 0.223607, -0.766044),
    float2( 0.000000,  0.000000)
};

static const float LIGHT_CONE_WEIGHTS[NUBIS_LIGHT_STEPS] = {
    1.0, 1.5, 2.25, 3.25, 4.5, 9.5
};
static const float LIGHT_CONE_WEIGHT_SUM = 22.0;

struct CloudInvariants {
    float3 normalizedWindDirection;
    float3 topShearDir;
    float3 windVelocityOffset;
    float3 noiseVelocityOffset;
    float animatedCoverageBlend;
    float3 lightDirWorld;
    float3 lightDirLocal;
    float3 lightTangentLocal;
    float3 lightBitangentLocal;
    int scatterOctaves;
    float octavePhase[MAX_SCATTER_OCTAVES];
    float octaveExtinction[MAX_SCATTER_OCTAVES];
    float pixelSizePerMeter;
    float sunHorizonVisibility;
    float volumeHeight;
    float3 skyTopAmbient;
    float3 skyBottomAmbient;
};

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

float sampleBaseReduction(float height) {
    return heightTex.Sample(float2(0.5, 1.0 - height)).a;
}

float getNoiseLod(float worldFootprint, float noiseScale, float textureSize) {
    float texelFootprint = max(worldFootprint * textureSize / noiseScale, 1.0);
    return clamp(log2(texelFootprint), 0.0, log2(textureSize));
}

float interleavedGradientNoise(float2 pixelPosition) {
    return frac(52.9829189 * frac(dot(pixelPosition, float2(0.06711056, 0.00583715))));
}

float sampleCloudDensity(CloudInvariants inv, float3 localPos, float worldFootprint, bool cheap, float lodBias) {
    float3 uvw = localPos + 0.5;
    if (any(uvw < float3(0.0)) || any(uvw > float3(1.0))) return 0.0;

    float3 worldPos = mul(g_cloud.model, float4(localPos, 1.0)).xyz;
    float3 shearedWorldPos = worldPos + uvw.y * inv.topShearDir;
    float3 cloudMapWorldPosition = shearedWorldPos + inv.windVelocityOffset;
    float2 cloudMapUV = cloudMapWorldPosition.xz / g_cloud.cloudMapScale;
    float4 cloudMap = cloudMapTex.Sample(cloudMapUV + 0.5);

    float anvilAmount = saturate(remap(uvw.y, 0.7, 0.8, 0.0, 1.0) + g_cloud.anvilBias);
    float anvilExponent = lerp(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(lerp(cloudMap.r, 1.0, inv.animatedCoverageBlend), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (g_cloud.useHeightProfile != 0) cloud *= sampleCloudHeight(uvw.y, lerp(cloudMap.b, 1.0, inv.animatedCoverageBlend));
    if (cloud <= 0.0) return 0.0;
    if (g_cloud.useBaseReduction != 0) cloud *= sampleBaseReduction(uvw.y);
    if (cloud <= 0.0) return 0.0;

    float3 noiseWorldPosition = shearedWorldPos + inv.noiseVelocityOffset;

    if (g_cloud.useLowFreqNoise != 0) {
        float shapeLod = clamp(getNoiseLod(worldFootprint, g_cloud.lowFreqNoiseScale, 128.0) + lodBias, 0.0, 3.0);
        float3 noiseUVW = noiseWorldPosition / g_cloud.lowFreqNoiseScale;
        float4 lowFrequencyNoises = lowFreqNoiseTex.SampleLevel(noiseUVW, shapeLod);
        float3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = saturate(puffRGB.r * 1.25);
        float lowFrequencyFBM = saturate(dot(float3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), float3(0.5, 0.25, 0.25)));
        float lowFrequencyShape = clamp(remap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(remap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    cloud = baseCloudWithCoverage * cloudCoverage;

    if (cloud <= 0.0 || cheap) return max(cloud, 0.0);

    if (g_cloud.useHighFreqNoise != 0) {
        float3 detailUVW = noiseWorldPosition / g_cloud.highFreqNoiseScale;
        float detailLod = clamp(getNoiseLod(worldFootprint, g_cloud.highFreqNoiseScale, 32.0) + lodBias, 0.0, 2.0);
        float3 highFrequencyNoises = highFreqNoiseTex.SampleLevel(detailUVW, detailLod).rgb;
        float puffFBM = saturate(dot(1.0 - highFrequencyNoises, float3(0.5, 0.3, 0.2)) * 1.5);
        float highFrequencyNoiseModifier = lerp(puffFBM, 1.0 - puffFBM, clamp(uvw.y * 3.0, 0.0, 1.0));
        float detailErosion = highFrequencyNoiseModifier * g_cloud.erosionStrength * (1.0 - cloud);
        cloud = max(cloud - detailErosion, 0.0);
    }

    return cloud;
}

float2 calculateVolumeIntersection(float3 rayOrigin, float3 rayDirection) {
    float3 t0 = (-0.5 - rayOrigin) / rayDirection;
    float3 t1 = ( 0.5 - rayOrigin) / rayDirection;
    float3 nearValues = min(t0, t1);
    float3 farValues = max(t0, t1);
    return float2(max(max(nearValues.x, nearValues.y), nearValues.z), min(min(farValues.x, farValues.y), farValues.z));
}

float traceLightDensity(CloudInvariants inv, float3 position, float baseFootprint) {
    float2 hit = calculateVolumeIntersection(position, inv.lightDirLocal);
    float t0 = max(hit.x, 0.0);
    float t1 = hit.y;
    float rayLen = min(t1 - t0, inv.volumeHeight * 4.0);
    if (rayLen <= 0.0) return 0.0;

    int steps = clamp(g_cloud.lightSteps, 1, NUBIS_LIGHT_STEPS);
    float weightScale = rayLen / LIGHT_CONE_WEIGHT_SUM;
    float densityAlongLightRay = 0.0;
    float dist = t0;
    float minExtinctionScale = max(inv.octaveExtinction[inv.scatterOctaves - 1], 0.05);
    float opticalDepthCutoff = 6.5 / max(g_cloud.extinction * g_cloud.densityScale * minExtinctionScale, EPSILON);

    for (int i = 0; i < NUBIS_LIGHT_STEPS; ++i) {
        if (i >= steps) break;
        float segmentLen = LIGHT_CONE_WEIGHTS[i] * weightScale;
        float sampleDist = dist + segmentLen * 0.5;
        float coneRadius = 0.25 * sampleDist;
        float2 coneOffset = LIGHT_CONE_OFFSETS[i];
        float3 samplePos = position
            + inv.lightDirLocal * sampleDist
            + (inv.lightTangentLocal * coneOffset.x + inv.lightBitangentLocal * coneOffset.y) * coneRadius;

        float lightFootprint = max(baseFootprint, coneRadius * 0.5);
        float lodBias = float(i) * 0.4;
        densityAlongLightRay += sampleCloudDensity(inv, samplePos, lightFootprint, true, lodBias) * segmentLen;
        if (densityAlongLightRay > opticalDepthCutoff) break;
        dist += segmentLen;
    }

    return densityAlongLightRay;
}

float henyeyGreenstein(float g, float mu) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * mu, EPSILON), 1.5));
}

float3 ApplyToneMapping(float3 color) {
    color = 1.0 - exp(-color * g_cloud.exposure);
    return pow(max(color, float3(0.0)), float3(1.0 / g_cloud.gamma));
}

float3 sampleSkyIBL(float3 dir) {
    float3 s0 = skyIrradianceArray.Sample(float4(dir, g_cloud.skyIblSlice0)).rgb;
    float3 s1 = skyIrradianceArray.Sample(float4(dir, g_cloud.skyIblSlice1)).rgb;
    return lerp(s0, s1, g_cloud.skyIblBlend);
}

float3 evaluateNubisLighting(CloudInvariants inv, float3 position, float density, float pixelFootprint) {
    float densityAlongLightRay = traceLightDensity(inv, position, pixelFootprint);

    float heightFraction = position.y + 0.5;
    float scaledDensityAlongLightRay = g_cloud.extinction * g_cloud.densityScale * densityAlongLightRay;

    float scatteredEnergy = 0.0;
    for (int n = 0; n < MAX_SCATTER_OCTAVES; ++n) {
        if (n >= inv.scatterOctaves) break;
        scatteredEnergy += inv.octavePhase[n] * exp(-scaledDensityAlongLightRay * inv.octaveExtinction[n]);
    }

    float heightExponent = lerp(0.5, g_cloud.heightExponentTop, saturate(remap(heightFraction, 0.3, 0.85, 0.0, 1.0)));
    float depthProbability = 0.05 + pow(max(density, 0.0), heightExponent);
    float inScatterProbability = depthProbability;
    if (g_cloud.useVerticalProbability != 0) {
        float verticalBase = saturate(remap(heightFraction, 0.07, 0.14, 0.1, 1.0));
        float verticalProbability = pow(verticalBase, 0.8);
        inScatterProbability *= verticalProbability;
    }
    float3 directLight = g_cloud.lightColor * (scatteredEnergy * inScatterProbability * g_cloud.lightIntensity * inv.sunHorizonVisibility);
    float ambientHeightFactor = lerp(0.3, 1.0, heightFraction);
    float3 ambientLight = lerp(inv.skyBottomAmbient, inv.skyTopAmbient, heightFraction) * ambientHeightFactor;

    return directLight + ambientLight;
}

float3 GetViewDir(float2 screenUV) {
    float2 screenNDC = screenUV * 2.0 - 1.0;
    float4 viewPos = mul(g_cloud.invProjection, float4(screenNDC, 0.0, 1.0));
    float3 viewDir = normalize(viewPos.xyz / viewPos.w);
    float3 worldDir = normalize(mul(g_cloud.invView, float4(viewDir, 0.0)).xyz);
    return worldDir;
}

struct VSInput {
    [[vk::location(0)]] float3 aPos;
    [[vk::location(1)]] float3 aNormal;
};

struct VSOutput {
    float4 svPosition : SV_Position;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput o;
    float4 worldPos = mul(g_cloud.model, float4(input.aPos, 1.0));
    o.svPosition = mul(mul(g_cloud.projection, g_cloud.view), worldPos);
    return o;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target0 {
    float2 fragCoordXY = input.svPosition.xy;
    float2 screenUV = (fragCoordXY - g_cloud.viewportRect.xy) / max(g_cloud.viewportRect.zw, float2(1.0));
    float3 rayOrigin = mul(g_cloud.inverseModel, float4(g_cloud.cameraPos, 1.0)).xyz;
    float3 worldRayDirection = GetViewDir(screenUV);
    float3 rayDirection = mul(g_cloud.inverseModel, float4(worldRayDirection, 0.0)).xyz;

    float2 hit = calculateVolumeIntersection(rayOrigin, rayDirection);
    float t0 = max(hit.x, 0.0);
    float t1 = hit.y;

    // Terminate or cull cloud ray-marching against opaque scene depth (terrain & PBR props)
    if (g_cloud.hasSceneDepth != 0 && t1 > t0) {
        float rawDepth = sceneDepthTex.SampleLevel(screenUV, 0.0).r;
        if (rawDepth < 0.999995) {
            float2 screenNDC = screenUV * 2.0 - 1.0;
            float4 sceneViewH = mul(g_cloud.invProjection, float4(screenNDC, rawDepth, 1.0));
            float3 sceneViewPos = sceneViewH.xyz / max(abs(sceneViewH.w), 1e-7);
            float3 sceneWorldPos = mul(g_cloud.invView, float4(sceneViewPos, 1.0)).xyz;
            float3 sceneLocalPos = mul(g_cloud.inverseModel, float4(sceneWorldPos, 1.0)).xyz;
            float tScene = dot(sceneLocalPos - rayOrigin, rayDirection) / max(dot(rayDirection, rayDirection), 1e-12);
            t1 = min(t1, tScene);
        }
    }

    if (t1 <= t0) {
        if (g_cloud.hasSceneDepth != 0) return float4(0.0, 0.0, 0.0, 0.0);
        discard;
    }

    CloudInvariants inv;
    inv.pixelSizePerMeter = 2.0 * abs(g_cloud.invProjection[1][1]) / max(g_cloud.viewportRect.w, 1.0);
    inv.normalizedWindDirection = length(g_cloud.windDirection) > EPSILON ? normalize(g_cloud.windDirection) : float3(1.0, 0.0, 0.0);
    inv.topShearDir = inv.normalizedWindDirection * g_cloud.cloudTopOffset;
    float3 windDriftDir = inv.normalizedWindDirection + float3(0.0, 0.1, 0.0);
    inv.windVelocityOffset = windDriftDir * (g_cloud.time * g_cloud.windSpeed);
    inv.noiseVelocityOffset = windDriftDir * (g_cloud.time * g_cloud.noiseSpeed);

    inv.animatedCoverageBlend = g_cloud.cloudCoverageBlend;
    if (g_cloud.animateCoverageBlend != 0) {
        float maxAmplitude = min(g_cloud.cloudCoverageBlend, 1.0 - g_cloud.cloudCoverageBlend);
        inv.animatedCoverageBlend += sin(g_cloud.time * g_cloud.coverageBlendSpeed) * min(g_cloud.coverageBlendAmplitude, maxAmplitude);
    }

    inv.lightDirWorld = length(g_cloud.lightDirection) > EPSILON ? normalize(g_cloud.lightDirection) : float3(0.0, 1.0, 0.0);
    float sunElevationAngle = asin(clamp(inv.lightDirWorld.y, -1.0, 1.0));
    inv.sunHorizonVisibility = smoothstep(g_cloud.groundIntersectionAngle - 0.005, g_cloud.groundIntersectionAngle + 0.005, sunElevationAngle);
    inv.lightDirLocal = mul(g_cloud.inverseModel, float4(inv.lightDirWorld, 0.0)).xyz;
    float3 lightUp = abs(inv.lightDirWorld.y) > 0.99 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
    float3 lightTangentWorld = normalize(cross(lightUp, inv.lightDirWorld));
    float3 lightBitangentWorld = cross(inv.lightDirWorld, lightTangentWorld);
    inv.lightTangentLocal = mul(g_cloud.inverseModel, float4(lightTangentWorld, 0.0)).xyz;
    inv.lightBitangentLocal = mul(g_cloud.inverseModel, float4(lightBitangentWorld, 0.0)).xyz;

    inv.skyTopAmbient = float3(0.0);
    inv.skyBottomAmbient = float3(0.0);
    if (g_cloud.useSkyIBL != 0) {
        float3 skyZenith = sampleSkyIBL(float3(0.0, 1.0, 0.0)) * g_cloud.skyIblScale;
        float3 skyHorizon = 0.5 * (sampleSkyIBL(float3(1.0, 0.0, 0.0)) + sampleSkyIBL(float3(-1.0, 0.0, 0.0))) * g_cloud.skyIblScale;
        inv.skyTopAmbient = skyZenith / PI;
        inv.skyBottomAmbient = skyHorizon * 0.45 / PI;
    }

    float mu = clamp(dot(inv.lightDirWorld, worldRayDirection), -1.0, 1.0);
    inv.scatterOctaves = clamp(g_cloud.multiScatterOctaves, 1, MAX_SCATTER_OCTAVES);
    float scatterB = clamp(g_cloud.multiScatterExtinction, 0.05, 1.0);
    float scatterA = clamp(g_cloud.multiScatterAttenuation, 0.0, scatterB);
    float scatterC = clamp(g_cloud.multiScatterEccentricity, 0.0, 1.0);
    float silverG = 0.99 - g_cloud.silverSpread;
    float aPow = 1.0;
    float bPow = 1.0;
    float cPow = 1.0;
    for (int n = 0; n < MAX_SCATTER_OCTAVES; ++n) {
        float basePhase = henyeyGreenstein(g_cloud.phaseG * cPow, mu);
        float silverPhase = g_cloud.silverIntensity * henyeyGreenstein(silverG * cPow, mu);
        inv.octavePhase[n] = aPow * max(basePhase, silverPhase);
        inv.octaveExtinction[n] = bPow;
        aPow *= scatterA;
        bPow *= scatterB;
        cPow *= scatterC;
    }

    int maxPrimarySteps = max(g_cloud.primarySteps, 1);
    float invMaxSteps = 1.0 / float(maxPrimarySteps);
    float rayLength = t1 - t0;
    // Column 1 of model matrix = Y basis vector of cloudVolume (in Slang model[1] is row 1, so multiply by (0,1,0,0)!)
    inv.volumeHeight = max(length(mul(g_cloud.model, float4(0.0, 1.0, 0.0, 0.0)).xyz), 1.0);
    float uniformStep = rayLength * invMaxSteps;
    float nearStep = min(uniformStep, inv.volumeHeight * invMaxSteps * 1.5);
    float linearSpan = nearStep * float(maxPrimarySteps);
    float quadraticSpan = max(rayLength - linearSpan, 0.0);

    float ign = interleavedGradientNoise(fragCoordXY);
    float temporalJitter = frac(ign + float(g_cloud.frameIndex % 64) * 0.61803399);
    float rayOffset = lerp(0.5, temporalJitter, g_cloud.rayJitterStrength);
    float s = EMPTY_STEP_MULTIPLIER * rayOffset;

    float transmittance = 1.0;
    float3 radiance = float3(0.0);
    float weightedDistance = 0.0;
    float distanceWeight = 0.0;

    bool inCloud = false;
    int zeroDensitySteps = 0;
    int maxIterations = maxPrimarySteps * 2;

    for (int i = 0; i < maxIterations; ++i) {
        if (s >= float(maxPrimarySteps)) break;
        float u = s * invMaxSteps;
        float t = t0 + u * (linearSpan + quadraticSpan * u);
        float uNext = min((s + 1.0) * invMaxSteps, 1.0);
        float tNext = t0 + uNext * (linearSpan + quadraticSpan * uNext);
        float stepSize = tNext - t;
        if (stepSize <= EPSILON) break;

        float3 position = rayOrigin + rayDirection * t;
        float pixelFootprint = max(t * inv.pixelSizePerMeter, 1.0);

        if (!inCloud) {
            float cheapDensity = sampleCloudDensity(inv, position, pixelFootprint, true, 0.0);
            if (cheapDensity > 0.0) {
                inCloud = true;
                zeroDensitySteps = 0;
                s = max(rayOffset, s - (EMPTY_STEP_MULTIPLIER - 1.0));
                continue;
            }
            s += EMPTY_STEP_MULTIPLIER;
        } else {
            float density = sampleCloudDensity(inv, position, pixelFootprint, false, 0.0);
            if (density > 0.0) {
                zeroDensitySteps = 0;
                float sampleSigmaE = max(g_cloud.extinction * g_cloud.densityScale * density, EPSILON);
                float sampleSigmaS = sampleSigmaE;
                float sampleT = exp(-sampleSigmaE * stepSize);
                float3 luminance = evaluateNubisLighting(inv, position, density, pixelFootprint) * sampleSigmaS;
                float sampleWeight = transmittance * (1.0 - sampleT);
                weightedDistance += t * sampleWeight;
                distanceWeight += sampleWeight;
                radiance += transmittance * (luminance - luminance * sampleT) / sampleSigmaE;
                transmittance *= sampleT;
                if (transmittance < g_cloud.transmittanceCutoff) break;
            } else {
                zeroDensitySteps++;
                if (zeroDensitySteps >= ZERO_DENSITY_EXIT_COUNT) {
                    inCloud = false;
                }
            }
            s += 1.0;
        }
    }

    float alpha = clamp(1.0 - transmittance, 0.0, 1.0);
    if (g_cloud.useAerialPerspective != 0 && g_cloud.aerialPerspectiveMaxDistance > 0.0 && distanceWeight > EPSILON) {
        float effectiveDistance = weightedDistance / distanceWeight * max(g_cloud.aerialPerspectiveDistanceScale, 0.0);
        float sliceCount = float(max(g_cloud.aerialPerspectiveSliceCount, 1));
        float firstSlice = 0.5 / sliceCount;
        float slice = sqrt(clamp(effectiveDistance / g_cloud.aerialPerspectiveMaxDistance, 0.0, 1.0));
        float4 aerialPerspective = aerialPerspectiveVolume.Sample(float3(screenUV, clamp(slice, firstSlice, 1.0 - firstSlice)));
        float firstSliceDepth = g_cloud.aerialPerspectiveMaxDistance * firstSlice * firstSlice;
        aerialPerspective *= clamp(effectiveDistance / max(firstSliceDepth, EPSILON), 0.0, 1.0);
        radiance = radiance * (1.0 - aerialPerspective.a) + aerialPerspective.rgb * alpha;
    }
    float opacity = clamp(g_cloud.cloudOpacity, 0.0, 1.0);
    float3 outputRadiance = (g_cloud.outputLinear != 0) ? radiance : ApplyToneMapping(radiance);
    return float4(outputRadiance * opacity, alpha * opacity);
}
