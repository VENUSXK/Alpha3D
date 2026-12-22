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
    float coronaStrength;
    float multiScatteringFactor;
    int useMultiScatteringLUT;
    int _skyPad0;
    int _skyPad1;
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
A3_TEX(4) Sampler2D multiScatteringLUT;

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
    return transmittanceLUT.SampleLevel(uv, 0.0).rgb;
}

float3 SampleMultiScatteringLUT(float radius, float sunZenithCos) {
    float u = clamp(sunZenithCos * 0.5 + 0.5, 0.0, 1.0);
    float v = clamp((radius - g_sky.planetRadius) / max(g_sky.atmosphereRadius - g_sky.planetRadius, 1.0), 0.0, 1.0);
    float2 uv = float2(fromUnitToSubUvs(u, 32.0), fromUnitToSubUvs(v, 32.0));
    return multiScatteringLUT.SampleLevel(uv, 0.0).rgb;
}

float CornetteShanksMiePhase(float mu, float g) {
    const float PI = 3.14159265359;
    float g2 = g * g;
    float oneMinusG = 1.0 - g;
    float denom = oneMinusG * oneMinusG + 2.0 * g * max(1.0 - mu, 0.0);
    return 3.0 * (1.0 - g2) * (1.0 + mu * mu) /
        (8.0 * PI * (2.0 + g2) * pow(max(denom, 1e-6), 1.5));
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
    bool isPrimarySun = (dot(sourceDir, normalize(g_sky.lightDirection)) > 0.999);
    if (isPrimarySun && g_push.mode == 0 && g_sky.useSkyViewLUT != 0 && g_sky.useVolumeShadow == 0 && viewHeight < g_sky.atmosphereRadius && maxDistance >= 1e20) {
        float3 upVector = normalize(rayOrigin);
        float viewZenithCosAngle = dot(rayDirection, upVector);
        float3 sideVector = cross(upVector, rayDirection);
        float sideLen = length(sideVector);
        sideVector = (sideLen > 1e-6) ? (sideVector / sideLen) : float3(1.0, 0.0, 0.0);
        float3 forwardVector = normalize(cross(sideVector, upVector));

        float2 lightOnPlane = float2(dot(g_sky.lightDirection, forwardVector), dot(g_sky.lightDirection, sideVector));
        float planeLen = length(lightOnPlane);
        lightOnPlane = (planeLen > 1e-6) ? (lightOnPlane / planeLen) : float2(1.0, 0.0);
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
    if (!isPrimarySun && g_push.mode == 0) {
        viewSampleCount = min(viewSampleCount, 16);
    }
    int lightSampleCount = max(g_sky.lightSteps, 1);

    float3 opticalDepth = float3(0.0);
    float3 totalRayleigh = float3(0.0);
    float3 totalMie = float3(0.0);
    float3 totalMultiScatter = float3(0.0);

    const float PI = 3.14159265359;
    float mu = dot(rayDirection, sourceDir);
    float mu2 = mu * mu;
    float coronaMix = clamp(g_sky.coronaStrength, 0.0, 0.5);

    float rayleighPhase = 3.0 * (1.0 + mu2) / (16.0 * PI);
    float primaryMiePhase = CornetteShanksMiePhase(mu, clamp(g_sky.mieG, 0.0, 0.95));
    // Never bake the ultra-sharp g2=0.985 diffraction lobe into low-res LUTs:
    // - mode 2 (SkyViewLUT 192x108): store (1 - coronaMix) * primaryMiePhase; full-res SingleScattering adds the analytic g2=0.985 lobe.
    // - mode 3 (AerialPerspective3D 32x32x32): use smooth primary Mie lobe only (capped at g<=0.8) so a single 32x32 frustum texel never creates a glowing screen-aspect rectangle over clouds/terrain.
    float miePhase;
    if (g_push.mode == 2) {
        miePhase = primaryMiePhase * (1.0 - coronaMix);
    } else if (g_push.mode == 3) {
        miePhase = CornetteShanksMiePhase(mu, clamp(g_sky.mieG, 0.0, 0.8));
    } else {
        miePhase = lerp(primaryMiePhase, CornetteShanksMiePhase(mu, 0.985), coronaMix);
    }

    bool useMS = (g_sky.useMultiScatteringLUT != 0 && g_sky.multiScatteringFactor > 0.0 && g_push.mode != 4);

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

        if (useMS) {
            float3 ms = SampleMultiScatteringLUT(radius, zenithCos) * g_sky.multiScatteringFactor;
            float3 sigmaS = g_sky.rayleighBeta * localDensity.x + g_sky.mieBeta * localDensity.y;
            totalMultiScatter += viewTransmittance * ms * sigmaS;
        }
    }

    result.transmittance = exp(-Extinction(opticalDepth));
    result.scatteredLight = (rayleighPhase * g_sky.rayleighBeta * totalRayleigh + miePhase * g_sky.mieBeta * totalMie + totalMultiScatter) * sourceColor * sourceIntensity;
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
        if (hasSun && g_push.isIBLBake == 0 && g_sky.sunDiskIntensity > 0.0) {
            // UE5 GetLightDiskLuminance: real 0.27 deg half-angle sun disk with 1-px fwidth AA,
            // outer-space unattenuated baseColor, attenuated ONCE by viewTransmittance below.
            // Use chord length instead of acos(dot) to avoid float32 precision loss near cos(0.27 deg) = 0.999989.
            float sunAngle = 2.0 * asin(clamp(0.5 * length(viewDirection - sunDirection), 0.0, 1.0));
            float halfAngle = max(g_sky.sunDiskAngularRadius, 0.001);
            float aaWidth = max(fwidth(sunAngle), 0.00025);
            float diskMask = 1.0 - smoothstep(halfAngle - aaWidth, halfAngle + aaWidth, sunAngle);
            if (diskMask > 0.0) {
                sceneColor += g_sky.lightColor * (diskMask * g_sky.sunDiskIntensity);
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

        // Full-resolution analytic Dual-Lobe Mie forward diffraction corona (g2 = 0.985)
        // when sampling SkyViewLUT (avoids 192x108 LUT aliasing while remaining strictly physical & O(1))
        float coronaMix = clamp(g_sky.coronaStrength, 0.0, 0.5);
        if (g_sky.useMie != 0 && g_sky.useSkyViewLUT != 0 && g_sky.useVolumeShadow == 0 && coronaMix > 0.0 && planetHit.y <= 0.0 && g_push.isIBLBake == 0) {
            float muSun = clamp(dot(viewDirection, sunDirection), -1.0, 1.0);
            float viewZenithCos = clamp(dot(viewDirection, normalize(atmosphereCamera)), 0.0, 1.0);
            float airmass = min(1.0 / max(viewZenithCos, 0.05), 16.0);
            float viewAlt = max(length(atmosphereCamera) - g_sky.planetRadius, 0.0);
            float mieOpticalDepth = exp(-viewAlt / max(g_sky.mieHeight, 1.0)) * g_sky.mieHeight * airmass;
            float sharpMiePhase = CornetteShanksMiePhase(muSun, 0.985);
            scatteredLight += (coronaMix * sharpMiePhase) * g_sky.mieBeta * mieOpticalDepth * viewTransmittance * g_sky.lightColor * g_sky.lightIntensity;
        }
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

float4 computeMultiScatteringLUT(float2 screenUV) {
    // Hillaire (EGSR 2020) 32x32 Multi-Scattering LUT:
    // Integrates isotropic 2nd-order scattering & transfer factor over 64 uniform Fibonacci sphere directions
    // and sums the infinite-order geometric series Psi_ms = L_2nd / (1 - f_ms).
    const float PI = 3.14159265359;
    const float GOLDEN_ANGLE = 2.399963229728653;
    const float ISOTROPIC_PHASE = 1.0 / (4.0 * PI);
    const int NUM_DIRECTIONS = 64;
    const int NUM_STEPS = 20;
    const float3 GROUND_ALBEDO = float3(0.3, 0.3, 0.3);

    float u = fromSubUvsToUnit(screenUV.x, 32.0);
    float v = fromSubUvsToUnit(screenUV.y, 32.0);
    float sunZenithCos = u * 2.0 - 1.0;
    float sunZenithSin = sqrt(max(1.0 - sunZenithCos * sunZenithCos, 0.0));
    float3 sunDir = float3(sunZenithSin, sunZenithCos, 0.0);

    float viewRadius = g_sky.planetRadius + clamp(v, 0.0, 1.0) * (g_sky.atmosphereRadius - g_sky.planetRadius);
    viewRadius = clamp(viewRadius, g_sky.planetRadius + 1.0, g_sky.atmosphereRadius - 1.0);
    float3 rayOrigin = float3(0.0, viewRadius, 0.0);

    float3 lumSum = float3(0.0);
    float3 fmsSum = float3(0.0);

    for (int d = 0; d < NUM_DIRECTIONS; ++d) {
        float z = 1.0 - 2.0 * (float(d) + 0.5) / float(NUM_DIRECTIONS);
        float rXY = sqrt(max(1.0 - z * z, 0.0));
        float phi = float(d) * GOLDEN_ANGLE;
        float3 rayDir = float3(rXY * cos(phi), z, rXY * sin(phi));

        float2 atmoHit = RaySphereIntersect(rayOrigin, rayDir, g_sky.atmosphereRadius);
        if (atmoHit.y <= 0.0) continue;
        float2 planetHit = RaySphereIntersect(rayOrigin, rayDir, g_sky.planetRadius);
        bool hitsGround = (planetHit.y > 0.0 && planetHit.x >= 0.0);
        float tMax = hitsGround ? planetHit.x : atmoHit.y;
        float dt = tMax / float(NUM_STEPS);

        float3 throughput = float3(1.0);
        float3 rayLum = float3(0.0);
        float3 rayFms = float3(0.0);

        for (int s = 0; s < NUM_STEPS; ++s) {
            float t = (float(s) + 0.5) * dt;
            float3 samplePos = rayOrigin + rayDir * t;
            float r = length(samplePos);
            float3 density = AtmosphereDensity(max(r - g_sky.planetRadius, 0.0));
            float3 sigmaS = g_sky.rayleighBeta * density.x + g_sky.mieBeta * density.y;
            float3 sigmaT = Extinction(density);
            float3 stepTrans = exp(-sigmaT * dt);
            float3 sInt = (float3(1.0) - stepTrans) / max(sigmaT, float3(1e-7));

            rayFms += throughput * sigmaS * sInt;

            float2 sunGroundHit = RaySphereIntersect(samplePos, sunDir, g_sky.planetRadius);
            if (sunGroundHit.y <= 0.0) {
                float sampleSunCos = dot(samplePos / r, sunDir);
                float3 sunTrans = SampleTransmittanceLUT(r, sampleSunCos);
                rayLum += throughput * (sigmaS * ISOTROPIC_PHASE * sunTrans) * sInt;
            }
            throughput *= stepTrans;
        }

        if (hitsGround) {
            float3 hitPos = rayOrigin + rayDir * tMax;
            float3 groundN = normalize(hitPos);
            float nDotL = max(dot(groundN, sunDir), 0.0);
            if (nDotL > 0.0) {
                float3 groundTrans = SampleTransmittanceLUT(g_sky.planetRadius + 1.0, nDotL);
                rayLum += throughput * (GROUND_ALBEDO / PI) * nDotL * groundTrans;
            }
        }

        lumSum += rayLum;
        fmsSum += rayFms;
    }

    float invN = 1.0 / float(NUM_DIRECTIONS);
    float3 lumAvg = lumSum * invN;
    float3 fmsAvg = fmsSum * invN;
    float3 psiMs = lumAvg / max(float3(1.0) - fmsAvg, float3(0.05));
    return float4(max(psiMs, float3(0.0)), 1.0);
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    FullscreenVSOutput o = EvalFullscreenTriangle(vertexID);
    // Place sky draw at NDC far plane (z = 1.0) so hardware Early-Z skips pixels occluded by opaque geometry
    if (g_push.mode == 0 && g_push.isIBLBake == 0) {
        o.svPosition.z = 1.0;
    }
    return o;
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    switch (g_push.mode) {
        case 0:  return SingleScattering(input.screenUV);
        case 1:  return computeTransmittanceLUT(input.screenUV);
        case 2:  return computeSkyViewLUT(input.screenUV);
        case 3:  return computeAerialPerspectiveVolume(input.screenUV);
        case 4:  return computeMultiScatteringLUT(input.screenUV);
        default: return float4(0.0, 0.0, 0.0, 1.0);
    }
}
