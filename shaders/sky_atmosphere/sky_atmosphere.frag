#version 330 core
#include "common/cloud_shadow.glsl"

uniform int sliceId;
uniform int aerialPerspectiveSliceCount;
uniform float aerialPerspectiveMaxDistance;

out vec4 FragColor;
in vec2 screenUV;
uniform bool outputLinear;

uniform vec3 cameraPos;
uniform mat4 invProjection;
uniform mat4 invView;

uniform bool useRayleigh;
uniform bool useMie;
uniform bool useAbsorption;

uniform bool useTransmittanceLUT;
uniform bool useSkyViewLUT;

uniform vec3 lightDirection;
uniform vec3 lightColor;
uniform float lightIntensity;

uniform bool enableMoon;
uniform vec3 moonDirection;
uniform vec3 moonColor;
uniform float moonIntensity;

uniform float cameraHeight;
uniform float planetRadius;
uniform float atmosphereRadius;

uniform vec3 rayleighBeta;
uniform vec3 mieBeta;
uniform vec3 absorptionBeta;

uniform float rayleighHeight;
uniform float mieHeight;

uniform float absorptionHeight;
uniform float absorptionFalloff;

uniform float mieG;

uniform float exposure;
uniform float gamma;

uniform int primarySteps;
uniform int lightSteps;
uniform int transmittanceLUTSteps;

uniform int MODE;
uniform sampler2D transmittanceLUT;
uniform sampler2D skyViewLUT;

struct SingleScatteringResult {
    vec3 scatteredLight;
    vec3 transmittance;
};

uniform bool useVolumeShadow;
uniform sampler2DShadow shadowMap;
uniform mat4 shadowViewProjection;

uniform int aerialPerspectiveSteps;

float GetVolumeShadow(vec3 samplePosition) {
    if (!useVolumeShadow || (MODE != 0 && MODE != 3)) return 1.0;
    vec3 worldPosition = samplePosition - vec3(0.0, planetRadius + max(cameraPos.y, 1.0) - cameraPos.y, 0.0);
    float shadow = 1.0;
    vec4 shadowPosition = shadowViewProjection * vec4(worldPosition, 1.0);
    vec3 shadowCoordinates = shadowPosition.xyz / shadowPosition.w * 0.5 + 0.5;
    if (!any(lessThan(shadowCoordinates, vec3(0.0))) && !any(greaterThan(shadowCoordinates, vec3(1.0)))) {
        shadow *= texture(shadowMap, vec3(shadowCoordinates.xy, shadowCoordinates.z - 0.00002));
    }
    shadow *= SampleCloudShadow(worldPosition);
    return shadow;
}

vec3 GetViewDir() {
    vec2 screenNDC = screenUV * 2.0 - 1.0;
    vec4 viewPos = invProjection * vec4(screenNDC, 0.0, 1.0);
    vec3 viewDir = normalize(viewPos.xyz / viewPos.w);
    vec3 worldDir = normalize((invView * vec4(viewDir, 0.0)).xyz);
    return worldDir;
}

vec3 AtmosphereDensity(float height) {
    vec2 particleDensity = exp(-height / vec2(rayleighHeight, mieHeight));
    float ozoneOffset = (absorptionHeight - height) / absorptionFalloff;
    float ozoneDensity = particleDensity.x / (ozoneOffset * ozoneOffset + 1.0);
    return vec3(useRayleigh ? particleDensity.x : 0.0, useMie ? particleDensity.y : 0.0, useAbsorption ? ozoneDensity : 0.0);
}

vec3 Extinction(vec3 opticalDepth) {
    return rayleighBeta * opticalDepth.x + mieBeta * opticalDepth.y + absorptionBeta * opticalDepth.z;
}

vec2 RaySphereIntersect(vec3 origin, vec3 direction, float radius) {
    float b = 2.0 * dot(direction, origin);
    float c = dot(origin, origin) - radius * radius;
    float discriminant = b * b - 4.0 * c;
    if (discriminant < 0.0) return vec2(1e20, -1e20);
    float root = sqrt(discriminant);
    return vec2((-b - root) * 0.5, (-b + root) * 0.5);
}

