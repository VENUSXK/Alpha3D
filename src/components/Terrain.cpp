#include "components/Terrain.h"
#include "components/SkyAtmosphere.h"
#include "core/opengl.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "components/SunLight.h"
#include "scene/GameObject.h"
#include "scene/Scene.h"
#include "utils/RenderProfiler.h"

void Terrain::Load(Scene& scene) {
    terrainModel = std::make_unique<Model>("assets/terrain/height-map.glb");
    // Local Y=415.44 becomes world Y=0 after the terrain's placement below.
    terrainModel->FlattenArea(glm::vec2(4000.0f, -4000.0f), 415.44f, 500.0f, 300.0f);
    terrainObject = &scene.AddGameObject("Terrain", terrainModel.get(), &terrainShader);
    terrainObject->SetPosition(glm::vec3(-4000.0f, -415.44f, 4000.0f));
    terrainObject->SetScale(1.0f);
}

void Terrain::Render(Camera& camera, const IBL& lighting, const SkyAtmosphere& atmosphere, const SunLight& sunLight, RenderProfiler& profiler) {
    if (!terrainObject) return;
    A3_PROFILE_PASS(profiler, "Terrain");
    lighting.Bind(terrainShader, sunLight);
    terrainShader.setMat4("view", camera.GetView());
    terrainShader.setMat4("projection", camera.GetProjection());
    terrainShader.setVec3("viewPos", camera.GetPosition());

    terrainShader.setVec3("light.direction", glm::normalize(sunLight.GetActiveDirection()));
    terrainShader.setVec3("light.intensity", sunLight.GetActiveRadiance());
    terrainShader.setFloat("groundIntersectionAngle", sunLight.groundIntersectionAngle);

    GLint viewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewport);
    terrainShader.setBool("useAerialPerspective", atmosphere.parameters.useAerialPerspective);
    terrainShader.setVec3("aerialPerspectiveViewportSize", glm::vec3(float(viewport[2]), float(viewport[3]), 0.0f));
    terrainShader.setFloat("aerialPerspectiveMaxDistance", atmosphere.parameters.aerialPerspectiveMaxDistance);
    terrainShader.setFloat("aerialPerspectiveDistanceScale", atmosphere.parameters.objectAerialPerspectiveDistanceScale);
    terrainShader.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere.parameters.aerialPerspectiveSize, 1));
    terrainShader.setInt("aerialPerspectiveVolume", 12);

    atmosphere.BindAerialPerspectiveVolume(12);
    terrainObject->Draw();
}


void Terrain::Unload() {
    terrainObject = nullptr;
    terrainModel.reset();
}
