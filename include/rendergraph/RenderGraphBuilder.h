#pragma once

#include <cstdint>

#include "rendergraph/RenderGraphTypes.h"

class RenderProfiler;

namespace rhi {
class RHICommandList;
}

namespace rg {

class RenderGraph;

class RenderGraphContext {
public:
    RenderGraphContext(const RenderGraph& graph, rhi::RHICommandList& cmd, RenderProfiler* profiler = nullptr)
        : m_graph(graph), m_cmd(cmd), m_profiler(profiler) {
    }

    rhi::RHICommandList& GetCommandList() const { return m_cmd; }
    RenderProfiler* GetProfiler() const { return m_profiler; }
    rhi::TextureHandle GetTexture(RGTextureHandle handle) const;

private:
    const RenderGraph& m_graph;
    rhi::RHICommandList& m_cmd;
    RenderProfiler* m_profiler = nullptr;
};

class RenderGraphBuilder {
public:
    RenderGraphBuilder(RenderGraph& graph, uint32_t passIndex)
        : m_graph(graph), m_passIndex(passIndex) {
    }

    RGTextureHandle CreateTexture(const char* name, const RGTextureDesc& desc);
    RGTextureHandle ImportTexture(
        const char* name,
        rhi::TextureHandle handle,
        const RGTextureDesc& desc,
        const RGResourceState& initialState = { rhi::PipelineStage::FragmentShader, rhi::AccessFlags::ShaderSampledRead, rhi::TextureLayout::General },
        rhi::TextureLayout finalLayout = rhi::TextureLayout::General
    );

    // Declares a shader sampled read dependency on `texture`
    RGTextureHandle Read(
        RGTextureHandle texture,
        rhi::PipelineStage stage = rhi::PipelineStage::FragmentShader
    );

    // Declares a color attachment target (automatically opens/closes BeginRendering/EndRendering around execute)
    RGTextureHandle SetColorTarget(const RGAttachmentInfo& attachment);
    RGTextureHandle SetColorTarget(
        RGTextureHandle texture,
        rhi::LoadOp loadOp = rhi::LoadOp::Clear,
        const rhi::ClearColorValue& clearColor = { 0.0f, 0.0f, 0.0f, 1.0f },
        uint32_t mipLevel = 0,
        uint32_t layerOrSlice = 0,
        bool bindLayer = false
    );

    // Declares a depth attachment target (automatically opens/closes BeginRendering/EndRendering around execute)
    RGTextureHandle SetDepthTarget(const RGAttachmentInfo& attachment);
    RGTextureHandle SetDepthTarget(
        RGTextureHandle texture,
        rhi::LoadOp loadOp = rhi::LoadOp::Clear,
        float clearDepth = 1.0f,
        rhi::StoreOp storeOp = rhi::StoreOp::Store,
        uint32_t mipLevel = 0,
        uint32_t layerOrSlice = 0,
        bool bindLayer = false
    );

    // Declares an explicit write for custom multi-slice / multi-face passes that manage BeginRendering internally
    RGTextureHandle Write(
        RGTextureHandle texture,
        rhi::PipelineStage stage = rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags access = rhi::AccessFlags::ColorAttachmentWrite
    );

    // Sets explicit render area for auto-scoped BeginRendering (if omitted, inferred from first attachment dimensions)
    void SetRenderArea(uint32_t width, uint32_t height);

    // Marks a pass as targeting the default Swapchain backbuffer
    void SetSwapchainTarget(
        uint32_t width,
        uint32_t height,
        rhi::LoadOp colorLoad = rhi::LoadOp::Clear,
        const rhi::ClearColorValue& clearColor = { 0.0f, 0.0f, 0.0f, 1.0f },
        bool hasDepth = false,
        rhi::LoadOp depthLoad = rhi::LoadOp::Clear
    );

    // Prevents Dead-Pass Culling even if no exported texture depends on this pass
    void MarkSideEffect();

private:
    RenderGraph& m_graph;
    uint32_t m_passIndex = 0;
};

} // namespace rg
