#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "rhi/RHITypes.h"
#include "utils/Transform.h"

namespace rhi {
class RHICommandList;
}

class Model;

struct LightComponent {
    glm::vec3 color = glm::vec3(1.0f);
    float intensity = 5.0f;
};

struct PBRCustomComponent {
    glm::vec3 albedo = glm::vec3(0.5f, 0.5f, 0.5f);
    float roughness = 0.1f;
    float metallic = 1.0f;
};

class GameObject {
public:
    std::optional<LightComponent> light;
    std::optional<PBRCustomComponent> pbr_custom_component;

    GameObject(uint32_t id, std::string name, Model* model, rhi::ShaderHandle shader = {});

    uint32_t GetID() const { return id; }
    const std::string& GetName() const { return name; }
    void SetName(const std::string& newName) { this->name = newName; }

    Transform& GetTransform() { return transform; }
    const Transform& GetTransform() const { return transform; }
    const std::array<glm::vec3, 8>& GetCorners() const { return transform.worldCorners; }

    void SetPosition(const glm::vec3& pos) { transform.SetPosition(pos); }
    void SetRotation(const glm::vec3& rot) { transform.SetRotation(rot); }
    void SetScale(const float scale) { transform.SetScale(glm::vec3(scale)); }
    void SetScale(glm::vec3 scale) { transform.SetScale(scale); }

    void Translate(const glm::vec3& delta) { transform.Translate(delta); }
    void Rotate(const glm::vec3& deltaDegrees) { transform.Rotate(deltaDegrees); }
    void Scale(const glm::vec3& factor) { transform.Scale(factor); }

    glm::vec3 GetPosition() const { return transform.position; }
    glm::vec3 GetRotation() const { return transform.rotation; }
    glm::vec3 GetScale() const { return transform.scale; }

    void ResetTransform() { transform.Reset(); }

    Model* GetModel() const { return model; }
    void SetModel(Model* newModel);
    rhi::ShaderHandle GetShader() const { return m_shader; }
    void SetShader(rhi::ShaderHandle shader) { m_shader = shader; }

    bool IsVisible() const { return visible; }
    void SetVisible(bool v) { visible = v; }
    void ToggleVisible() { visible = !visible; }

    void DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle customMaterialUbo) const;
    void DrawShadow(rhi::RHICommandList& cmd) const;

private:
    uint32_t id;
    std::string name;

    Transform transform;

    rhi::ShaderHandle m_shader{};
    Model* model = nullptr;

    bool visible = true;
};
