#version 460 core

#include "common/cloud_shadow.glsl"

in vec2 screenUV;
out vec4 FragColor;

uniform mat4 invProjection;
uniform mat4 invView;
uniform vec3 cameraPos;

uniform bool enableSunGodRays;
uniform vec3 lightDirection;
uniform vec3 lightColor;
uniform float lightIntensity;

uniform sampler2D sceneDepthTex;
uniform bool hasSceneDepth;

uniform bool useTerrainVolumeShadow;
uniform sampler2DShadow terrainShadowMap;
uniform mat4 terrainShadowViewProjection;

uniform float godRayDensity;
uniform float godRayAnisotropy;
uniform float godRayMaxDistance;
uniform float godRayHeightFalloff;
uniform float cloudBottomY;
uniform int frameIndex;

// Volumetric spotlight beams (flood lights with rectangular Barn Doors)
const int MAX_SPOT_LIGHTS = 3;
uniform int spotLightCount;
uniform vec3 spotLightPositions[MAX_SPOT_LIGHTS];
uniform vec3 spotLightRights[MAX_SPOT_LIGHTS];
uniform vec3 spotLightUps[MAX_SPOT_LIGHTS];
uniform vec3 spotLightDirections[MAX_SPOT_LIGHTS];
uniform vec3 spotLightBarnTan[MAX_SPOT_LIGHTS]; // (tan(barnAngleX), tan(barnAngleY), barnSoftness)
uniform vec3 spotLightSizes[MAX_SPOT_LIGHTS];   // (width, height, 0)
uniform vec3 spotLightColors[MAX_SPOT_LIGHTS];
uniform float spotLightIntensities[MAX_SPOT_LIGHTS];
uniform float spotLightRanges[MAX_SPOT_LIGHTS];
uniform float spotLightBeamStrengths[MAX_SPOT_LIGHTS];
uniform bool useSpotShadows;
uniform sampler2DArray spotShadowMap;
uniform mat4 spotShadowViewProjections[MAX_SPOT_LIGHTS];

const float PI = 3.14159265359;
const int GOD_RAY_STEPS = 32;
const int SPOT_BEAM_STEPS = 24;

float henyeyGreenstein(float g, float mu) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * mu, 1e-4), 1.5));
}

vec3 GetViewDir(vec2 uv) {
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 viewPos = invProjection * vec4(ndc, 0.0, 1.0);
    vec3 viewDir = normalize(viewPos.xyz / viewPos.w);
    return normalize((invView * vec4(viewDir, 0.0)).xyz);
}

float SampleSpotVolumeShadow(int index, vec3 worldPos) {
    if (!useSpotShadows) return 1.0;
    vec4 sp = spotShadowViewProjections[index] * vec4(worldPos, 1.0);
    if (sp.w <= 0.0) return 0.0;
    vec3 sc = sp.xyz / sp.w * 0.5 + 0.5;
    if (any(lessThan(sc.xy, vec2(0.0))) || any(greaterThan(sc.xy, vec2(1.0)))) return 0.0;
    if (sc.z <= 0.0 || sc.z >= 1.0) return 0.0;
    float mapDepth = texture(spotShadowMap, vec3(sc.xy, float(index))).r;
    return (sc.z - 0.0005 <= mapDepth) ? 1.0 : 0.0;
}

