#pragma once

#include <glm/glm.hpp>

#include "rhi/RHITypes.h"

class RenderProfiler;

class GTAO {
public:
    bool enabled = true;
    float radius = 8.0f;
    float strength = 3.0f;
    bool multiBounce = true;
    bool debugView = false;

    bool enableContactShadows = true;
    float contactShadowLength = 2.0f;
    float contactShadowThickness = 0.5f;

    GTAO();
    ~GTAO();

    rhi::TextureHandle Render(
        rhi::TextureHandle sceneDepthTexture,
        const glm::mat4& projection,
        const glm::vec3& viewSunDir,
        int fullWidth,
        int fullHeight,
        int frameIndex,
        RenderProfiler& profiler
    );

    rhi::TextureHandle GetTextureHandle() const { return m_gtaoTextures[0]; }
    void Unload();

private:
    void EnsureShadersInitialized();

    rhi::ShaderHandle m_gtaoShader{};
    rhi::ShaderHandle m_blurShader{};
    rhi::TextureHandle m_gtaoTextures[2]{};
    int width = 0;
    int height = 0;
};