float fromSubUvsToUnit(float value, float resolution) {
    return clamp((value - 0.5 / resolution) * resolution / (resolution - 1.0), 0.0, 1.0);
}

float fromUnitToSubUvs(float value, float resolution) {
    return (value * (resolution - 1.0) + 0.5) / resolution;
}

void uvToSkyViewParams(out float viewZenithCos, out float lightViewCos, float viewHeight, vec2 uv) {
    const float PI = 3.14159265359;
    uv = vec2(fromSubUvsToUnit(uv.x, 192.0), fromSubUvsToUnit(uv.y, 108.0));
    uv.y = 1.0 - uv.y;

    float horizonDistance = sqrt(max(viewHeight * viewHeight - planetRadius * planetRadius, 0.0));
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

vec2 skyViewLutParamsToUv(float viewZenithCos, float lightViewCos, float viewHeight, bool intersectGround) {
    const float PI = 3.14159265359;
    float horizonDistance = sqrt(max(viewHeight * viewHeight - planetRadius * planetRadius, 0.0));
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
    // The LUT is written with its V direction flipped.
    return vec2(fromUnitToSubUvs(logicalU, 192.0), fromUnitToSubUvs(1.0 - logicalV, 108.0));
}

void uvToTransmittanceParams(vec2 uv, out float viewHeight, out float viewZenithCos) {
    float H = sqrt(max(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius, 0.0));
    float rho = H * clamp(uv.y, 0.0, 1.0);
    viewHeight = sqrt(rho * rho + planetRadius * planetRadius);

    float dMin = atmosphereRadius - viewHeight;
    float dMax = rho + H;
    float d = mix(dMin, dMax, clamp(uv.x, 0.0, 1.0));

    if (d <= 1e-6) { viewZenithCos = 1.0; return; }
    viewZenithCos = (H * H - rho * rho - d * d) / (2.0 * viewHeight * d);
    viewZenithCos = clamp(viewZenithCos, -1.0, 1.0);
}

vec2 transmittanceParamsToUv(float viewRadius, float viewZenithCos) {
    float H = sqrt(max(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius, 0.0));
    float rho = sqrt(max(viewRadius * viewRadius - planetRadius * planetRadius, 0.0));
    float discriminant = viewRadius * viewRadius * (viewZenithCos * viewZenithCos - 1.0) + atmosphereRadius * atmosphereRadius;
    float distanceToTop = -viewRadius * viewZenithCos + sqrt(max(discriminant, 0.0));

    float dMin = atmosphereRadius - viewRadius;
    float dMax = rho + H;
    float xMu = (distanceToTop - dMin) / max(dMax - dMin, 1e-6);
    float xR = rho / max(H, 1e-6);
    return clamp(vec2(xMu, xR), vec2(0.0), vec2(1.0));
}

vec3 transmittance(float viewRadius, float viewZenithCos, int sampleCount) {
    float rayLength = -viewRadius * viewZenithCos + sqrt(max(viewRadius * viewRadius * (viewZenithCos * viewZenithCos - 1.0) + atmosphereRadius * atmosphereRadius, 0.0));
    float stepLength = rayLength / float(sampleCount);
    vec3 opticalDepth = vec3(0.0);

    for (int i = 0; i < sampleCount; ++i) {
        float distanceAlongRay = (float(i) + 0.5) * stepLength;
        float sampleRadius = sqrt(max(viewRadius * viewRadius + distanceAlongRay * distanceAlongRay + 2.0 * viewRadius * viewZenithCos * distanceAlongRay, planetRadius * planetRadius));
        opticalDepth += AtmosphereDensity(sampleRadius - planetRadius) * stepLength;
    }

    return exp(-max(Extinction(opticalDepth), vec3(0.0)));
}

vec3 SampleTransmittanceLUT(float radius, float zenithCos) {
    vec2 uv = transmittanceParamsToUv(radius, zenithCos);
    return texture(transmittanceLUT, uv).rgb;
}

SingleScatteringResult integrateAtmosphereScattering(vec3 rayOrigin, vec3 rayDirection, float maxDistance, vec3 sourceDir, vec3 sourceColor, float sourceIntensity) {
    SingleScatteringResult result;
    result.scatteredLight = vec3(0.0);
    result.transmittance = vec3(1.0);

    vec2 atmosphereHit = RaySphereIntersect(rayOrigin, rayDirection, atmosphereRadius);
    if (atmosphereHit.x > atmosphereHit.y) return result;

    float viewHeight = length(rayOrigin);
    if (MODE == 0 && useSkyViewLUT && !useVolumeShadow && viewHeight < atmosphereRadius && maxDistance >= 1e20) {
        vec3 upVector = normalize(rayOrigin);
        float viewZenithCosAngle = dot(rayDirection, upVector);
        vec3 sideVector = normalize(cross(upVector, rayDirection));
        vec3 forwardVector = normalize(cross(sideVector, upVector));

        vec2 lightOnPlane = vec2(dot(lightDirection, forwardVector), dot(lightDirection, sideVector));
        lightOnPlane = normalize(lightOnPlane);
        float lightViewCosAngle = lightOnPlane.x;

        vec2 skyViewUV = skyViewLutParamsToUv(viewZenithCosAngle, lightViewCosAngle, viewHeight, false);
        vec3 viewTransmittance = useTransmittanceLUT ? SampleTransmittanceLUT(viewHeight, viewZenithCosAngle) : transmittance(viewHeight, viewZenithCosAngle, max(lightSteps, 1));
        // return texture(skyViewLUT, skyViewUV).rgb + background * viewTransmittance;
        result.scatteredLight = texture(skyViewLUT, skyViewUV).rgb;
        result.transmittance = useTransmittanceLUT ? SampleTransmittanceLUT(viewHeight, viewZenithCosAngle) : transmittance(viewHeight, viewZenithCosAngle, max(lightSteps, 1));
        return result;
    }

    float rayStart = max(atmosphereHit.x, 0.0);
    float rayEnd = min(atmosphereHit.y, maxDistance);
    if (rayStart >= rayEnd) return result;

    int viewSampleCount = max(MODE == 3 ? aerialPerspectiveSteps : primarySteps, 1);
    // int viewSampleCount = max(primarySteps, 1);
    int lightSampleCount = max(lightSteps, 1);
    // float stepSize = (rayEnd - rayStart) / float(viewSampleCount);
    // float rayPosition = rayStart + stepSize * 0.5;

    vec3 opticalDepth = vec3(0.0);
    vec3 totalRayleigh = vec3(0.0);
    vec3 totalMie = vec3(0.0);

    float PI = 3.14159265359;
    float mu = dot(rayDirection, sourceDir);
    float mu2 = mu * mu;
    float g2 = mieG * mieG;

    float rayleighPhase = 3.0 * (1.0 + mu2) / (16.0 * PI);
    float miePhase = 3.0 * (1.0 - g2) * (1.0 + mu2) / (8.0 * PI * (2.0 + g2) * pow(max(1.0 + g2 - 2.0 * mieG * mu, 1e-4), 1.5));

    for (int i = 0; i < viewSampleCount; ++i) {
        // float rayPosition = rayStart + (float(i) + 0.5) * stepSize;

        float segmentStart = float(i) / float(viewSampleCount);
        float segmentEnd = float(i + 1) / float(viewSampleCount);
        float sampleStart = mix(rayStart, rayEnd, segmentStart * segmentStart);
        float sampleEnd = mix(rayStart, rayEnd, segmentEnd * segmentEnd);
        float stepSize = sampleEnd - sampleStart, rayPosition = (sampleStart + sampleEnd) * 0.5;

        vec3 samplePosition = rayOrigin + rayDirection * rayPosition;
        float radius = length(samplePosition);
        vec3 localDensity = AtmosphereDensity(max(radius - planetRadius, 0.0)) * stepSize;
        opticalDepth += localDensity;

        float zenithCos = dot(samplePosition / radius, sourceDir);
        vec3 viewTransmittance = exp(-Extinction(opticalDepth));
        vec2 groundHit = RaySphereIntersect(samplePosition, sourceDir, planetRadius);
        vec3 lightTransmittance = vec3(0.0);
        if (groundHit.y <= 0.0) {
            lightTransmittance = useTransmittanceLUT ? SampleTransmittanceLUT(radius, zenithCos) : transmittance(radius, zenithCos, lightSampleCount);
        }

        float sunVisibility = GetVolumeShadow(samplePosition);
        vec3 attenuation = viewTransmittance * lightTransmittance * sunVisibility;
        totalRayleigh += localDensity.x * attenuation;
        totalMie += localDensity.y * attenuation;
    }

    result.transmittance = exp(-Extinction(opticalDepth));
    result.scatteredLight = (rayleighPhase * rayleighBeta * totalRayleigh + miePhase * mieBeta * totalMie) * sourceColor * sourceIntensity;
    return result;
}

vec3 ApplyToneMapping(vec3 color) {
    color = 1.0 - exp(-color * exposure);
    return pow(max(color, vec3(0.0)), vec3(1.0 / gamma));
}

vec4 SingleScattering() {
    vec3 viewDirection = GetViewDir();
    vec3 atmosphereCamera = vec3(cameraPos.x, planetRadius + max(cameraPos.y, 1.0), cameraPos.z);
    vec3 sunDirection = normalize(lightDirection);
    vec3 moonDir = normalize(moonDirection);

    vec2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, planetRadius);
    float sceneDepth = 1e20;
    vec3 sceneColor = vec3(0.0);

    bool hasSun = (lightIntensity > 0.0 && sunDirection.y > -0.18);
    bool hasMoon = (enableMoon && moonIntensity > 0.0 && moonDir.y > -0.18);

    if (planetHit.y > 0.0) {
        sceneDepth = max(planetHit.x, 0.0);
        vec3 surfacePosition = atmosphereCamera + viewDirection * sceneDepth;
        vec3 normal = normalize(surfacePosition);
        float diffuse = max(dot(normal, sunDirection), 0.0) * (hasSun ? 1.0 : 0.0)
                      + max(dot(normal, moonDir), 0.0) * (hasMoon ? 0.15 : 0.0);
        sceneColor = vec3(0.008, 0.012, 0.006) * (0.04 + 0.25 * diffuse);
    } else {
        if (hasSun && dot(viewDirection, sunDirection) > 0.9997) {
            sceneColor += lightColor * 3.0;
        }
        if (hasMoon) {
            float moonCos = dot(viewDirection, moonDir);
            float moonDisk = smoothstep(0.99945, 0.99962, moonCos);
            if (moonDisk > 0.0) {
                float limb = sqrt(clamp((moonCos - 0.99945) / (1.0 - 0.99945), 0.0, 1.0));
                sceneColor += moonColor * (moonDisk * (0.75 + 0.25 * limb) * max(moonIntensity * 6.0, 2.0));
            }
        }
    }

    vec3 scatteredLight = vec3(0.0);
    vec3 viewTransmittance = vec3(1.0);
    bool hasTransmittance = false;

    if (hasSun) {
        SingleScatteringResult sunRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, sunDirection, lightColor, lightIntensity);
        scatteredLight += sunRes.scatteredLight;
        viewTransmittance = sunRes.transmittance;
        hasTransmittance = true;
    }
    if (hasMoon) {
        SingleScatteringResult moonRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, moonDir, moonColor, moonIntensity);
        scatteredLight += moonRes.scatteredLight;
        if (!hasTransmittance) {
            viewTransmittance = moonRes.transmittance;
            hasTransmittance = true;
        }
    }

    vec3 color = scatteredLight + sceneColor * viewTransmittance;
    if (!outputLinear) color = ApplyToneMapping(color);
    return vec4(color, 1.0);
}

