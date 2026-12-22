#include "platform.slang"
import fullscreen;
import cloud_shadow_sampling;

struct SkyAtmosphereUBO {
    float4x4 invProjection;
    float4x4 invView;
    float4x4 shadowViewProjection;
    CloudShadowCSMParams cloudShadow;
    float3 cameraPos;
    float cameraHeight;
    float3 lightDirection;
    float lightIntensity;
    float3 lightColor;
    float planetRadius;
    float3 moonDirection;
    float moonIntensity;
    float3 moonColor;
    float atmosphereRadius;
    float3 rayleighBeta;
    float rayleighHeight;
    float3 mieBeta;
    float mieHeight;
    float3 absorptionBeta;
    float absorptionHeight;
    float absorptionFalloff;
    float mieG;
    float exposure;
    float gamma;
    int primarySteps;
    int lightSteps;
    int transmittanceLUTSteps;
    int aerialPerspectiveSliceCount;
    float aerialPerspectiveMaxDistance;
    int aerialPerspectiveSteps;
    int useRayleigh;
    int useMie;
    int useAbsorption;
    int useTransmittanceLUT;
    int useSkyViewLUT;
    int enableMoon;
    int useVolumeShadow;
    float sunDiskAngularRadius;
    float sunDiskIntensity;
    float sunHaloIntensity;
};

struct SkyPushData {
    int mode;
    int sliceId;
    int outputLinear;
    int isIBLBake;
};

A3_UBO(1) ConstantBuffer<SkyAtmosphereUBO> g_sky;
A3_PUSH_CONSTANT ConstantBuffer<SkyPushData> g_push;

A3_TEX(0) Sampler2D transmittanceLUT;
A3_TEX(1) Sampler2D skyViewLUT;
A3_TEX(2) Sampler2DShadow shadowMap;
A3_TEX(3) Sampler2DArray cloudShadowMap;

struct SingleScatteringResult {
    float3 scatteredLight;
    float3 transmittance;
};

float GetVolumeShadow(float3 samplePosition) {
    if (g_sky.useVolumeShadow == 0 || (g_push.mode != 0 && g_push.mode != 3)) return 1.0;
    float3 worldPosition = samplePosition - float3(0.0, g_sky.planetRadius + max(g_sky.cameraPos.y, 1.0) - g_sky.cameraPos.y, 0.0);
    float shadow = 1.0;
    float4 shadowPosition = mul(g_sky.shadowViewProjection, float4(worldPosition, 1.0));
    float3 shadowNdc = shadowPosition.xyz / shadowPosition.w;
    float3 shadowCoordinates = float3(shadowNdc.xy * 0.5 + 0.5, shadowNdc.z);
    if (!any(shadowCoordinates < float3(0.0)) && !any(shadowCoordinates > float3(1.0))) {
        shadow *= shadowMap.SampleCmp(shadowCoordinates.xy, shadowCoordinates.z - 0.00002);
    }
    shadow *= SampleCloudShadow(g_sky.cloudShadow, cloudShadowMap, worldPosition);
    return shadow;
}

float3 GetViewDir(float2 screenUV) {
    float2 screenNDC = screenUV * 2.0 - 1.0;
    float4 viewPos = mul(g_sky.invProjection, float4(screenNDC, 0.0, 1.0));
    float3 viewDir = normalize(viewPos.xyz / viewPos.w);
    float3 worldDir = normalize(mul(g_sky.invView, float4(viewDir, 0.0)).xyz);
    return worldDir;
}

float3 AtmosphereDensity(float height) {
    float2 particleDensity = exp(-height / float2(g_sky.rayleighHeight, g_sky.mieHeight));
    float ozoneOffset = (g_sky.absorptionHeight - height) / g_sky.absorptionFalloff;
    float ozoneDensity = particleDensity.x / (ozoneOffset * ozoneOffset + 1.0);
    return float3(
        g_sky.useRayleigh != 0 ? particleDensity.x : 0.0,
        g_sky.useMie != 0 ? particleDensity.y : 0.0,
        g_sky.useAbsorption != 0 ? ozoneDensity : 0.0
    );
}

