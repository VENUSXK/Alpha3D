#pragma once

#include <glm/glm.hpp>

#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {
class RenderGraph;
}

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

    // Registers half-res GTAO Horizon + H/V Bilateral Blur passes into RenderGraph.
    // When neither GTAO nor ContactShadows is read downstream, RenderGraph culls all 3 passes automatically.
    rg::RGTextureHandle AddPasses(
        rg::RenderGraph& graph,
        rg::RGTextureHandle sceneDepth,
        const glm::mat4& projection,
        const glm::vec3& viewSunDir,
        uint32_t fullWidth,
        uint32_t fullHeight,
        int frameIndex
    );

    void Unload();

private:
    void EnsureShadersInitialized();

    rhi::ShaderHandle m_gtaoShader{};
    rhi::ShaderHandle m_blurShader{};
    rhi::BufferHandle m_gtaoUbo{};
};
