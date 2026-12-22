#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "components/PointLight.h"
#include "components/SunLight.h"
#include "renderer/GTAO.h"
#include "renderer/IBL.h"
#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

class Camera;
class Editor;
class GameObject;
class Model;
class PostProcess;
class RenderProfiler;
class SkyAtmosphere;
class Terrain;
class VolumetricCloud;
class Window;

class Scene {
public:
    Scene();
    ~Scene();

    void Load(Window& window);
    void RenderSkyLight(Camera& camera, RenderProfiler& profiler, bool outputLinear);
    void BuildRenderGraph(
        rg::RenderGraph& graph,
        Camera& camera,
        PostProcess& postProcess,
        uint32_t targetWidth,
        uint32_t targetHeight,
        bool allowTAA,
        const glm::mat4& unjitteredProjection,
        rg::RGTextureHandle explicitOutputTarget = {}
    );
    void Unload();
    void RenderEditor(Editor& editor);
    void RenderFeaturesEditor(Editor& editor, PostProcess& postProcess);
    void RenderSceneEditor(Editor& editor);

    const IBL& GetIBL() const { return ibl; }
    IBL& GetIBL() { return ibl; }
    const SunLight& GetSunLight() const { return sunLight; }
    SunLight& GetSunLight() { return sunLight; }
    const std::vector<PointLight>& GetPointLights() const { return pointLights; }
    std::vector<PointLight>& GetPointLights() { return pointLights; }
    bool IsAutoNightLightsEnabled() const { return autoNightLights; }
    void SetAutoNightLights(bool enabled) { autoNightLights = enabled; }
    float GetNightLightFactor() const;
    const std::string& GetName() const { return name; }
    SkyAtmosphere& GetAtmosphere();
    const SkyAtmosphere& GetAtmosphere() const;
    VolumetricCloud& GetVolumetricCloud();
    const VolumetricCloud& GetVolumetricCloud() const;
    GTAO& GetGTAO() { return gtao; }
    const GTAO& GetGTAO() const { return gtao; }

    GameObject& AddGameObject(std::string name, Model* model, rhi::ShaderHandle shader = {});
    void SetSelected(uint32_t id) { selected_id = id; }
    GameObject* GetSelected();
    void ClearSelection() { selected_id = 0; }
    const std::vector<std::unique_ptr<GameObject>>& GetGameObjects() const { return game_objects; }
    void Clear();

private:
    rhi::ShaderHandle m_shadowShader{};
    rhi::ShaderHandle m_pbrShader{};
    rhi::ShaderHandle m_depthPrepassShader{};

    rhi::BufferHandle m_shadowPassUbo{};
    rhi::BufferHandle m_sceneFrameUbo{};
    rhi::BufferHandle m_customMaterialUbo{};
    rhi::BufferHandle m_depthPrepassUbo{};

    std::unique_ptr<Model> testModel;
    GameObject* testObject = nullptr;

    rhi::SamplerHandle m_spotCompareSampler{};
    rhi::TextureHandle m_spotShadowArray{};
    rhi::TextureHandle m_dummySpotShadowDepth{};
    rhi::TextureHandle m_dummyAerial3D{};
    rhi::TextureHandle m_dummyGTAO2D{};
    int penumbraLight = -1;
    bool autoNightLights = true;
    int shadowSize = 512;
    int surfaceShadowSize = 2048;
    int spotShadowSize = 1024;
    static constexpr int SURFACE_SHADOW_CASCADES = 4;
    static constexpr int MAX_SPOT_LIGHTS = 3;

    bool m_spotShadowCacheValid = false;
    int m_cachedActiveSpotCount = -1;
    uint64_t m_cachedSceneGeometryHash = 0;
    std::array<glm::mat4, MAX_SPOT_LIGHTS> m_cachedSpotMatrices{};
    std::array<glm::vec4, MAX_SPOT_LIGHTS> m_cachedSpotEmitters{};

    std::vector<std::unique_ptr<GameObject>> game_objects;
    std::unique_ptr<SkyAtmosphere> atmosphere;
    std::unique_ptr<VolumetricCloud> volumetric_cloud;
    std::unique_ptr<Terrain> terrain;
    SunLight sunLight;
    std::vector<PointLight> pointLights;

    uint32_t selected_id = 0;
    uint32_t next_id = 1;
    int frameIndex = 0;
    IBL ibl;
    GTAO gtao;

    std::string name = "landscape";
};