float3 Extinction(float3 opticalDepth) {
    return g_sky.rayleighBeta * opticalDepth.x + g_sky.mieBeta * opticalDepth.y + g_sky.absorptionBeta * opticalDepth.z;
}

float2 RaySphereIntersect(float3 origin, float3 direction, float radius) {
    float b = 2.0 * dot(direction, origin);
    float c = dot(origin, origin) - radius * radius;
    float discriminant = b * b - 4.0 * c;
    if (discriminant < 0.0) return float2(1e20, -1e20);
    float root = sqrt(discriminant);
    return float2((-b - root) * 0.5, (-b + root) * 0.5);
}

float fromSubUvsToUnit(float value, float resolution) {
    return clamp((value - 0.5 / resolution) * resolution / (resolution - 1.0), 0.0, 1.0);
}

float fromUnitToSubUvs(float value, float resolution) {
    return (value * (resolution - 1.0) + 0.5) / resolution;
}

void uvToSkyViewParams(out float viewZenithCos, out float lightViewCos, float viewHeight, float2 uv) {
    const float PI = 3.14159265359;
    uv = float2(fromSubUvsToUnit(uv.x, 192.0), fromSubUvsToUnit(uv.y, 108.0));
    uv.y = 1.0 - uv.y;

    float horizonDistance = sqrt(max(viewHeight * viewHeight - g_sky.planetRadius * g_sky.planetRadius, 0.0));
    float cosBeta = clamp(horizonDistance / viewHeight, 0.0, 1.0);
    float beta = acos(cosBeta);
    float zenithHorizonAngle = PI - beta;

    if (uv.y < 0.5) {
        float coord = 1.0 - 2.0 * uv.y;
        coord *= coord;
        coord = 1.0 - coord;
        viewZenithCos = cos(zenithHorizonAngle * coord);
    } else {
        float coord = uv.y * 2.0 - 1.0;
        coord *= coord;
        viewZenithCos = cos(zenithHorizonAngle + beta * coord);
    }

    float coord = uv.x;
    coord *= coord;
    lightViewCos = -(coord * 2.0 - 1.0);
}

float2 skyViewLutParamsToUv(float viewZenithCos, float lightViewCos, float viewHeight, bool intersectGround) {
    const float PI = 3.14159265359;
    float horizonDistance = sqrt(max(viewHeight * viewHeight - g_sky.planetRadius * g_sky.planetRadius, 0.0));
    float cosBeta = clamp(horizonDistance / viewHeight, 0.0, 1.0);
    float beta = acos(cosBeta);
    float zenithHorizonAngle = PI - beta;
    float viewZenithAngle = acos(clamp(viewZenithCos, -1.0, 1.0));

    float logicalV;
    if (intersectGround || viewZenithAngle >= zenithHorizonAngle) {
        float coord = sqrt(clamp((viewZenithAngle - zenithHorizonAngle) / max(beta, 1e-6), 0.0, 1.0));
        logicalV = 0.5 + 0.5 * coord;
    } else {
        float coord = sqrt(clamp(1.0 - viewZenithAngle / max(zenithHorizonAngle, 1e-6), 0.0, 1.0));
        logicalV = 0.5 * (1.0 - coord);
    }

    float logicalU = sqrt(clamp((1.0 - lightViewCos) * 0.5, 0.0, 1.0));
    return float2(fromUnitToSubUvs(logicalU, 192.0), fromUnitToSubUvs(1.0 - logicalV, 108.0));
}

void uvToTransmittanceParams(float2 uv, out float viewHeight, out float viewZenithCos) {
    float H = sqrt(max(g_sky.atmosphereRadius * g_sky.atmosphereRadius - g_sky.planetRadius * g_sky.planetRadius, 0.0));
    float rho = H * clamp(uv.y, 0.0, 1.0);
    viewHeight = sqrt(rho * rho + g_sky.planetRadius * g_sky.planetRadius);

    float dMin = g_sky.atmosphereRadius - viewHeight;
    float dMax = rho + H;
    float d = lerp(dMin, dMax, clamp(uv.x, 0.0, 1.0));

    if (d <= 1e-6) { viewZenithCos = 1.0; return; }
    viewZenithCos = (H * H - rho * rho - d * d) / (2.0 * viewHeight * d);
    viewZenithCos = clamp(viewZenithCos, -1.0, 1.0);
}

