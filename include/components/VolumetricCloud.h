#pragma once

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "renderer/Model.h"
#include "renderer/SceneUniforms.h"
#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

namespace rhi {
class RHICommandList;
}

class Camera;
class Editor;
class GameObject;
class IBL;
struct PointLight;
class RenderProfiler;
class Scene;
class SkyAtmosphere;
class SunLight;
class Window;

struct VolumetricCloudParameters {
    float densityScale = 0.45f;
    float extinction = 0.1f;
    float cloudOpacity = 1.0f;

    bool useLowFreqNoise = true;
    bool useHighFreqNoise = true;
    bool useHeightProfile = true;
    bool useBaseReduction = true;
    glm::vec4 stratusProfile = glm::vec4(0.0f, 0.1f, 0.2f, 0.3f);
    glm::vec4 stratocumulusProfile = glm::vec4(0.0f, 0.2f, 0.3f, 0.5f);
    glm::vec4 cumulusProfile = glm::vec4(0.0f, 0.1f, 0.75f, 1.0f);
    float erosionStrength = 0.2f;

    float lowFreqNoiseScale = 2000.0f;
    float highFreqNoiseScale = 2000.0f;

    float cloudMapScale = 10000.0f;

    glm::vec3 windDirection = glm::vec3(0.0f, 0.0f, 1.0f);
    float windSpeed = 40.0f;
    float noiseSpeed = 20.0f;
    float cloudTopOffset = 0.0f;
    float anvilBias = 0.0f;
    float cloudCoverageBlend = 0.5f;
    bool animateCoverageBlend = false;
    float coverageBlendAmplitude = 0.2f;
    float coverageBlendSpeed = 1.0f;

    float sunLightMultiplier = 1.0f;
    float aerialPerspectiveDistanceScale = 6.0f;
    bool castCloudShadow = true;
    float cloudShadowStrength = 0.95f;
    float cloudGroundShadowScale = 0.035f;
    float cloudGroundShadowThreshold = 0.529f;
    float cloudGroundShadowMin = 0.15f;

    bool enableGodRays = true;
    float godRayDensity = 0.000044f;
    float godRayAnisotropy = 0.89f;
    float godRayMaxDistance = 15000.0f;
    float godRayHeightFalloff = 1200.0f;

    int primarySteps = 48;
    int lightSteps = 6;
    float rayJitterStrength = 1.0f;
    float transmittanceCutoff = 0.01f;

    float phaseG = 0.7f;
    float silverIntensity = 2.0f;
    float silverSpread = 0.7f;
    int multiScatterOctaves = 3;
    float multiScatterAttenuation = 0.5f;
    float multiScatterExtinction = 0.5f;
    float multiScatterEccentricity = 0.5f;
    float heightExponentTop = 1.5f;
    bool useVerticalProbability = false;
    float lightingDensityLodScale = 1.0f;

    glm::vec3 cloudMapVolumeScale = glm::vec3(40000.0f, 800.0f, 40000.0f);
    glm::vec3 cloudMapVolumeTranslation = glm::vec3(0.0f, 2000.0f, 0.0f);
};

class VolumetricCloud {
public:
    ~VolumetricCloud();

    void Load(Window& window, Scene& scene);
    void Unload();
    void RenderEditor(Editor& editor);
    void MarkParametersDirty() {}

    // Imports persistent 3D noise & weather maps into RenderGraph for tracking & debug preview
    void ImportPersistentResources(rg::RenderGraph& graph);

    // Registers 2-cascade CloudCSM passes (auto-culled when castCloudShadow is disabled or sun is below horizon)
    rg::RGTextureHandle AddShadowMapPasses(
        rg::RenderGraph& graph,
        Camera& camera,
        const SunLight& sunLight,
        bool& outCloudShadowActive
    );

    // Registers half-res VolumetricCloud ray-marching + depth-aware bilateral composite passes
    void AddCloudPasses(
        rg::RenderGraph& graph,
        Camera& camera,
        const SunLight& sunLight,
        const SkyAtmosphere& atmosphere,
        const IBL& ibl,
        rg::RGTextureHandle sceneColorHdr,
        rg::RGTextureHandle sceneDepth,
        rg::RGTextureHandle aerialPerspective,
        bool useAerialPerspective,
        uint32_t fullWidth,
        uint32_t fullHeight
    );