void main() {
    vec3 worldRayDir = GetViewDir(screenUV);
    vec3 sunDir = normalize(lightDirection);

    float sceneDist = max(godRayMaxDistance, 1.0);
    if (hasSceneDepth) {
        float depth = texture(sceneDepthTex, screenUV).r;
        if (depth < 0.99999) {
            vec4 clipPos = vec4(screenUV * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
            vec4 viewPos = invProjection * clipPos;
            vec3 viewP = viewPos.xyz / viewPos.w;
            sceneDist = min(sceneDist, length(viewP));
        }
    }

    // WsfBDf-style spatiotemporal jitter: IGN + Golden Ratio frame rotation
    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float jitter = fract(ign + float(frameIndex % 64) * 0.61803399);

    vec3 inScatter = vec3(0.0);
    float transmittance = 1.0;
    float heightFalloff = max(godRayHeightFalloff, 1.0);

    // 1) Sun + Cloud volumetric god rays (only integrate air below cloudBottomY so rays never pierce through clouds)
    if (enableSunGodRays && godRayDensity > 0.0) {
        float minDist = 0.0;
        float maxDist = sceneDist;
        if (cameraPos.y < cloudBottomY) {
            if (worldRayDir.y > 0.001) {
                maxDist = min(maxDist, (cloudBottomY - cameraPos.y) / worldRayDir.y);
            }
        } else {
            if (worldRayDir.y < -0.001) {
                minDist = (cloudBottomY - cameraPos.y) / worldRayDir.y;
            } else {
                maxDist = 0.0;
            }
        }

        float marchLen = maxDist - minDist;
        if (marchLen > 1.0) {
            float mu = clamp(dot(worldRayDir, sunDir), -1.0, 1.0);
            float phase = henyeyGreenstein(clamp(godRayAnisotropy, 0.0, 0.95), mu);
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
                vec3 worldPos = cameraPos + worldRayDir * tMid;

                float belowCloudFade = smoothstep(cloudBottomY, cloudBottomY - 150.0, worldPos.y);
                float fogDensity = godRayDensity * exp(-max(worldPos.y, 0.0) / heightFalloff) * belowCloudFade;
                if (fogDensity <= 1e-7) continue;

                float visibility = SampleCloudShadow(worldPos);
                if (useTerrainVolumeShadow) {
                    vec4 sp = terrainShadowViewProjection * vec4(worldPos, 1.0);
                    vec3 sc = sp.xyz / sp.w * 0.5 + 0.5;
                    if (!any(lessThan(sc, vec3(0.0))) && !any(greaterThan(sc, vec3(1.0)))) {
                        visibility *= texture(terrainShadowMap, vec3(sc.xy, sc.z - 0.0001));
                    }
                }

                float sigmaE = fogDensity;
                float sigmaS = fogDensity;
                vec3 S = lightColor * (lightIntensity * phase * visibility * sigmaS);
                float stepT = exp(-sigmaE * dt);
                vec3 Sint = (S - S * stepT) / max(sigmaE, 1e-7);

                inScatter += transmittance * Sint;
                transmittance *= stepT;
                if (transmittance < 0.01) break;
            }
        }
    }

    // 2) Near-field volumetric spotlight cones (flood lights) with real 3D shadow cutouts
    int activeSpots = min(spotLightCount, MAX_SPOT_LIGHTS);
    if (activeSpots > 0) {
        float spotMaxDist = min(sceneDist, 260.0);
        if (spotMaxDist > 0.5) {
            float invSpotSteps = 1.0 / float(SPOT_BEAM_STEPS);
            float baseFog = max(godRayDensity, 0.00004) * 3.5;

            for (int i = 0; i < SPOT_BEAM_STEPS; ++i) {
                float u0 = (float(i) + jitter) * invSpotSteps;
                float u1 = min((float(i + 1) + jitter) * invSpotSteps, 1.0);
                if (u0 >= 1.0) break;

                float t0 = spotMaxDist * (0.35 * u0 + 0.65 * u0 * u0);
                float t1 = spotMaxDist * (0.35 * u1 + 0.65 * u1 * u1);
                float dt = t1 - t0;
                if (dt <= 0.01) continue;

                float tMid = 0.5 * (t0 + t1);
                vec3 worldPos = cameraPos + worldRayDir * tMid;

                for (int s = 0; s < MAX_SPOT_LIGHTS; ++s) {
                    if (s >= activeSpots) break;
                    if (spotLightIntensities[s] <= 0.0 || spotLightBeamStrengths[s] <= 0.0) continue;

                    vec3 toLight = spotLightPositions[s] - worldPos;
                    float dist2 = dot(toLight, toLight);
                    float dist = sqrt(max(dist2, 1e-5));
                    float range = max(spotLightRanges[s], 1.0);
                    if (dist >= range) continue;

                    // Rectangular Barn Doors volumetric frustum starting from (width x height) emitter face
                    vec3 localOffset = worldPos - spotLightPositions[s];
                    float z = dot(localOffset, spotLightDirections[s]);
                    if (z <= 0.01) continue;

                    vec3 barn = spotLightBarnTan[s];
                    float halfW = spotLightSizes[s].x * 0.5 + z * barn.x;
                    float halfH = spotLightSizes[s].y * 0.5 + z * barn.y;
                    float lx = abs(dot(localOffset, spotLightRights[s]));
                    float ly = abs(dot(localOffset, spotLightUps[s]));
                    float softX = max(halfW * barn.z, 0.05);
                    float softY = max(halfH * barn.z, 0.05);
                    float spotFactor = (1.0 - smoothstep(halfW - softX, halfW, lx))
                                     * (1.0 - smoothstep(halfH - softY, halfH, ly));
                    if (spotFactor <= 0.0) continue;

                    vec3 lightDir = toLight / dist;
                    float ratio = dist / range;
                    float ratio2 = ratio * ratio;
                    float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
                    window *= window;

                    float shadow = SampleSpotVolumeShadow(s, worldPos);
                    if (shadow <= 0.001) continue;

                    float muSpot = clamp(dot(worldRayDir, lightDir), -1.0, 1.0);
                    float phaseSpot = mix(1.0 / (4.0 * PI), henyeyGreenstein(0.6, muSpot), 0.7);
                    float attenuation = (window * spotFactor) / (dist2 + 2.0);
                    vec3 beamLight = spotLightColors[s] * (spotLightIntensities[s] * spotLightBeamStrengths[s] * attenuation * shadow * phaseSpot);
                    inScatter += beamLight * baseFog * dt;
                }
            }
        }
    }

    FragColor = vec4(inScatter, transmittance);
}
