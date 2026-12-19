#version 400 core

in vec3 worldNormal;
in vec3 localPosition;
in vec3 worldPosition;

out vec4 FragColor;

// transform and camera options
uniform mat4 model;
uniform mat4 inverseModel;
uniform mat4 invProjection;
uniform mat4 invView;
uniform vec3 cameraPos;
uniform vec4 viewportRect;
uniform bool outputLinear;
uniform float exposure;
uniform float gamma;

// light options
uniform vec3 lightDirection;
uniform vec3 lightColor;
uniform float lightIntensity;
uniform float groundIntersectionAngle;

// density options
uniform float densityScale;
uniform float extinction;
uniform float cloudOpacity;
uniform float cloudTopOffset;
uniform float anvilBias;
uniform float cloudCoverageBlend;
uniform bool animateCoverageBlend;
uniform float coverageBlendAmplitude;
uniform float coverageBlendSpeed;

// noise options
uniform bool useLowFreqNoise;
uniform bool useHighFreqNoise;
uniform bool useHeightProfile;
uniform bool useBaseReduction;
uniform vec4 stratusProfile;
uniform vec4 stratocumulusProfile;
uniform vec4 cumulusProfile;
uniform float lowFreqNoiseScale;
uniform float highFreqNoiseScale;
uniform float erosionStrength;

uniform float cloudMapScale;

// animation options
uniform vec3 windDirection;
uniform float windSpeed;
uniform float noiseSpeed;
uniform float time;

// ray marching options
uniform int primarySteps;
uniform int lightSteps;
uniform float rayJitterStrength;
uniform float transmittanceCutoff;
uniform int frameIndex;
uniform float phaseG;
uniform float silverIntensity;
uniform float silverSpread;
uniform int multiScatterOctaves;
uniform float multiScatterAttenuation;
uniform float multiScatterExtinction;
uniform float multiScatterEccentricity;
uniform float heightExponentTop;
uniform bool useVerticalProbability;
uniform float lightingDensityLodScale;

uniform bool useAerialPerspective;
uniform sampler3D aerialPerspectiveVolume;
uniform float aerialPerspectiveMaxDistance;
uniform float aerialPerspectiveDistanceScale;
uniform int aerialPerspectiveSliceCount;

uniform bool useSkyIBL;
uniform samplerCubeArray skyIrradianceArray;
uniform float skyIblSlice0;
uniform float skyIblSlice1;
uniform float skyIblBlend;
uniform vec3 skyIblScale;

// volume textures
// R: perlin-worley noise
// G: worley noise fmb 1
// B: worley noise fmb 2
// A: worley noise fmb 3
uniform sampler3D lowFreqNoiseTex;
uniform sampler3D highFreqNoiseTex;

// cloud map
// R/G: cloud coverage probabilities
// B: cloud type probability
uniform sampler2D cloudMapTex;

// cloud height map
uniform sampler2D heightTex;


const float PI = 3.14159265359;
const float EPSILON = 0.0001;
const float EMPTY_STEP_MULTIPLIER = 2.0;
const int ZERO_DENSITY_EXIT_COUNT = 6;
const int NUBIS_LIGHT_STEPS = 6;
const int MAX_SCATTER_OCTAVES = 4;

// Nubis 6-step cone sampling offsets in the plane perpendicular to the sun direction
const vec2 LIGHT_CONE_OFFSETS[NUBIS_LIGHT_STEPS] = vec2[NUBIS_LIGHT_STEPS](
    vec2( 0.000000,  0.000000),
    vec2( 0.500000,  0.000000),
    vec2(-0.309017,  0.587785),
    vec2(-0.630988, -0.458440),
    vec2( 0.223607, -0.766044),
    vec2( 0.000000,  0.000000)
);

// Non-uniform weights along the light ray (5 local cone steps + 1 distant shadow step; sum = 22.0)
const float LIGHT_CONE_WEIGHTS[NUBIS_LIGHT_STEPS] = float[NUBIS_LIGHT_STEPS](
    1.0, 1.5, 2.25, 3.25, 4.5, 9.5
);
const float LIGHT_CONE_WEIGHT_SUM = 22.0;

