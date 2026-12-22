#pragma once

#include <glm/glm.hpp>

class LUT;

class SunLight {
public:
    SunLight();
    float longitude = 100.0f;
    float latitude = 33.4f;
    glm::vec3 direction = glm::vec3(0.0f);
    glm::vec3 baseColor = glm::vec3(1.0f);
    glm::vec3 color = glm::vec3(1.0f);
    float intensity = 10.0f;
    float diskAngularRadiusDeg = 0.85f;
    float diskIntensity = 60.0f;
    float haloIntensity = 0.35f;
    bool usePCSS = true;
    float shadowLightSize = 0.01f;
    // Elevation angle (radians, <= 0) at which a ray from observerHeight intersects Earth's ground.
    float groundIntersectionAngle = 0.0f;

    // Physical Moon (reuses Transmittance LUT, Sky-Atmosphere scattering, 24-slice Sky IBL & CSM)
    bool enableMoon = true;
    bool lockMoonOppositeSun = true;
    float moonLongitude = -80.0f;
    float moonLatitude = 33.4f;
    glm::vec3 moonDirection = glm::vec3(0.0f, -1.0f, 0.0f);
    glm::vec3 moonBaseColor = glm::vec3(0.65f, 0.78f, 1.0f);
    glm::vec3 moonColor = glm::vec3(0.0f);
    float moonIntensity = 1.0f;

    // Automatic Day/Night vertical orbital cycle (Sun rises from bottom -> zenith -> sets -> Moon rises)
    bool autoCycle = true;
    float cycleSpeedDegPerSec = 0.5f;
    float orbitAzimuth = 100.0f;
    float orbitAngle = 33.4f;

    void UpdateDirection();
    void ApplyOrbitAngle();
    bool UpdateCycle(float deltaTime);
    void MarkColorDirty() { colorDirty = true; }
    static float ComputeGroundIntersectionAngle(float altitude, float planetRadius);
    glm::vec3 SampleColorForDirection(const LUT& transmittanceLUT, const glm::vec3& lightDir, const glm::vec3& tint, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle = nullptr) const;
    glm::vec3 SampleColorAtHeight(const LUT& transmittanceLUT, float altitude, float planetRadius, float atmosphereRadius, float* outGroundIntersectionAngle = nullptr) const;
    void UpdateColorFromTransmittanceLUT(const LUT& transmittanceLUT, float observerHeight, float planetRadius, float atmosphereRadius);

    // Active dominant celestial light (Sun by day, Moon when Sun sets below horizon)
    bool IsMoonDominant() const;
    glm::vec3 GetActiveDirection() const;
    glm::vec3 GetActiveColor() const;
    float GetActiveIntensity() const;
    glm::vec3 GetActiveRadiance() const;
    float GetActiveLatitude() const;
    float GetActiveLongitude() const;
    float GetMoonVisibility() const;
private:
    bool colorDirty = true;
};
