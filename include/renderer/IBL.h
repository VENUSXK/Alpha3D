#pragma once

#include "renderer/Model.h"
#include "renderer/Shader.h"
#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

class Scene;
class Camera;
class RenderProfiler;
class SkyAtmosphere;
class SunLight;

class IBL {
public:
    static constexpr int SKY_IBL_SLICES = 24;
    static constexpr float SKY_IBL_MIN_LATITUDE = -5.0f;
    static constexpr float SKY_IBL_MAX_LATITUDE = 90.0f;

    rhi::TextureHandle envCubemap{};
    rhi::TextureHandle irradianceMap{};
    rhi::TextureHandle prefilterMap{};
    rhi::TextureHandle brdfLUTTexture{};
    rhi::TextureHandle skyIrradianceArray{};
    rhi::TextureHandle skyPrefilterArray{};
    rhi::TextureHandle ltc1Texture{};
    rhi::TextureHandle ltc2Texture{};

    void Render(Scene& scene, Camera& camera, RenderProfiler& profiler);
    void RenderSkyAtmosphereTable(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera, RenderProfiler& profiler);
    void EnsurePersistentResources();
    void AddSkyAtmosphereTablePass(
        rg::RenderGraph& graph,
        SkyAtmosphere& atmosphere,
        const SunLight& referenceSun,
        Camera& camera,
        rg::RGTextureHandle rgTransmittanceLUT,
        rg::RGTextureHandle rgSkyViewLUT,
        rg::RGTextureHandle& outSkyIrradianceArray,
        rg::RGTextureHandle& outSkyPrefilterArray
    );
    void Bind(Shader& shader, const SunLight& sunLight) const;
    void BindSkyIrradianceArray(unsigned int slot) const;
    static float LatitudeToSlice(float latitude);
    static float SliceToLatitude(int sliceIndex);

    IBL() = default;
    ~IBL();

    IBL(const IBL&) = delete;
    IBL& operator=(const IBL&) = delete;

    void MarkDirty() { dirty = true; }
    bool IsDirty() const { return dirty; }
    void MarkSkyTableDirty() { skyTableDirty = true; }
    bool IsSkyTableDirty() const { return skyTableDirty; }
    void Unload();

private:
    void EnsureQuadBuffer();
    void DrawFullscreenQuad();
    void BakeBRDFLUT();
    void BakeSkyAtmosphereTableImpl(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera);

    bool dirty = true;
    bool skyTableDirty = true;
    float bakedSkyReferenceIntensity = 10.0f;
    Model cubeModel = Model::Cube();

    Shader irradiance_shader{ "shaders/pbr/irradiance_convolution.vert", "shaders/pbr/irradiance_convolution.frag" };
    Shader prefilter_shader{ "shaders/pbr/prefilter_convolution.vert", "shaders/pbr/prefilter_convolution.frag" };
    Shader brdf_integrate_shader{ "shaders/pbr/brdf_integrate.vert", "shaders/pbr/brdf_integrate.frag" };

    rhi::BufferHandle m_quadVbo{};
};