    // Registers half-res GodRays integration + composite passes (auto-culled when enableGodRays is disabled)
    void AddGodRayPasses(
        rg::RenderGraph& graph,
        Camera& camera,
        const SunLight& sunLight,
        rg::RGTextureHandle sceneColorHdr,
        rg::RGTextureHandle sceneDepth,
        rg::RGTextureHandle cloudShadow,
        bool cloudShadowActive,
        rg::RGTextureHandle terrainShadow,
        const glm::mat4& terrainShadowViewProjection,
        const std::vector<PointLight>& spotLights,
        rg::RGTextureHandle spotShadow,
        const glm::mat4* spotShadowMatrices,
        uint32_t fullWidth,
        uint32_t fullHeight
    );

    // Records the volumetric cloud cube draw inside an active rendering scope (MainHDRPass or IBL capture)
    void RecordCloudDraw(
        Camera& camera,
        const SunLight& sunLight,
        const SkyAtmosphere& atmosphere,
        const IBL& ibl,
        rhi::TextureHandle aerialPerspectiveTex,
        bool useAerialPerspective,
        bool outputLinear,
        rhi::TextureHandle sceneDepthTex = {},
        bool disableBlending = false
    );

    const glm::mat4* GetCloudShadowViewProjections() const { return cloudShadowViewProjections; }
    float GetCloudShadowDepthRange() const { return cloudShadowDepthRange; }

    void FillAnalyticShadowParams(const SunLight& sunLight, AnalyticCloudShadowParamsGPU& outParams) const;
    void BindAnalyticShadowTextures(rhi::RHICommandList& cmd) const;

    void updateVolumeTransform(const glm::vec3& scale, const glm::vec3& translation);

    VolumetricCloudParameters parameters;

private:
    void EnsureShadersAndBuffers();

    rhi::ShaderHandle m_cloudShader{};
    rhi::ShaderHandle m_cloudCompositeShader{};
    rhi::ShaderHandle m_cloudShadowShader{};
    rhi::ShaderHandle m_godRaysShader{};
    rhi::ShaderHandle m_godRaysCompositeShader{};

    rhi::BufferHandle m_cloudUbo{};
    rhi::BufferHandle m_cloudShadowUbo{};
    rhi::BufferHandle m_godRaysUbo{};

    rhi::TextureHandle m_dummyDepth2D{};
    rhi::TextureHandle m_dummyTerrainShadow2D{};
    rhi::TextureHandle m_dummyCloudShadowArray{};
    rhi::TextureHandle m_dummySpotShadowArray{};
    rhi::TextureHandle m_dummySkyCubeArray{};

    Model cubeModel = Model::Cube();
    GameObject* cloudVolume = nullptr;
    bool loaded = false;

    // Persistent noise & weather assets
    rhi::TextureHandle m_lowFreqNoiseTex{};
    rhi::TextureHandle m_highFreqNoiseTex{};
    rhi::TextureHandle m_cloudMapTex{};
    rhi::TextureHandle m_heightTex{};

    rg::RGTextureHandle m_rgLowFreqNoise{};
    rg::RGTextureHandle m_rgCloudMap{};
    rg::RGTextureHandle m_rgHeightLUT{};

    int cloudShadowSize = 512;
    glm::mat4 cloudShadowViewProjections[2] = { glm::mat4(1.0f), glm::mat4(1.0f) };
    float cloudShadowDepthRange = 1.0f;

    int godRayFrameIndex = 0;
    int cloudFrameIndex = 0;

    glm::vec3 cachedCloudSunColor = glm::vec3(1.0f);
    glm::vec3 cachedSunDirection = glm::vec3(0.0f);
    glm::vec3 cachedSunBaseColor = glm::vec3(-1.0f);
    float cachedCloudAltitude = -1.0f;
    float cachedPlanetRadius = -1.0f;
    float cachedAtmosphereRadius = -1.0f;
};
