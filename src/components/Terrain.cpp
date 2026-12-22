#include "components/Terrain.h"

#include "renderer/SceneUniforms.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/GameObject.h"
#include "scene/Scene.h"

Terrain::~Terrain() {
    Unload();
}

void Terrain::Load(Scene& scene) {
    if (!m_terrainShader && rhi::HasDevice()) {
        m_terrainShader = rhi::GetDevice().CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("terrain/terrain", "Terrain_Main")
        );
    }
    ModelLoadOptions terrainLoadOpts{};
    terrainLoadOpts.computeTangents = false;
    terrainLoadOpts.generateSmoothNormals = false;
    terrainLoadOpts.loadMaterials = false;
    terrainModel = std::make_unique<Model>("assets/terrain/height-map.glb", terrainLoadOpts);
    // Local Y=415.44 becomes world Y=0 after the terrain's placement below.
    terrainModel->FlattenArea(glm::vec2(4000.0f, -4000.0f), 415.44f, 500.0f, 300.0f);
    terrainObject = &scene.AddGameObject("Terrain", terrainModel.get(), m_terrainShader);
    terrainObject->SetPosition(glm::vec3(-4000.0f, -415.44f, 4000.0f));
    terrainObject->SetScale(1.0f);
}

void Terrain::Render(rhi::RHICommandList& cmd) {
    if (!terrainObject || !terrainObject->IsVisible() || !terrainModel || !m_terrainShader) return;

    cmd.BindShader(m_terrainShader);
    ObjectPushData push{};
    push.model = terrainObject->GetTransform().GetModelMatrix();
    push.normalMatrix = glm::mat4(terrainObject->GetTransform().GetNormalMatrix());
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
    terrainModel->DrawGeometry();
}

void Terrain::Unload() {
    if (m_terrainShader && rhi::HasDevice()) {
        rhi::GetDevice().DestroyShader(m_terrainShader);
    }
    m_terrainShader = {};
    terrainObject = nullptr;
    terrainModel.reset();
}