// Per-fragment loop invariants initialized once at the top of main()
vec3 g_normalizedWindDirection;
vec3 g_topShearDir;
vec3 g_windVelocityOffset;
vec3 g_noiseVelocityOffset;
float g_animatedCoverageBlend;
vec3 g_lightDirWorld;
vec3 g_lightDirLocal;
vec3 g_lightTangentLocal;
vec3 g_lightBitangentLocal;
int g_scatterOctaves;
float g_octavePhase[MAX_SCATTER_OCTAVES];
float g_octaveExtinction[MAX_SCATTER_OCTAVES];
float g_pixelSizePerMeter;
float g_sunHorizonVisibility;
float g_volumeHeight;
vec3 g_skyTopAmbient;
vec3 g_skyBottomAmbient;

float lerp(float value0, float value1, float amount) { return mix(value0, value1, amount); }
float remap(float value, float inMin, float inMax, float outMin, float outMax) { return outMin + (value - inMin) * (outMax - outMin) / (inMax - inMin); }
float saturate(float value) { return clamp(value, 0.0, 1.0); }

// sample texture

float sampleCloudHeight(float height, float cloudType) {
    float type = saturate(cloudType);
    vec4 heightProfile = type < 0.5 ? mix(stratusProfile, stratocumulusProfile, type * 2.0)
        : mix(stratocumulusProfile, cumulusProfile, (type - 0.5) * 2.0);
    float bottom = saturate(remap(height, heightProfile.x, heightProfile.y, 0.0, 1.0));
    float top = saturate(remap(height, heightProfile.z, heightProfile.w, 1.0, 0.0));
    return bottom * top;
}

float sampleBaseReduction(float height)
{
    return texture(heightTex, vec2(0.5, 1.0 - height)).a;
}

float getNoiseLod(float worldFootprint, float noiseScale, float textureSize)
{
    float texelFootprint = max(worldFootprint * textureSize / noiseScale, 1.0);
    return clamp(log2(texelFootprint), 0.0, log2(textureSize));
}

float interleavedGradientNoise(vec2 pixelPosition)
{
    return fract(52.9829189 * fract(dot(pixelPosition, vec2(0.06711056, 0.00583715))));
}

