#pragma once
#include <memory>
#include "renderer/Model.h"
#include "renderer/Shader.h"

class Camera;
class GameObject;
class IBL;
class RenderProfiler;
class Scene;
class SkyAtmosphere;
class SunLight;

class Terrain {
public:
    void Load(Scene& scene);
    void Render(Camera& camera, const IBL& lighting, const SkyAtmosphere& atmosphere, const SunLight& sunLight, rhi::TextureHandle aerialPerspectiveTex);
    void Unload();
    GameObject* GetGameObject() const { return terrainObject; }
    Shader terrainShader = Shader("shaders/terrain/terrain.vert", "shaders/terrain/terrain.frag");

private:
    std::unique_ptr<Model> terrainModel;
    GameObject* terrainObject = nullptr;
};
