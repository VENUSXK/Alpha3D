#pragma once

#include <glm/glm.hpp>

#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

class PostProcess {
public:
    float exposure = 0.0f;
    float gamma = 2.2f;
    int toneMappingMode = 1; // 0 = Reinhard, 1 = ACES Filmic

    bool enableTAA = true;
    float taaBlend = 0.10f;
    float taaVarianceGamma = 1.25f;

    bool enableBloom = true;
    float bloomThreshold = 1.15f;
    float bloomSoftKnee = 0.5f;
    float bloomIntensity = 0.30f;
    float bloomFilterRadius = 1.0f; // Source-mip texel radius for 3x3 tent upsample
    float bloomScatter = 0.72f;
    float bloomMaxBrightness = 32.0f;

    PostProcess();
    ~PostProcess();

    glm::vec2 GetTAAJitterNDC(int width, int height) const;
    void ResetTAAHistory();

    // Registers TAA, 5-mip Bloom downsample/upsample, and Tonemap passes into RenderGraph.
    // Disabled passes (TAA off or Bloom off) are left unread by Tonemap and culled automatically.
    // If explicitOutputTarget is valid (e.g. Capture RGBA8), Tonemap writes & exports it;
    // otherwise Tonemap writes to the Swapchain backbuffer.
    void AddPasses(
        rg::RenderGraph& graph,
        rg::RGTextureHandle sceneColorHdr,
        rg::RGTextureHandle sceneDepth,
        const glm::mat4& unjitteredProjection,
        const glm::mat4& view,
        const glm::vec3& cameraPos,
        uint32_t width,
        uint32_t height,
        bool allowTAA,
        rg::RGTextureHandle explicitOutputTarget = {}
    );

private:
    static constexpr int BLOOM_MIP_COUNT = 7;
    void EnsureShadersInitialized();
    void EnsureTAAHistoryTextures(int width, int height);

    rhi::ShaderHandle m_tonemapShader{};
    rhi::ShaderHandle m_taaShader{};
    rhi::ShaderHandle m_bloomDownsampleShader{};
    rhi::ShaderHandle m_bloomUpsampleShader{};
    rhi::BufferHandle m_taaUbo{};

    // Persistent ping-pong history imported into RenderGraph each frame
    rhi::TextureHandle m_taaHistory[2]{};
    int taaWriteIndex = 0;
    int taaFrameIndex = 0;
    int taaWidth = 0;
    int taaHeight = 0;
    bool taaHistoryValid = false;
    glm::mat4 prevViewProj = glm::mat4(1.0f);
    glm::vec3 prevCameraPos = glm::vec3(0.0f);
};