float sampleCloudDensity(vec3 localPos, float worldFootprint, bool cheap, float lodBias) {
    vec3 uvw = localPos + 0.5;
    if (any(lessThan(uvw, vec3(0.0))) || any(greaterThan(uvw, vec3(1.0)))) return 0.0;

    vec3 worldPos = (model * vec4(localPos, 1.0)).xyz;
    vec3 shearedWorldPos = worldPos + uvw.y * g_topShearDir;
    vec3 cloudMapWorldPosition = shearedWorldPos + g_windVelocityOffset;
    vec2 cloudMapUV = cloudMapWorldPosition.xz / cloudMapScale;
    vec4 cloudMap = texture(cloudMapTex, cloudMapUV + 0.5);

    float anvilAmount = saturate(remap(uvw.y, 0.7, 0.8, 0.0, 1.0) + anvilBias);
    float anvilExponent = mix(1.0, 0.5, anvilAmount);
    float cloudCoverage = pow(clamp(mix(cloudMap.r, 1.0, g_animatedCoverageBlend), 0.0, 1.0), anvilExponent);
    if (cloudCoverage <= 0.0) return 0.0;

    float cloud = 1.0;
    if (useHeightProfile) cloud *= sampleCloudHeight(uvw.y, mix(cloudMap.b, 1.0, g_animatedCoverageBlend));
    if (cloud <= 0.0) return 0.0;
    if (useBaseReduction) cloud *= sampleBaseReduction(uvw.y);
    if (cloud <= 0.0) return 0.0;

    vec3 noiseWorldPosition = shearedWorldPos + g_noiseVelocityOffset;

    if (useLowFreqNoise) {
        float shapeLod = clamp(getNoiseLod(worldFootprint, lowFreqNoiseScale, 128.0) + lodBias, 0.0, 3.0);
        vec3 noiseUVW = noiseWorldPosition / lowFreqNoiseScale;
        vec4 lowFrequencyNoises = textureLod(lowFreqNoiseTex, noiseUVW, shapeLod).rgba;
        // Invert RGB (white-bg dark-hole Worley -> dark-bg bright puffs); A is already bright Worley billows
        vec3 puffRGB = 1.0 - lowFrequencyNoises.rgb;
        float basePuff = saturate(puffRGB.r * 1.25);
        float lowFrequencyFBM = saturate(dot(vec3(puffRGB.g * 1.4, puffRGB.b * 1.4, lowFrequencyNoises.a), vec3(0.5, 0.25, 0.25)));
        float lowFrequencyShape = clamp(remap(basePuff, -(1.0 - lowFrequencyFBM), 1.0, 0.0, 1.0), 0.0, 1.0);
        cloud *= lowFrequencyShape;
    }

    float baseCloudWithCoverage = clamp(remap(cloud, 1.0 - cloudCoverage, 1.0, 0.0, 1.0), 0.0, 1.0);
    cloud = baseCloudWithCoverage * cloudCoverage;

    if (cloud <= 0.0 || cheap) return max(cloud, 0.0);

    if (useHighFreqNoise) {
        vec3 detailUVW = noiseWorldPosition / highFreqNoiseScale;
        float detailLod = clamp(getNoiseLod(worldFootprint, highFreqNoiseScale, 32.0) + lodBias, 0.0, 2.0);
        vec3 highFrequencyNoises = textureLod(highFreqNoiseTex, detailUVW, detailLod).rgb;
        // Invert RGB so puffFBM is bright inside puffs and dark in crevices, matching lowFreqNoise
        float puffFBM = saturate(dot(1.0 - highFrequencyNoises, vec3(0.5, 0.3, 0.2)) * 1.5);
        // Cloud base: subtle wispy carving; cloud top: carve crevices to leave convex cauliflower puffs
        float highFrequencyNoiseModifier = mix(puffFBM, 1.0 - puffFBM, clamp(uvw.y * 3.0, 0.0, 1.0));
        float detailErosion = highFrequencyNoiseModifier * erosionStrength * (1.0 - cloud);
        cloud = max(cloud - detailErosion, 0.0);
    }

    return cloud;
}


vec2 calculateVolumeIntersection(vec3 rayOrigin, vec3 rayDirection)
{
    vec3 t0 = (-0.5 - rayOrigin) / rayDirection;
    vec3 t1 = ( 0.5 - rayOrigin) / rayDirection;
    vec3 nearValues = min(t0, t1);
    vec3 farValues = max(t0, t1);
    return vec2(max(max(nearValues.x, nearValues.y), nearValues.z), min(min(farValues.x, farValues.y), farValues.z));
}

float traceLightDensity(vec3 position, float baseFootprint)
{
    vec2 hit = calculateVolumeIntersection(position, g_lightDirLocal);
    float t0 = max(hit.x, 0.0);
    float t1 = hit.y;
    float rayLen = min(t1 - t0, g_volumeHeight * 4.0);
    if (rayLen <= 0.0) return 0.0;

    int steps = clamp(lightSteps, 1, NUBIS_LIGHT_STEPS);
    float weightScale = rayLen / LIGHT_CONE_WEIGHT_SUM;
    float densityAlongLightRay = 0.0;
    float dist = t0;
    float minExtinctionScale = max(g_octaveExtinction[g_scatterOctaves - 1], 0.05);
    float opticalDepthCutoff = 6.5 / max(extinction * densityScale * minExtinctionScale, EPSILON);

    for (int i = 0; i < NUBIS_LIGHT_STEPS; ++i)
    {
        if (i >= steps) break;
        float segmentLen = LIGHT_CONE_WEIGHTS[i] * weightScale;
        float sampleDist = dist + segmentLen * 0.5;
        float coneRadius = 0.25 * sampleDist;
        vec2 coneOffset = LIGHT_CONE_OFFSETS[i];
        vec3 samplePos = position
            + g_lightDirLocal * sampleDist
            + (g_lightTangentLocal * coneOffset.x + g_lightBitangentLocal * coneOffset.y) * coneRadius;

        float lightFootprint = max(baseFootprint, coneRadius * 0.5);
        float lodBias = float(i) * 0.4;
        densityAlongLightRay += sampleCloudDensity(samplePos, lightFootprint, true, lodBias) * segmentLen;
        if (densityAlongLightRay > opticalDepthCutoff) break;
        dist += segmentLen;
    }

    return densityAlongLightRay;
}

