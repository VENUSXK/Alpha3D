#include "components/SunLight.h"
#include "core/opengl.h"
#include "renderer/LUT.h"

static glm::vec2 TransmittanceParamsToUv(float viewRadius, float zenithCos, float planetRadius, float atmosphereRadius) {
    float atmosphereHeight = glm::sqrt(glm::max(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius, 0.0f));
    float radiusHeight = glm::sqrt(glm::max(viewRadius * viewRadius - planetRadius * planetRadius, 0.0f));
    float discriminant = viewRadius * viewRadius * (zenithCos * zenithCos - 1.0f) + atmosphereRadius * atmosphereRadius;
    float distanceToTop = -viewRadius * zenithCos + glm::sqrt(glm::max(discriminant, 0.0f));
    float minimumDistance = atmosphereRadius - viewRadius;
    float maximumDistance = radiusHeight + atmosphereHeight;
    float horizontalUv = (distanceToTop - minimumDistance) / glm::max(maximumDistance - minimumDistance, 0.000001f);
    return glm::clamp(glm::vec2(horizontalUv, radiusHeight / glm::max(atmosphereHeight, 0.000001f)), glm::vec2(0.0f), glm::vec2(1.0f));
}

SunLight::SunLight() { UpdateDirection(); }

void SunLight::UpdateDirection() {
    latitude = glm::clamp(latitude, -90.0f, 90.0f);
    float longitudeRadians = glm::radians(longitude);
    float latitudeRadians = glm::radians(latitude);
    direction = glm::normalize(glm::vec3(cos(latitudeRadians) * cos(longitudeRadians), sin(latitudeRadians), cos(latitudeRadians) * sin(longitudeRadians)));

    if (lockMoonOppositeSun) {
        moonLongitude = longitude + 180.0f;
        if (moonLongitude > 180.0f) moonLongitude -= 360.0f;
        if (moonLongitude < -180.0f) moonLongitude += 360.0f;
        moonLatitude = -latitude;
        moonDirection = -direction;
    } else {
        moonLatitude = glm::clamp(moonLatitude, -90.0f, 90.0f);
        float moonLonRad = glm::radians(moonLongitude);
        float moonLatRad = glm::radians(moonLatitude);
        moonDirection = glm::normalize(glm::vec3(cos(moonLatRad) * cos(moonLonRad), sin(moonLatRad), cos(moonLatRad) * sin(moonLonRad)));
    }
    MarkColorDirty();
}

float SunLight::ComputeGroundIntersectionAngle(float altitude, float planetRadius) {
    float viewRadius = glm::max(planetRadius + glm::max(altitude, 0.0f), planetRadius);
    float cosHorizon = glm::clamp(planetRadius / viewRadius, 0.0f, 1.0f);
    return -glm::acos(cosHorizon);
}

glm::vec3 SunLight::SampleColorForDirection(const LUT& transmittanceLUT, const glm::vec3& lightDir, const glm::vec3& tint, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle) const {
    float horizonAngle = ComputeGroundIntersectionAngle(altitude, planetRadius);
    if (outGroundIntersectionAngle) *outGroundIntersectionAngle = horizonAngle;
    if (!transmittanceLUT.GetTexture()) return tint;

    float viewRadius = glm::clamp(planetRadius + altitude, planetRadius + 1.0f, atmosphereRadius - 1.0f);
    float zenithCos = glm::clamp(glm::normalize(lightDir).y, -1.0f, 1.0f);
    float elevationAngle = glm::asin(zenithCos);
    if (elevationAngle <= horizonAngle - 0.005f) return glm::vec3(0.0f);

    glm::vec2 uv = TransmittanceParamsToUv(viewRadius, zenithCos, planetRadius, atmosphereRadius);
    int pixelX = glm::clamp(int(uv.x * float(transmittanceLUT.GetWidth() - 1) + 0.5f), 0, transmittanceLUT.GetWidth() - 1);
    int pixelY = glm::clamp(int(uv.y * float(transmittanceLUT.GetHeight() - 1) + 0.5f), 0, transmittanceLUT.GetHeight() - 1);
    float sampledColor[3] = {};
    glGetTextureSubImage(transmittanceLUT.GetTexture(), 0, pixelX, pixelY, 0, 1, 1, 1, GL_RGB, GL_FLOAT, sizeof(sampledColor), sampledColor);
    return tint * glm::vec3(sampledColor[0], sampledColor[1], sampledColor[2]);
}

glm::vec3 SunLight::SampleColorAtHeight(const LUT& transmittanceLUT, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle) const {
    return SampleColorForDirection(transmittanceLUT, direction, baseColor, altitude, planetRadius, atmosphereRadius, outGroundIntersectionAngle);
}

void SunLight::UpdateColorFromTransmittanceLUT(const LUT& transmittanceLUT, float observerHeight, float planetRadius, float atmosphereRadius) {
    groundIntersectionAngle = ComputeGroundIntersectionAngle(observerHeight, planetRadius);
    if (!colorDirty || !transmittanceLUT.GetTexture()) return;
    color = SampleColorForDirection(transmittanceLUT, direction, baseColor, observerHeight, planetRadius, atmosphereRadius, &groundIntersectionAngle);
    moonColor = enableMoon
        ? SampleColorForDirection(transmittanceLUT, moonDirection, moonBaseColor, observerHeight, planetRadius, atmosphereRadius)
        : glm::vec3(0.0f);
    colorDirty = false;
}

float SunLight::GetMoonVisibility() const {
    if (!enableMoon || moonIntensity <= 0.0f) return 0.0f;
    return glm::smoothstep(-5.0f, 2.0f, moonLatitude);
}

bool SunLight::IsMoonDominant() const {
    if (!enableMoon || moonIntensity <= 0.0f) return false;
    const float sunWeight = glm::smoothstep(-2.0f, 2.0f, latitude) * intensity;
    const float moonWeight = GetMoonVisibility() * moonIntensity;
    return moonWeight > sunWeight;
}

glm::vec3 SunLight::GetActiveDirection() const {
    return IsMoonDominant() ? moonDirection : direction;
}

glm::vec3 SunLight::GetActiveColor() const {
    return IsMoonDominant() ? moonColor : color;
}

float SunLight::GetActiveIntensity() const {
    return IsMoonDominant() ? moonIntensity : intensity;
}

glm::vec3 SunLight::GetActiveRadiance() const {
    if (IsMoonDominant()) {
        return moonColor * (moonIntensity * GetMoonVisibility());
    }
    return color * intensity;
}

float SunLight::GetActiveLatitude() const {
    return IsMoonDominant() ? moonLatitude : latitude;
}

float SunLight::GetActiveLongitude() const {
    return IsMoonDominant() ? moonLongitude : longitude;
}