float2 transmittanceParamsToUv(float viewRadius, float viewZenithCos) {
    float H = sqrt(max(g_sky.atmosphereRadius * g_sky.atmosphereRadius - g_sky.planetRadius * g_sky.planetRadius, 0.0));
    float rho = sqrt(max(viewRadius * viewRadius - g_sky.planetRadius * g_sky.planetRadius, 0.0));
    float discriminant = viewRadius * viewRadius * (viewZenithCos * viewZenithCos - 1.0) + g_sky.atmosphereRadius * g_sky.atmosphereRadius;
    float distanceToTop = -viewRadius * viewZenithCos + sqrt(max(discriminant, 0.0));

    float dMin = g_sky.atmosphereRadius - viewRadius;
    float dMax = rho + H;
    float xMu = (distanceToTop - dMin) / max(dMax - dMin, 1e-6);
    float xR = rho / max(H, 1e-6);
    return clamp(float2(xMu, xR), float2(0.0), float2(1.0));
}

float3 transmittance(float viewRadius, float viewZenithCos, int sampleCount) {
    float rayLength = -viewRadius * viewZenithCos + sqrt(max(viewRadius * viewRadius * (viewZenithCos * viewZenithCos - 1.0) + g_sky.atmosphereRadius * g_sky.atmosphereRadius, 0.0));
    float stepLength = rayLength / float(sampleCount);
    float3 opticalDepth = float3(0.0);

    for (int i = 0; i < sampleCount; ++i) {
        float distanceAlongRay = (float(i) + 0.5) * stepLength;
        float sampleRadius = sqrt(max(viewRadius * viewRadius + distanceAlongRay * distanceAlongRay + 2.0 * viewRadius * viewZenithCos * distanceAlongRay, g_sky.planetRadius * g_sky.planetRadius));
        opticalDepth += AtmosphereDensity(sampleRadius - g_sky.planetRadius) * stepLength;
    }

    return exp(-max(Extinction(opticalDepth), float3(0.0)));
}

float3 SampleTransmittanceLUT(float radius, float zenithCos) {
    float2 uv = transmittanceParamsToUv(radius, zenithCos);
    return transmittanceLUT.Sample(uv).rgb;
}

