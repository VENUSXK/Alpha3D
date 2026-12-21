#pragma once

#include <cstdint>
#include <string>

#include "rendergraph/RenderGraphTypes.h"
#include "rhi/RHITypes.h"

namespace rg {

class RenderGraph;

struct RGDebugPreviewState {
    std::string selectedTextureName; // Empty = None (disabled)
    int layerOrSlice = 0;
    int cubeFace = 0;                // 0..5 for Cubemap / CubemapArray
    int mipLevel = 0;
    int channelMode = 0;             // 0=Auto, 1=R, 2=G, 3=B, 4=A
    bool fullscreen = false;         // false = Picture-in-Picture overlay, true = Fullscreen
    float pipScale = 0.38f;
    bool remapDepth = true;
    float depthPower = 32.0f;
    bool tonemapHDR = true;
    float exposure = 0.0f;
    bool dumpGraphNextFrame = false;
};

class RenderGraphDebugPreview {
public:
    RenderGraphDebugPreview() = default;
    ~RenderGraphDebugPreview();

    RenderGraphDebugPreview(const RenderGraphDebugPreview&) = delete;
    RenderGraphDebugPreview& operator=(const RenderGraphDebugPreview&) = delete;

    void Shutdown();

    // Appends an optional "RenderGraph/DebugPreview" Swapchain pass when a valid texture is selected.
    // Declares builder.Read(target) so its producer pass stays alive and Sync2 barriers are emitted automatically.
    void AddPass(
        RenderGraph& graph,
        const RGDebugPreviewState& state,
        uint32_t swapchainWidth,
        uint32_t swapchainHeight
    );

private:
    void EnsureResourcesInitialized();

    rhi::ShaderHandle m_previewShader{};
    rhi::SamplerHandle m_rawLinearSampler{};
    rhi::SamplerHandle m_rawNearestSampler{};

    // 1x1 dummy textures per sampler dimension to satisfy strict GLSL/Vulkan descriptor type validation
    rhi::TextureHandle m_dummy2D{};
    rhi::TextureHandle m_dummy2DArray{};
    rhi::TextureHandle m_dummy3D{};
    rhi::TextureHandle m_dummyCube{};
    rhi::TextureHandle m_dummyCubeArray{};
};

} // namespace rg
