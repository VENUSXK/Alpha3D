#pragma once

#include <functional>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "renderer/LUT.h"
#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

class Camera;
class Editor;
class RenderProfiler;
class SunLight;
class Window;

struct SkyAtmosphereParams {
    float cameraHeight = 100.0f;

    bool useRayleigh = true;
    bool useMie = true;
    bool useAbsorption = true;

    float planetRadius = 6371000.0f;
    float atmosphereRadius = 6471000.0f;

    glm::vec3 rayleighBeta = glm::vec3(5.5e-6f, 13.0e-6f, 22.4e-6f);
    glm::vec3 mieBeta = glm::vec3(33.1e-6f);
    glm::vec3 absorptionBeta = glm::vec3(2.04e-5f, 4.97e-5f, 1.95e-6f);

    float rayleighHeight = 8000.0f;
    float mieHeight = 1200.0f;
    float absorptionHeight = 30000.0f;
    float absorptionFalloff = 4000.0f;
    float mieG = 0.8f;
    float coronaStrength = 0.15f;

    float exposure = 1.0f;
    float gamma = 2.2f;

    int primarySteps = 128;
    int lightSteps = 8;

    bool useTransmittanceLUT = true;
    bool useMultiScatteringLUT = true;
    float multiScatteringFactor = 1.0f;
    bool useSkyViewLUT = true;
    int transmittanceLUTSteps = 64;

    bool useAerialPerspective = true;
    int aerialPerspectiveSize = 32;
    float aerialPerspectiveMaxDistance = 40000.0f;
    float objectAerialPerspectiveDistanceScale = 1.0f;
    int aerialPerspectiveSteps = 32;
};

class SkyAtmosphere {
public:
    ~SkyAtmosphere();

    void Load(Window& window, const SunLight& sunLight);
    void Unload();
    void RenderEditor(Editor& editor);

    void MarkParametersDirty() { parametersDirty = true; skyViewDirty = true; }
    void MarkSunDirty() { skyViewDirty = true; }
    bool IsParametersDirty() const { return parametersDirty || skyViewDirty; }

    // Immediate LUT refresh & sky draw helpers (used during startup & IBL 24-slice offline baking)
    void RefreshLUTsIfDirty(const SunLight& sunLight);
    void Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, bool outputLinear, bool useSceneShadow);

    // RenderGraph integration: imports persistent LUTs, schedules dirty LUT rebuild passes,
    // and schedules the transient 32^3 AerialPerspective3D volume pass (auto-culled when disabled).
    void ImportLUTs(
        rg::RenderGraph& graph,
        rg::RGTextureHandle& outTransmittanceLUT,
        rg::RGTextureHandle& outMultiScatteringLUT,
        rg::RGTextureHandle& outSkyViewLUT
    );

    void AddLUTPasses(
        rg::RenderGraph& graph,
        SunLight& sunLight,
        float observerAltitude,
        bool forceRefresh,
        rg::RGTextureHandle& outTransmittanceLUT,
        rg::RGTextureHandle& outMultiScatteringLUT,
        rg::RGTextureHandle& outSkyViewLUT
    );

    rg::RGTextureHandle AddAerialPerspectivePass(
        rg::RenderGraph& graph,
        Camera& camera,
        const SunLight& sunLight,
        rg::RGTextureHandle transmittanceLUT,
        rg::RGTextureHandle multiScatteringLUT,
        rg::RGTextureHandle skyViewLUT,
        rg::RGTextureHandle terrainShadow,
        const glm::mat4& terrainShadowVP,
        rg::RGTextureHandle cloudShadow,
        bool hasCloudShadow,
        const glm::mat4* cloudShadowVPs,
        float cloudDepthRange,
        float cloudStrength
    );

    void RecordSkyDraw(
        Camera& camera,
        const SunLight& sunLight,
        bool outputLinear,
        bool useSceneShadow,
        rhi::TextureHandle terrainShadow,
        const glm::mat4& terrainShadowVP,
        rhi::TextureHandle cloudShadow,
        bool hasCloudShadow,
        const glm::mat4* cloudShadowVPs,
        float cloudDepthRange,
        float cloudStrength,
        bool isIBLBake = false,
        bool depthTestAtFarPlane = false
    );

    SkyAtmosphereParams parameters;

    void RenderTransmittanceLUT(const SunLight& sunLight);
    void RenderMultiScatteringLUT(const SunLight& sunLight);
    void RenderSkyViewLUT(const SunLight& sunLight);
    const LUT* GetTransmittanceLUT() const { return GetLUT("transmittance_lut.png"); }
    bool SaveTransmittanceLUT(const std::string& outputPath) const;
    bool SaveMultiScatteringLUT(const std::string& outputPath) const;
    bool SaveSkyViewLUT(const std::string& outputPath) const;

private:
    LUT* GetLUT(const std::string& name);
    const LUT* GetLUT(const std::string& name) const;
    void EnsureResourcesInitialized();

    std::vector<LUT> luts;
    bool parametersDirty = true;
    bool skyViewDirty = true;

    rhi::ShaderHandle m_skyShader{};
    rhi::BufferHandle m_skyUbo{};
    rhi::TextureHandle m_dummyLut2D{};
    rhi::TextureHandle m_dummyShadowDepth{};
    rhi::TextureHandle m_dummyCloudShadowArray{};
};