SingleScatteringResult integrateAtmosphereScattering(
    float3 rayOrigin,
    float3 rayDirection,
    float maxDistance,
    float3 sourceDir,
    float3 sourceColor,
    float sourceIntensity
) {
    SingleScatteringResult result;
    result.scatteredLight = float3(0.0);
    result.transmittance = float3(1.0);

    float2 atmosphereHit = RaySphereIntersect(rayOrigin, rayDirection, g_sky.atmosphereRadius);
    if (atmosphereHit.x > atmosphereHit.y) return result;

    float viewHeight = length(rayOrigin);
    if (g_push.mode == 0 && g_sky.useSkyViewLUT != 0 && g_sky.useVolumeShadow == 0 && viewHeight < g_sky.atmosphereRadius && maxDistance >= 1e20) {
        float3 upVector = normalize(rayOrigin);
        float viewZenithCosAngle = dot(rayDirection, upVector);
        float3 sideVector = normalize(cross(upVector, rayDirection));
        float3 forwardVector = normalize(cross(sideVector, upVector));

        float2 lightOnPlane = float2(dot(g_sky.lightDirection, forwardVector), dot(g_sky.lightDirection, sideVector));
        lightOnPlane = normalize(lightOnPlane);
        float lightViewCosAngle = lightOnPlane.x;

        float2 skyViewUV = skyViewLutParamsToUv(viewZenithCosAngle, lightViewCosAngle, viewHeight, false);
        result.scatteredLight = skyViewLUT.Sample(skyViewUV).rgb;
        result.transmittance = (g_sky.useTransmittanceLUT != 0)
            ? SampleTransmittanceLUT(viewHeight, viewZenithCosAngle)
            : transmittance(viewHeight, viewZenithCosAngle, max(g_sky.lightSteps, 1));
        return result;
    }

    float rayStart = max(atmosphereHit.x, 0.0);
    float rayEnd = min(atmosphereHit.y, maxDistance);
    if (rayStart >= rayEnd) return result;

    int viewSampleCount = max(g_push.mode == 3 ? g_sky.aerialPerspectiveSteps : g_sky.primarySteps, 1);
    int lightSampleCount = max(g_sky.lightSteps, 1);

    float3 opticalDepth = float3(0.0);
    float3 totalRayleigh = float3(0.0);
    float3 totalMie = float3(0.0);

    const float PI = 3.14159265359;
    float mu = dot(rayDirection, sourceDir);
    float mu2 = mu * mu;
    float g2 = g_sky.mieG * g_sky.mieG;

    float rayleighPhase = 3.0 * (1.0 + mu2) / (16.0 * PI);
    float miePhase = 3.0 * (1.0 - g2) * (1.0 + mu2) / (8.0 * PI * (2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g_sky.mieG * mu, 1e-4), 1.5));

    for (int i = 0; i < viewSampleCount; ++i) {
        float segmentStart = float(i) / float(viewSampleCount);
        float segmentEnd = float(i + 1) / float(viewSampleCount);
        float sampleStart = lerp(rayStart, rayEnd, segmentStart * segmentStart);
        float sampleEnd = lerp(rayStart, rayEnd, segmentEnd * segmentEnd);
        float stepSize = sampleEnd - sampleStart;
        float rayPosition = (sampleStart + sampleEnd) * 0.5;

        float3 samplePosition = rayOrigin + rayDirection * rayPosition;
        float radius = length(samplePosition);
        float3 localDensity = AtmosphereDensity(max(radius - g_sky.planetRadius, 0.0)) * stepSize;
        opticalDepth += localDensity;

        float zenithCos = dot(samplePosition / radius, sourceDir);
        float3 viewTransmittance = exp(-Extinction(opticalDepth));
        float2 groundHit = RaySphereIntersect(samplePosition, sourceDir, g_sky.planetRadius);
        float3 lightTransmittance = float3(0.0);
        if (groundHit.y <= 0.0) {
            lightTransmittance = (g_sky.useTransmittanceLUT != 0)
                ? SampleTransmittanceLUT(radius, zenithCos)
                : transmittance(radius, zenithCos, lightSampleCount);
        }

        float sunVisibility = GetVolumeShadow(samplePosition);
        float3 attenuation = viewTransmittance * lightTransmittance * sunVisibility;
        totalRayleigh += localDensity.x * attenuation;
        totalMie += localDensity.y * attenuation;
    }

    result.transmittance = exp(-Extinction(opticalDepth));
    result.scatteredLight = (rayleighPhase * g_sky.rayleighBeta * totalRayleigh + miePhase * g_sky.mieBeta * totalMie) * sourceColor * sourceIntensity;
    return result;
}

float3 ApplyToneMapping(float3 color) {
    color = 1.0 - exp(-color * g_sky.exposure);
    return pow(max(color, float3(0.0)), float3(1.0 / g_sky.gamma));
}

