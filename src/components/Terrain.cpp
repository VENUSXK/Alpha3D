#include "components/Terrain.h"

#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "renderer/ShaderBindings.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "scene/GameObject.h"
#include "scene/Scene.h"

void Terrain::Load(Scene& scene) {
    terrainModel = std::make_unique<Model>("assets/terrain/height-map.glb");
    // Local Y=415.44 becomes world Y=0 after the terrain's placement below.
    terrainModel->FlattenArea(glm::vec2(4000.0f, -4000.0f), 415.44f, 500.0f, 300.0f);
    terrainObject = &scene.AddGameObject("Terrain", terrainModel.get(), &terrainShader);
    terrainObject->SetPosition(glm::vec3(-4000.0f, -415.44f, 4000.0f));
    terrainObject->SetScale(1.0f);
}

void Terrain::Render(
    Camera& camera,
    const IBL& lighting,
    const SkyAtmosphere& atmosphere,
    const SunLight& sunLight,
    rhi::TextureHandle aerialPerspectiveTex
) {
    if (!terrainObject) return;
    lighting.Bind(terrainShader, sunLight);
    terrainShader.setMat4("view", camera.GetView());
    terrainShader.setMat4("projection", camera.GetProjection());
    terrainShader.setVec3("viewPos", camera.GetPosition());

    terrainShader.setVec3("light.direction", glm::normalize(sunLight.GetActiveDirection()));
    terrainShader.setVec3("light.intensity", sunLight.GetActiveRadiance());
    terrainShader.setFloat("groundIntersectionAngle", sunLight.groundIntersectionAngle);

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    const rhi::ViewportState vp = cmd.GetViewport();
    const bool useAP = atmosphere.parameters.useAerialPerspective && aerialPerspectiveTex.IsValid();
    terrainShader.setBool("useAerialPerspective", useAP);
    terrainShader.setVec3("aerialPerspectiveViewportSize", glm::vec3(vp.width, vp.height, 0.0f));
    terrainShader.setFloat("aerialPerspectiveMaxDistance", atmosphere.parameters.aerialPerspectiveMaxDistance);
    terrainShader.setFloat("aerialPerspectiveDistanceScale", atmosphere.parameters.objectAerialPerspectiveDistanceScale);
    terrainShader.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere.parameters.aerialPerspectiveSize, 1));
    terrainShader.setInt("aerialPerspectiveVolume", static_cast<int>(ShaderBindings::MainPass::kAerialPerspective));

    if (useAP) {
        cmd.BindTexture(ShaderBindings::MainPass::kAerialPerspective, aerialPerspectiveTex);
    }
    terrainObject->Draw();
}

void Terrain::Unload() {
    terrainObject = nullptr;
    terrainModel.reset();
}