vec4 computeSkyViewLUT() {
    float viewHeight = clamp(planetRadius + cameraHeight + cameraPos.y, planetRadius + 1.0, atmosphereRadius - 1.0);
    float viewZenithCos;
    float lightViewCos;
    uvToSkyViewParams(viewZenithCos, lightViewCos, viewHeight, screenUV);

    float sunZenithCos = clamp(normalize(lightDirection).y, -1.0, 1.0);
    vec3 sunDirection = normalize(vec3(sqrt(max(1.0 - sunZenithCos * sunZenithCos, 0.0)), sunZenithCos, 0.0));
    float viewZenithSin = sqrt(max(1.0 - viewZenithCos * viewZenithCos, 0.0));
    vec3 viewDirection = normalize(vec3(viewZenithSin * lightViewCos, viewZenithCos, viewZenithSin * sqrt(max(1.0 - lightViewCos * lightViewCos, 0.0))));

    vec3 atmosphereCamera = vec3(0.0, viewHeight, 0.0);
    vec2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, planetRadius);
    float sceneDepth = 1e20;
    if (planetHit.y > 0.0)
        sceneDepth = max(planetHit.x, 0.0);

    SingleScatteringResult result = integrateAtmosphereScattering(atmosphereCamera, viewDirection, sceneDepth, sunDirection, lightColor, lightIntensity);
    return vec4(result.scatteredLight, 1.0);
}