float4 SingleScattering(float2 screenUV) {
    float3 viewDirection = GetViewDir(screenUV);
    float3 atmosphereCamera = float3(g_sky.cameraPos.x, g_sky.planetRadius + max(g_sky.cameraPos.y, 1.0), g_sky.cameraPos.z);
    float3 sunDirection = normalize(g_sky.lightDirection);
    float3 moonDir = normalize(g_sky.moonDirection);

    float2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, g_sky.planetRadius);
    float sceneDepth = 1e20;
    float3 sceneColor = float3(0.0);

    bool hasSun = (g_sky.lightIntensity > 0.0 && sunDirection.y > -0.18);
    bool hasMoon = (g_sky.enableMoon != 0 && g_sky.moonIntensity > 0.0 && moonDir.y > -0.18);

    if (planetHit.y > 0.0) {
        sceneDepth = max(planetHit.x, 0.0);
        float3 surfacePosition = atmosphereCamera + viewDirection * sceneDepth;
        float3 normal = normalize(surfacePosition);
        float diffuse = max(dot(normal, sunDirection), 0.0) * (hasSun ? 1.0 : 0.0)
                      + max(dot(normal, moonDir), 0.0) * (hasMoon ? 0.15 : 0.0);
        sceneColor = float3(0.008, 0.012, 0.006) * (0.04 + 0.25 * diffuse);
    } else {
        if (hasSun) {
            float sunCos = clamp(dot(viewDirection, sunDirection), -1.0, 1.0);
            if (g_push.isIBLBake != 0) {
                if (sunCos > 0.9997) {
                    sceneColor += g_sky.lightColor * 3.0;
                }
            } else {
                float sunAngle = acos(sunCos);
                float diskRadius = max(g_sky.sunDiskAngularRadius, 0.002);
                float edgeWidth = max(diskRadius * 0.14, 0.0008);
                float diskMask = 1.0 - smoothstep(diskRadius - edgeWidth, diskRadius + edgeWidth, sunAngle);
                if (diskMask > 0.0) {
                    float r = clamp(sunAngle / diskRadius, 0.0, 1.0);
                    float muLimb = sqrt(max(1.0 - r * r, 0.0));
                    float limbDarkening = 0.45 + 0.55 * pow(muLimb, 0.45);
                    sceneColor += g_sky.lightColor * (diskMask * limbDarkening * g_sky.sunDiskIntensity);
                }
                if (g_sky.sunHaloIntensity > 0.0) {
                    float angularRatio = sunAngle / diskRadius;
                    float innerCorona = exp(-angularRatio * 1.6) * 0.65;
                    float outerAureole = 1.0 / (1.0 + angularRatio * angularRatio * 0.35);
                    float haloFalloff = smoothstep(0.65, 1.0, sunCos);
                    sceneColor += g_sky.lightColor * (g_sky.sunHaloIntensity * (innerCorona + outerAureole * 0.35) * haloFalloff * 2.5);
                }
            }
        }
        if (hasMoon) {
            float moonCos = dot(viewDirection, moonDir);
            float moonDisk = smoothstep(0.99945, 0.99962, moonCos);
            if (moonDisk > 0.0) {
                float limb = sqrt(clamp((moonCos - 0.99945) / (1.0 - 0.99945), 0.0, 1.0));
                sceneColor += g_sky.moonColor * (moonDisk * (0.75 + 0.25 * limb) * max(g_sky.moonIntensity * 6.0, 2.0));
            }
        }
    }

    float3 scatteredLight = float3(0.0);
    float3 viewTransmittance = float3(1.0);
    bool hasTransmittance = false;

    if (hasSun) {
        SingleScatteringResult sunRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, sunDirection, g_sky.lightColor, g_sky.lightIntensity);
        scatteredLight += sunRes.scatteredLight;
        viewTransmittance = sunRes.transmittance;
        hasTransmittance = true;
    }
    if (hasMoon) {
        SingleScatteringResult moonRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, moonDir, g_sky.moonColor, g_sky.moonIntensity);
        scatteredLight += moonRes.scatteredLight;
        if (!hasTransmittance) {
            viewTransmittance = moonRes.transmittance;
            hasTransmittance = true;
        }
    }

    float3 color = scatteredLight + sceneColor * viewTransmittance;
    if (g_push.outputLinear == 0) color = ApplyToneMapping(color);
    return float4(color, 1.0);
}

