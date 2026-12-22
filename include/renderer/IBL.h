#pragma once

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
        rg::RGTextureHandle rgMultiScatteringLUT,
        rg::RGTextureHandle rgSkyViewLUT,
        rg::RGTextureHandle& outSkyIrradianceArray,
        rg::RGTextureHandle& outSkyPrefilterArray
    );
    void FillSkyIBLParams(const SunLight& sunLight, SkyIBLParamsGPU& outParams) const;
    void BindMainPassTextures(rhi::RHICommandList& cmd) const;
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
    void EnsureShadersAndBuffers();
    void EnsureQuadBuffer();
    void DrawFullscreenQuad();
    void BakeBRDFLUT();
    void BakeSkyAtmosphereTableImpl(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera);

    bool dirty = true;
    bool skyTableDirty = true;
    float bakedSkyReferenceIntensity = 10.0f;
    Model cubeModel = Model::Cube();

    rhi::ShaderHandle m_irradianceShader{};
    rhi::ShaderHandle m_prefilterShader{};
    rhi::ShaderHandle m_brdfIntegrateShader{};
    rhi::BufferHandle m_convUbo{};
    rhi::BufferHandle m_quadVbo{};
};