vec4 computeTransmittanceLUT() {
    int sampleCount = max(transmittanceLUTSteps, 1);
    float viewRadius;
    float viewZenithCos;
    uvToTransmittanceParams(clamp(screenUV, vec2(0.0), vec2(1.0)), viewRadius, viewZenithCos);
    return vec4(transmittance(viewRadius, viewZenithCos, sampleCount), 1.0);
}

vec4 computeAerialPerspectiveVolume() {
    vec3 viewDirection = GetViewDir();
    vec3 atmosphereCamera = vec3(cameraPos.x, planetRadius + max(cameraPos.y, 1.0), cameraPos.z);
    vec3 sunDirection = normalize(lightDirection);
    vec3 moonDir = normalize(moonDirection);

    float slice = (float(sliceId) + 0.5) / float(aerialPerspectiveSliceCount);
    float maxDistance = max(aerialPerspectiveMaxDistance, 0.0) * slice * slice;

    vec2 planetHit = RaySphereIntersect(atmosphereCamera, viewDirection, planetRadius);
    if (planetHit.y > 0.0) maxDistance = min(maxDistance, max(planetHit.x, 0.0));

    bool hasSun = (lightIntensity > 0.0 && sunDirection.y > -0.18);
    bool hasMoon = (enableMoon && moonIntensity > 0.0 && moonDir.y > -0.18);

    vec3 scattered = vec3(0.0);
    vec3 viewTransmittance = vec3(1.0);
    bool hasTrans = false;

    if (hasSun) {
        SingleScatteringResult sunRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, maxDistance, sunDirection, lightColor, lightIntensity);
        scattered += sunRes.scatteredLight;
        viewTransmittance = sunRes.transmittance;
        hasTrans = true;
    }
    if (hasMoon) {
        SingleScatteringResult moonRes = integrateAtmosphereScattering(atmosphereCamera, viewDirection, maxDistance, moonDir, moonColor, moonIntensity);
        scattered += moonRes.scatteredLight;
        if (!hasTrans) {
            viewTransmittance = moonRes.transmittance;
            hasTrans = true;
        }
    }

    float transmittanceAvg = dot(viewTransmittance, vec3(1.0 / 3.0));
    return vec4(scattered, clamp(1.0 - transmittanceAvg, 0.0, 1.0));
}

void main() {
    switch (MODE) {
        case 0:
            FragColor = SingleScattering();
            break;
        case 1:
            FragColor = computeTransmittanceLUT();
            break;
        case 2:
            FragColor = computeSkyViewLUT();
            break;
        case 3:
            FragColor = computeAerialPerspectiveVolume();
            break;
    }
}