float henyeyGreenstein(float g, float mu) { float g2 = g * g; return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * mu, EPSILON), 1.5)); }

vec3 ApplyToneMapping(vec3 color) {
    color = 1.0 - exp(-color * exposure);
    return pow(max(color, vec3(0.0)), vec3(1.0 / gamma));
}

vec3 sampleSkyIBL(vec3 dir) {
    vec3 s0 = texture(skyIrradianceArray, vec4(dir, skyIblSlice0)).rgb;
    vec3 s1 = texture(skyIrradianceArray, vec4(dir, skyIblSlice1)).rgb;
    return mix(s0, s1, skyIblBlend);
}

vec3 evaluateNubisLighting(vec3 position, float density, float pixelFootprint) {
    float densityAlongLightRay = traceLightDensity(position, pixelFootprint);

    float heightFraction = position.y + 0.5;
    float scaledDensityAlongLightRay = extinction * densityScale * densityAlongLightRay;

    // Frostbite 5.8 / Wrenninge multi-scattering octave approximation:
    // L_multiscat = sum_{n=0}^{N-1} a^n * p(g * c^n, mu) * exp(-tau * b^n), with a <= b
    float scatteredEnergy = 0.0;
    for (int n = 0; n < MAX_SCATTER_OCTAVES; ++n) {
        if (n >= g_scatterOctaves) break;
        scatteredEnergy += g_octavePhase[n] * exp(-scaledDensityAlongLightRay * g_octaveExtinction[n]);
    }

    float heightExponent = mix(0.5, heightExponentTop, saturate(remap(heightFraction, 0.3, 0.85, 0.0, 1.0)));
    float depthProbability = 0.05 + pow(max(density, 0.0), heightExponent);
    float inScatterProbability = depthProbability;
    if (useVerticalProbability) {
        float verticalBase = saturate(remap(heightFraction, 0.07, 0.14, 0.1, 1.0));
        float verticalProbability = pow(verticalBase, 0.8);
        inScatterProbability *= verticalProbability;
    }
    vec3 directLight = lightColor * (scatteredEnergy * inScatterProbability * lightIntensity * g_sunHorizonVisibility);
    float ambientHeightFactor = mix(0.3, 1.0, heightFraction);
    vec3 ambientLight = mix(g_skyBottomAmbient, g_skyTopAmbient, heightFraction) * ambientHeightFactor;

    return directLight + ambientLight;
}

vec3 GetViewDir(vec2 screenUV) {
    vec2 screenNDC = screenUV * 2.0 - 1.0;
    vec4 viewPos = invProjection * vec4(screenNDC, 0.0, 1.0);
    vec3 viewDir = normalize(viewPos.xyz / viewPos.w);
    vec3 worldDir = normalize((invView * vec4(viewDir, 0.0)).xyz);
    return worldDir;
}

