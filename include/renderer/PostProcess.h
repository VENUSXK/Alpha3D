#pragma once

#include <glm/glm.hpp>

#include "rhi/RHITypes.h"

namespace rhi {
struct RenderingInfo;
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
    float bloomThreshold = 1.2f;
    float bloomSoftKnee = 0.5f;
    float bloomIntensity = 0.08f;
    float bloomFilterRadius = 0.005f;

    PostProcess();
    ~PostProcess();

    glm::vec2 GetTAAJitterNDC(int width, int height) const;

    rhi::TextureHandle ResolveTAA(
        rhi::TextureHandle currentHdrTexture,
        rhi::TextureHandle sceneDepthTexture,
        const glm::mat4& unjitteredProjection,
        const glm::mat4& view,
        const glm::vec3& cameraPos,
        int width,
        int height
    );

    void ResetTAAHistory();
    void RenderToTarget(rhi::TextureHandle hdrTexture, const rhi::RenderingInfo& targetInfo);

private:
    static constexpr int BLOOM_MIP_COUNT = 5;
    void EnsureShadersInitialized();
    rhi::TextureHandle RenderBloom(rhi::TextureHandle hdrTexture, int width, int height);
    void RecordTonemapDraw(rhi::TextureHandle hdrTexture, rhi::TextureHandle bloomTex);

    rhi::ShaderHandle m_tonemapShader{};
    rhi::ShaderHandle m_taaShader{};
    rhi::ShaderHandle m_bloomDownsampleShader{};
    rhi::ShaderHandle m_bloomUpsampleShader{};

    rhi::TextureHandle m_taaHistory[2]{};
    int taaWriteIndex = 0;
    int taaFrameIndex = 0;
    int taaWidth = 0;
    int taaHeight = 0;
    bool taaHistoryValid = false;
    glm::mat4 prevViewProj = glm::mat4(1.0f);
    glm::vec3 prevCameraPos = glm::vec3(0.0f);

    rhi::TextureHandle m_bloomMips[BLOOM_MIP_COUNT]{};
    glm::ivec2 bloomMipSizes[BLOOM_MIP_COUNT] = {};
    int bloomSourceWidth = 0;
    int bloomSourceHeight = 0;
};
