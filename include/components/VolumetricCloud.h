#pragma once

#include <vector>
#include <glm/glm.hpp>

#include "renderer/Model.h"
#include "renderer/Shader.h"
#include "rhi/RHITypes.h"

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
    void Load(Window& window, Scene& scene);
    void RenderShadowMap(Camera& camera, const SunLight& sunLight, RenderProfiler& profiler);

    void RenderGodRays(
        Camera& camera,
        const SunLight& sunLight,
        rhi::TextureHandle sceneDepthTexture,
        rhi::TextureHandle terrainShadowTexture,
        const glm::mat4& terrainShadowViewProjection,
        const std::vector<PointLight>& spotLights,
        rhi::TextureHandle spotShadowTexture,
        const glm::mat4* spotShadowMatrices,
        RenderProfiler& profiler,
        rhi::TextureHandle compositeTargetColor,
        int targetWidth,
        int targetHeight
    );

    void Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, const SkyAtmosphere& atmosphere, const IBL& ibl, bool useAerialPerspective, bool outputLinear);
    void Unload();
    void RenderEditor(Editor& editor);
    void MarkParametersDirty() {}

    rhi::TextureHandle GetCloudShadowTextureHandle() const { return m_cloudShadowTexture; }

    const glm::mat4& GetCloudShadowViewProjection(int cascade) const { return cloudShadowViewProjections[cascade]; }
    float GetCloudShadowDepthRange() const { return cloudShadowDepthRange; }
    bool IsCloudShadowActive() const { return parameters.castCloudShadow && m_cloudShadowTexture.IsValid() && cloudShadowValid; }
    void BindAnalyticShadowUniforms(Shader& shader, const SunLight& sunLight) const;

    void updateVolumeTransform(const glm::vec3& scale, const glm::vec3& translation);

    VolumetricCloudParameters parameters;

private:
    Shader shader_volumetric_cloud = Shader(
        "shaders/volumetric_cloud/cube.vert",
        "shaders/volumetric_cloud/volumetric_cloud.frag"
    );
    Shader shader_cloud_shadow = Shader(
        "shaders/post_process/full_screen.vert",
        "shaders/volumetric_cloud/cloud_shadow.frag"
    );
    Shader shader_cloud_god_rays = Shader(
        "shaders/post_process/full_screen.vert",
        "shaders/volumetric_cloud/cloud_god_rays.frag"
    );
    Shader shader_cloud_god_rays_composite = Shader(
        "shaders/post_process/full_screen.vert",
        "shaders/volumetric_cloud/cloud_god_rays_composite.frag"
    );
    Model cubeModel = Model::Cube();
    GameObject* cloudVolume = nullptr;
    bool loaded = false;

    rhi::TextureHandle m_lowFreqNoiseTex{};
    rhi::TextureHandle m_highFreqNoiseTex{};
    rhi::TextureHandle m_cloudMapTex{};
    rhi::TextureHandle m_heightTex{};

    rhi::TextureHandle m_cloudShadowTexture{};
    rhi::TextureViewHandle m_cloudShadowCascadeViews[2]{};
    int cloudShadowSize = 512;
    glm::mat4 cloudShadowViewProjections[2] = { glm::mat4(1.0f), glm::mat4(1.0f) };
    float cloudShadowDepthRange = 1.0f;
    bool cloudShadowValid = false;

    rhi::TextureHandle m_godRayTexture{};
    int godRayWidth = 0;
    int godRayHeight = 0;
    int godRayFrameIndex = 0;
    int cloudFrameIndex = 0;

    glm::vec3 cachedCloudSunColor = glm::vec3(1.0f);
    glm::vec3 cachedSunDirection = glm::vec3(0.0f);
    glm::vec3 cachedSunBaseColor = glm::vec3(-1.0f);
    float cachedCloudAltitude = -1.0f;
    float cachedPlanetRadius = -1.0f;
    float cachedAtmosphereRadius = -1.0f;
};