void main() {
    vec2 screenUV = (gl_FragCoord.xy - viewportRect.xy) / max(viewportRect.zw, vec2(1.0));
    vec3 rayOrigin = (inverseModel * vec4(cameraPos, 1.0)).xyz;
    vec3 worldRayDirection = GetViewDir(screenUV);
    vec3 rayDirection = (inverseModel * vec4(worldRayDirection, 0.0)).xyz;

    vec2 hit = calculateVolumeIntersection(rayOrigin, rayDirection);
    float t0 = max(hit.x, 0.0);
    float t1 = hit.y;
    if (t1 <= t0) discard;

    // Precompute per-fragment loop invariants
    g_pixelSizePerMeter = 2.0 * abs(invProjection[1][1]) / max(viewportRect.w, 1.0);
    g_normalizedWindDirection = length(windDirection) > EPSILON ? normalize(windDirection) : vec3(1.0, 0.0, 0.0);
    g_topShearDir = g_normalizedWindDirection * cloudTopOffset;
    vec3 windDriftDir = g_normalizedWindDirection + vec3(0.0, 0.1, 0.0);
    g_windVelocityOffset = windDriftDir * (time * windSpeed);
    g_noiseVelocityOffset = windDriftDir * (time * noiseSpeed);

    g_animatedCoverageBlend = cloudCoverageBlend;
    if (animateCoverageBlend) {
        float maxAmplitude = min(cloudCoverageBlend, 1.0 - cloudCoverageBlend);
        g_animatedCoverageBlend += sin(time * coverageBlendSpeed) * min(coverageBlendAmplitude, maxAmplitude);
    }

    g_lightDirWorld = length(lightDirection) > EPSILON ? normalize(lightDirection) : vec3(0.0, 1.0, 0.0);
    float sunElevationAngle = asin(clamp(g_lightDirWorld.y, -1.0, 1.0));
    g_sunHorizonVisibility = smoothstep(groundIntersectionAngle - 0.005, groundIntersectionAngle + 0.005, sunElevationAngle);
    g_lightDirLocal = (inverseModel * vec4(g_lightDirWorld, 0.0)).xyz;
    vec3 lightUp = abs(g_lightDirWorld.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    vec3 lightTangentWorld = normalize(cross(lightUp, g_lightDirWorld));
    vec3 lightBitangentWorld = cross(g_lightDirWorld, lightTangentWorld);
    g_lightTangentLocal = (inverseModel * vec4(lightTangentWorld, 0.0)).xyz;
    g_lightBitangentLocal = (inverseModel * vec4(lightBitangentWorld, 0.0)).xyz;

    g_skyTopAmbient = vec3(0.0);
    g_skyBottomAmbient = vec3(0.0);
    if (useSkyIBL) {
        vec3 skyZenith = sampleSkyIBL(vec3(0.0, 1.0, 0.0)) * skyIblScale;
        vec3 skyHorizon = 0.5 * (sampleSkyIBL(vec3(1.0, 0.0, 0.0)) + sampleSkyIBL(vec3(-1.0, 0.0, 0.0))) * skyIblScale;
        g_skyTopAmbient = skyZenith / PI;
        g_skyBottomAmbient = skyHorizon * 0.45 / PI;
    }

    float mu = clamp(dot(g_lightDirWorld, worldRayDirection), -1.0, 1.0);
    g_scatterOctaves = clamp(multiScatterOctaves, 1, MAX_SCATTER_OCTAVES);
    float scatterB = clamp(multiScatterExtinction, 0.05, 1.0);
    float scatterA = clamp(multiScatterAttenuation, 0.0, scatterB);
    float scatterC = clamp(multiScatterEccentricity, 0.0, 1.0);
    float silverG = 0.99 - silverSpread;
    float aPow = 1.0;
    float bPow = 1.0;
    float cPow = 1.0;
    for (int n = 0; n < MAX_SCATTER_OCTAVES; ++n) {
        float basePhase = henyeyGreenstein(phaseG * cPow, mu);
        float silverPhase = silverIntensity * henyeyGreenstein(silverG * cPow, mu);
        g_octavePhase[n] = aPow * max(basePhase, silverPhase);
        g_octaveExtinction[n] = bPow;
        aPow *= scatterA;
        bPow *= scatterB;
        cPow *= scatterC;
    }

    int maxPrimarySteps = max(primarySteps, 1);
    float invMaxSteps = 1.0 / float(maxPrimarySteps);
    float rayLength = t1 - t0;
    g_volumeHeight = max(length(model[1].xyz), 1.0);
    float uniformStep = rayLength * invMaxSteps;
    float nearStep = min(uniformStep, g_volumeHeight * invMaxSteps * 1.5);
    float linearSpan = nearStep * float(maxPrimarySteps);
    float quadraticSpan = max(rayLength - linearSpan, 0.0);

    float ign = interleavedGradientNoise(gl_FragCoord.xy);
    float temporalJitter = fract(ign + float(frameIndex % 64) * 0.61803399);
    float rayOffset = mix(0.5, temporalJitter, rayJitterStrength);
    float s = EMPTY_STEP_MULTIPLIER * rayOffset;

    float transmittance = 1.0;
    vec3 radiance = vec3(0.0);
    float weightedDistance = 0.0;
    float distanceWeight = 0.0;

    bool inCloud = false;
    int zeroDensitySteps = 0;
    int maxIterations = maxPrimarySteps * 2;

    for (int i = 0; i < maxIterations; ++i)
    {
        if (s >= float(maxPrimarySteps)) break;
        float u = s * invMaxSteps;
        float t = t0 + u * (linearSpan + quadraticSpan * u);
        float uNext = min((s + 1.0) * invMaxSteps, 1.0);
        float tNext = t0 + uNext * (linearSpan + quadraticSpan * uNext);
        float stepSize = tNext - t;
        if (stepSize <= EPSILON) break;

        vec3 position = rayOrigin + rayDirection * t;
        float pixelFootprint = max(t * g_pixelSizePerMeter, 1.0);

        if (!inCloud) {
            // Use screen-space pixel footprint LOD (lodBias = 0) so cheapDensity stays a conservative upper bound
            float cheapDensity = sampleCloudDensity(position, pixelFootprint, true, 0.0);
            if (cheapDensity > 0.0) {
                inCloud = true;
                zeroDensitySteps = 0;
                s = max(rayOffset, s - (EMPTY_STEP_MULTIPLIER - 1.0));
                continue;
            }
            s += EMPTY_STEP_MULTIPLIER;
        } else {
            float density = sampleCloudDensity(position, pixelFootprint, false, 0.0);
            if (density > 0.0) {
                zeroDensitySteps = 0;
                float sampleSigmaE = max(extinction * densityScale * density, EPSILON);
                float sampleSigmaS = sampleSigmaE;
                float sampleT = exp(-sampleSigmaE * stepSize);
                vec3 luminance = evaluateNubisLighting(position, density, pixelFootprint) * sampleSigmaS;
                float sampleWeight = transmittance * (1.0 - sampleT);
                weightedDistance += t * sampleWeight;
                distanceWeight += sampleWeight;
                radiance += transmittance * (luminance - luminance * sampleT) / sampleSigmaE;
                transmittance *= sampleT;
                if (transmittance < transmittanceCutoff) break;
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
    if (useAerialPerspective && aerialPerspectiveMaxDistance > 0.0 && distanceWeight > EPSILON) {
        float effectiveDistance = weightedDistance / distanceWeight * max(aerialPerspectiveDistanceScale, 0.0);
        float sliceCount = float(max(aerialPerspectiveSliceCount, 1));
        float firstSlice = 0.5 / sliceCount;
        float slice = sqrt(clamp(effectiveDistance / aerialPerspectiveMaxDistance, 0.0, 1.0));
        vec4 aerialPerspective = texture(aerialPerspectiveVolume, vec3(screenUV, clamp(slice, firstSlice, 1.0 - firstSlice)));
        float firstSliceDepth = aerialPerspectiveMaxDistance * firstSlice * firstSlice;
        aerialPerspective *= clamp(effectiveDistance / max(firstSliceDepth, EPSILON), 0.0, 1.0);
        radiance = radiance * (1.0 - aerialPerspective.a) + aerialPerspective.rgb * alpha;
    }
    float opacity = clamp(cloudOpacity, 0.0, 1.0);
    vec3 outputRadiance = outputLinear ? radiance : ApplyToneMapping(radiance);
    FragColor = vec4(outputRadiance * opacity, alpha * opacity);
}
