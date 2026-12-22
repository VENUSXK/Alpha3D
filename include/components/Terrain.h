#pragma once

#include <memory>

#include "renderer/Model.h"
#include "rhi/RHITypes.h"

namespace rhi {
class RHICommandList;
}

class GameObject;
class Scene;

class Terrain {
public:
    ~Terrain();

    void Load(Scene& scene);
    void Render(rhi::RHICommandList& cmd);
    void Unload();
    GameObject* GetGameObject() const { return terrainObject; }

private:
    rhi::ShaderHandle m_terrainShader{};
    std::unique_ptr<Model> terrainModel;
    GameObject* terrainObject = nullptr;
};
