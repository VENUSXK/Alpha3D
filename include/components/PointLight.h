#pragma once

#include <algorithm>
#include <string>
#include <glm/glm.hpp>

struct PointLight {
    std::string name = "Flood Light";
    bool enabled = true;

    // Local basis inside parent model (follows parent object's rotation matrix)
    glm::vec3 localPosition = glm::vec3(0.0f);
    glm::vec3 localRight = glm::vec3(1.0f, 0.0f, 0.0f);
    glm::vec3 localUp = glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 localDirection = glm::vec3(0.0f, 0.0f, 1.0f);

    // World-space basis updated every frame from parent object's model matrix
    glm::vec3 position = glm::vec3(0.0f, 10.0f, 0.0f);
    glm::vec3 right = glm::vec3(1.0f, 0.0f, 0.0f);
    glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 direction = glm::vec3(0.0f, 0.0f, 1.0f);

    // Physical rectangular emitter size (meters)
    float width = 4.8f;
    float height = 3.2f;

    // Barn doors directional clipping (half-angles in degrees + edge softness ratio)
    float barnAngleX = 42.0f;
    float barnAngleY = 30.0f;
    float barnSoftness = 0.25f;

    glm::vec3 color = glm::vec3(1.0f, 0.94f, 0.82f);
    float intensity = 30.0f;
    float range = 250.0f;
    float beamStrength = 1.0f;

    void GetCorners(glm::vec3 outCorners[4]) const {
        const glm::vec3 halfR = glm::normalize(right) * (width * 0.5f);
        const glm::vec3 halfU = glm::normalize(up) * (height * 0.5f);
        outCorners[0] = position - halfR - halfU;
        outCorners[1] = position + halfR - halfU;
        outCorners[2] = position + halfR + halfU;
        outCorners[3] = position - halfR + halfU;
    }

    float GetMaxConeHalfAngleDeg() const {
        return std::max(barnAngleX, barnAngleY);
    }
};
