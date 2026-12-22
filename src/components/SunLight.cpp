#include "components/SunLight.h"
#include "renderer/LUT.h"
#include <algorithm>
#include <cmath>

static float WrapDegrees180(float deg) {
    deg = std::fmod(deg + 180.0f, 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    return deg - 180.0f;
}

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

SunLight::SunLight() { ApplyOrbitAngle(); }

void SunLight::UpdateDirection() {
    latitude = glm::clamp(latitude, -90.0f, 90.0f);
    longitude = WrapDegrees180(longitude);
    const float lonRad = glm::radians(longitude);
    const float latRad = glm::radians(latitude);
    direction = glm::normalize(glm::vec3(
        std::cos(latRad) * std::cos(lonRad),
        std::sin(latRad),
        std::cos(latRad) * std::sin(lonRad)
    ));

    // Synchronize inclined orbital parameters so auto-cycle continues smoothly without jumping
    const float tiltRad = glm::radians(glm::clamp(orbitTilt, -85.0f, 85.0f));
    const float cosTilt = std::max(std::cos(tiltRad), 1e-4f);
    const float sinA = glm::clamp(direction.y / cosTilt, -1.0f, 1.0f);
    orbitAngle = glm::degrees(std::asin(sinA));
    if (orbitAngle < 0.0f) orbitAngle += 360.0f;
    const float cosA = std::cos(glm::radians(orbitAngle));
    const float sideOffset = sinA * std::sin(tiltRad);
    orbitAzimuth = WrapDegrees180(longitude - glm::degrees(std::atan2(sideOffset, std::max(cosA, 1e-4f))));

    if (lockMoonOppositeSun) {
        moonLongitude = WrapDegrees180(longitude + 180.0f);
        moonLatitude = -latitude;
        moonDirection = -direction;
    } else {
        moonLatitude = glm::clamp(moonLatitude, -90.0f, 90.0f);
        const float moonLonRad = glm::radians(moonLongitude);
        const float moonLatRad = glm::radians(moonLatitude);
        moonDirection = glm::normalize(glm::vec3(
            std::cos(moonLatRad) * std::cos(moonLonRad),
            std::sin(moonLatRad),
            std::cos(moonLatRad) * std::sin(moonLonRad)
        ));
    }
    MarkColorDirty();
}

void SunLight::ApplyOrbitAngle() {
    orbitAngle = std::fmod(orbitAngle, 360.0f);
    if (orbitAngle < 0.0f) orbitAngle += 360.0f;
    orbitAzimuth = WrapDegrees180(orbitAzimuth);
    orbitTilt = glm::clamp(orbitTilt, -85.0f, 85.0f);

    const float angleRad = glm::radians(orbitAngle);
    const float azimRad = glm::radians(orbitAzimuth);
    const float tiltRad = glm::radians(orbitTilt);
    const float cosA = std::cos(angleRad);
    const float sinA = std::sin(angleRad);

    // Orthonormal tilted orbital frame (models mid/high observer latitude):
    // - eastAxis: horizon crossing axis at orbitAngle = 0° / 180°
    // - tiltedUp: peak axis tilted off zenith by orbitTilt (peak elevation = 90° - |orbitTilt|)
    const glm::vec3 eastAxis(std::cos(azimRad), 0.0f, std::sin(azimRad));
    const glm::vec3 sideAxis(-std::sin(azimRad), 0.0f, std::cos(azimRad));
    const glm::vec3 tiltedUp(
        std::sin(tiltRad) * sideAxis.x,
        std::cos(tiltRad),
        std::sin(tiltRad) * sideAxis.z
    );

    direction = glm::normalize(cosA * eastAxis + sinA * tiltedUp);

    latitude = glm::degrees(std::asin(glm::clamp(direction.y, -1.0f, 1.0f)));
    longitude = WrapDegrees180(glm::degrees(std::atan2(direction.z, direction.x)));

    if (lockMoonOppositeSun) {
        moonLongitude = WrapDegrees180(longitude + 180.0f);
        moonLatitude = -latitude;
        moonDirection = -direction;
    } else {
        moonLatitude = glm::clamp(moonLatitude, -90.0f, 90.0f);
        const float moonLonRad = glm::radians(moonLongitude);
        const float moonLatRad = glm::radians(moonLatitude);
        moonDirection = glm::normalize(glm::vec3(
            std::cos(moonLatRad) * std::cos(moonLonRad),
            std::sin(moonLatRad),
            std::cos(moonLatRad) * std::sin(moonLonRad)
        ));
    }
    MarkColorDirty();
}

bool SunLight::UpdateCycle(float deltaTime) {
    if (!autoCycle || deltaTime <= 0.0f) return false;
    const float clampedDt = glm::min(deltaTime, 0.1f);
    orbitAngle += cycleSpeedDegPerSec * clampedDt;
    ApplyOrbitAngle();
    return true;
}

float SunLight::ComputeGroundIntersectionAngle(float altitude, float planetRadius) {
    float viewRadius = glm::max(planetRadius + glm::max(altitude, 0.0f), planetRadius);
    float cosHorizon = glm::clamp(planetRadius / viewRadius, 0.0f, 1.0f);
    return -glm::acos(cosHorizon);
}

glm::vec3 SunLight::SampleColorForDirection(const LUT& transmittanceLUT, const glm::vec3& lightDir, const glm::vec3& tint, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle) const {
    float horizonAngle = ComputeGroundIntersectionAngle(altitude, planetRadius);
    if (outGroundIntersectionAngle) *outGroundIntersectionAngle = horizonAngle;
    if (!transmittanceLUT.IsValid()) return tint;

    float viewRadius = glm::clamp(planetRadius + altitude, planetRadius + 1.0f, atmosphereRadius - 1.0f);
    float zenithCos = glm::clamp(glm::normalize(lightDir).y, -1.0f, 1.0f);
    float elevationAngle = glm::asin(zenithCos);
    if (elevationAngle <= horizonAngle - 0.005f) return glm::vec3(0.0f);

    glm::vec2 uv = TransmittanceParamsToUv(viewRadius, zenithCos, planetRadius, atmosphereRadius);
    int pixelX = glm::clamp(int(uv.x * float(transmittanceLUT.GetWidth() - 1) + 0.5f), 0, transmittanceLUT.GetWidth() - 1);
    int pixelY = glm::clamp(int(uv.y * float(transmittanceLUT.GetHeight() - 1) + 0.5f), 0, transmittanceLUT.GetHeight() - 1);
    return tint * transmittanceLUT.ReadPixelRGB(pixelX, pixelY);
}

glm::vec3 SunLight::SampleColorAtHeight(const LUT& transmittanceLUT, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle) const {
    return SampleColorForDirection(transmittanceLUT, direction, baseColor, altitude, planetRadius, atmosphereRadius, outGroundIntersectionAngle);
}

void SunLight::UpdateColorFromTransmittanceLUT(const LUT& transmittanceLUT, float observerHeight, float planetRadius, float atmosphereRadius) {
    groundIntersectionAngle = ComputeGroundIntersectionAngle(observerHeight, planetRadius);
    if (!colorDirty || !transmittanceLUT.IsValid()) return;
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
