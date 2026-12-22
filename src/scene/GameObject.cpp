#include "scene/GameObject.h"

#include "renderer/Model.h"
#include "renderer/SceneUniforms.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"

GameObject::GameObject(uint32_t id, std::string name, Model* model, rhi::ShaderHandle shader)
    : id(id), name(std::move(name)), m_shader(shader) {
    SetModel(model);
}

void GameObject::SetModel(Model* newModel) {
    model = newModel;
    const glm::vec3 modelCenter = model ? model->GetCenter() : glm::vec3(0.0f);
    const glm::vec3 halfSize = model ? model->GetSize() * 0.5f : glm::vec3(0.0f);
    for (int cornerIndex = 0; cornerIndex < 8; ++cornerIndex) {
        glm::vec3 cornerSign((cornerIndex & 1) ? 1.0f : -1.0f, (cornerIndex & 2) ? 1.0f : -1.0f, (cornerIndex & 4) ? 1.0f : -1.0f);
        transform.localCorners[cornerIndex] = modelCenter + halfSize * cornerSign;
    }
    transform.UpdateCorners();
}

void GameObject::DrawShadow(rhi::RHICommandList& cmd) const {
    if (!visible || !model) return;
    model->DrawShadow(cmd, transform.GetModelMatrix());
}

void GameObject::DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle customMaterialUbo) const {
    if (!visible || !m_shader.IsValid() || !model) return;

    cmd.BindShader(m_shader);

    ObjectPushData push{};
    push.model = transform.GetModelMatrix();
    push.normalMatrix = glm::mat4(transform.GetNormalMatrix());
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));

    if (pbr_custom_component && customMaterialUbo.IsValid()) {
        MeshMaterialUBO customMat{};
        customMat.baseColorFactor = pbr_custom_component->albedo;
        customMat.roughnessFactor = pbr_custom_component->roughness;
        customMat.metallicFactor = pbr_custom_component->metallic;
        customMat.useCustomMaterial = 1;
        rhi::GetDevice().UpdateBuffer(customMaterialUbo, 0, sizeof(customMat), &customMat);
        model->DrawPBR(cmd, customMaterialUbo);
    } else {
        model->DrawPBR(cmd);
    }
}