float4 computeSkyViewLUT(float2 screenUV) {
    float viewHeight = clamp(g_sky.planetRadius + g_sky.cameraHeight + g_sky.cameraPos.y, g_sky.planetRadius + 1.0, g_sky.atmosphereRadius - 1.0);
    float viewZenithCos;
    float lightViewCos;
    uvToSkyViewParams(viewZenithCos, lightViewCos, viewHeight, screenUV);

    float sunZenithCos = clamp(normalize(g_sky.lightDirection).y, -1.0, 1.0);
    float3 sunDirection = normalize(float3(sqrt(max(1.0 - sunZenithCos * sunZenithCos, 0.0)), sunZenithCos, 0.0));
    float viewZenithSin = sqrt(max(1.0 - viewZenithCos * viewZenithCos, 0.0));
    float3 viewDirection = normalize(float3(viewZenithSin * lightViewCos, viewZenithCos, viewZenithSin * sqrt(max(1.0 - lightViewCos * lightViewCos, 0.0))));

    float3 atmosphereCamera = float3(0.0, viewHeight, 0.0);
    float2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, g_sky.planetRadius);
    float sceneDepth = 1e20;
    if (planetHit.y > 0.0)
        sceneDepth = max(planetHit.x, 0.0);

    SingleScatteringResult result = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, sunDirection, g_sky.lightColor, g_sky.lightIntensity);
    return float4(result.scatteredLight, 1.0);
}

float4 computeTransmittanceLUT(float2 screenUV) {
    int sampleCount = max(g_sky.transmittanceLUTSteps, 1);
    float viewRadius;
    float viewZenithCos;
    uvToTransmittanceParams(clamp(screenUV, float2(0.0), float2(1.0)), viewRadius, viewZenithCos);
    return float4(transmittance(viewRadius, viewZenithCos, sampleCount), 1.0);
}

float4 computeAerialPerspectiveVolume(float2 screenUV) {
    float3 viewDirection = GetViewDir(screenUV);
    float3 atmosphereCamera = float3(g_sky.cameraPos.x, g_sky.planetRadius + max(g_sky.cameraPos.y, 1.0), g_sky.cameraPos.z);
    float3 sunDirection = normalize(g_sky.lightDirection);
    float3 moonDir = normalize(g_sky.moonDirection);

    float slice = (float(g_push.sliceId) + 0.5) / float(max(g_sky.aerialPerspectiveSliceCount, 1));
    float maxDistance = max(g_sky.aerialPerspectiveMaxDistance, 0.0) * slice * slice;

    float2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, g_sky.planetRadius);
    if (planetHit.y > 0.0) maxDistance = min(maxDistance, max(planetHit.x, 0.0));

    bool hasSun = (g_sky.lightIntensity > 0.0 && sunDirection.y > -0.18);
    bool hasMoon = (g_sky.enableMoon != 0 && g_sky.moonIntensity > 0.0 && moonDir.y > -0.18);

    float3 scattered = float3(0.0);
    float3 viewTransmittance = float3(1.0);
    bool hasTrans = false;

    if (hasSun) {
        SingleScatteringResult sunRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, maxDistance, sunDirection, g_sky.lightColor, g_sky.lightIntensity);
        scattered += sunRes.scatteredLight;
        viewTransmittance = sunRes.transmittance;
        hasTrans = true;
    }
    if (hasMoon) {
        SingleScatteringResult moonRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, maxDistance, moonDir, g_sky.moonColor, g_sky.moonIntensity);
        scattered += moonRes.scatteredLight;
        if (!hasTrans) {
            viewTransmittance = moonRes.transmittance;
            hasTrans = true;
        }
    }

    float transmittanceAvg = dot(viewTransmittance, float3(1.0 / 3.0));
    return float4(scattered, clamp(1.0 - transmittanceAvg, 0.0, 1.0));
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    switch (g_push.mode) {
        case 0:  return SingleScattering(input.screenUV);
        case 1:  return computeTransmittanceLUT(input.screenUV);
        case 2:  return computeSkyViewLUT(input.screenUV);
        case 3:  return computeAerialPerspectiveVolume(input.screenUV);
        default: return float4(0.0, 0.0, 0.0, 1.0);
    }
}
