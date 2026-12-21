#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "rendergraph/RenderGraphBuilder.h"
#include "rendergraph/RenderGraphTypes.h"

class RenderProfiler;

namespace rg {

class RenderGraph {
public:
    using SetupCallback = std::function<void(RenderGraphBuilder&)>;
    using ExecuteCallback = std::function<void(const RenderGraphContext&)>;

    RenderGraph() = default;
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    // Resets per-frame DAG declarations while retaining pooled transient GPU textures
    void BeginFrame();

    // Releases all cached transient GPU textures (call before RHIDevice shutdown)
    void Shutdown();

    RGTextureHandle CreateTexture(const char* name, const RGTextureDesc& desc);

    RGTextureHandle ImportTexture(
        const char* name,
        rhi::TextureHandle handle,
        const RGTextureDesc& desc,
        const RGResourceState& initialState = { rhi::PipelineStage::FragmentShader, rhi::AccessFlags::ShaderSampledRead, rhi::TextureLayout::General },
        rhi::TextureLayout finalLayout = rhi::TextureLayout::General
    );

    // Marks a texture as required output so its producer chain survives dead-pass culling
    void ExportTexture(RGTextureHandle handle, rhi::TextureLayout finalLayout = rhi::TextureLayout::General);

    RGPassHandle AddPass(const char* name, const SetupCallback& setup, ExecuteCallback execute);

    // Performs backward liveness analysis (dead-pass culling), topological sort,
    // transient texture allocation, and Sync2 + Unified Layout barrier derivation.
    void Compile();

    // Executes compiled live passes in topological order, emitting Sync2 barriers,
    // RHI debug labels, and RenderProfiler scopes automatically.
    void Execute(rhi::RHICommandList& cmd, RenderProfiler* profiler = nullptr);

    // Dump compiled DAG execution order, culled passes, and derived Sync2 barriers to log
    void DumpGraphToLog() const;

    rhi::TextureHandle GetResolvedTexture(RGTextureHandle handle) const;
    RGTextureHandle FindTexture(const std::string& name) const;
    const RGTextureDesc* GetTextureDesc(RGTextureHandle handle) const;
    const std::vector<RGDebugTextureInfo>& GetDebugTextures() const { return m_debugTextures; }
    const std::vector<RGPassStats>& GetPassStats() const { return m_passStats; }
    uint32_t GetTotalPassCount() const { return static_cast<uint32_t>(m_passes.size()); }
    uint32_t GetExecutedPassCount() const { return static_cast<uint32_t>(m_executionOrder.size()); }
    uint32_t GetCulledPassCount() const { return GetTotalPassCount() - GetExecutedPassCount(); }
    uint32_t GetTransientPoolSize() const { return static_cast<uint32_t>(m_transientPool.size()); }

private:
    friend class RenderGraphBuilder;

    struct ResourceAccessDecl {
        RGTextureHandle texture{};
        rhi::PipelineStage stage = rhi::PipelineStage::None;
        rhi::AccessFlags access = rhi::AccessFlags::None;
        rhi::TextureLayout layout = rhi::TextureLayout::General;
        bool isWrite = false;
    };

    struct TextureNode {
        std::string name;
        RGTextureDesc desc{};
        rhi::TextureHandle rhiHandle{};
        bool imported = false;
        bool exported = false;
        bool alive = false;
        RGResourceState initialState{};
        rhi::TextureLayout finalLayout = rhi::TextureLayout::General;

        // Dependency tracking during graph construction
        int32_t lastWriterPass = -1;
        std::vector<uint32_t> readersSinceLastWrite;
    };

    struct PassNode {
        std::string name;
        ExecuteCallback execute;
        std::vector<ResourceAccessDecl> accesses;

        bool autoBeginRendering = false;
        bool targetSwapchain = false;
        bool hasColorTarget = false;
        RGAttachmentInfo colorTarget{};
        bool hasDepthTarget = false;
        RGAttachmentInfo depthTarget{};
        uint32_t renderWidth = 0;
        uint32_t renderHeight = 0;

        bool hasSideEffect = false;
        bool alive = false;

        std::vector<uint32_t> dependencies; // Prerequisite pass indices
        std::vector<rhi::TextureBarrierDesc> preBarriers;
        std::vector<std::string> barrierDescriptions;
    };

    struct PooledTransientTexture {
        RGTextureDesc desc{};
        rhi::TextureHandle handle{};
        std::string debugName;
        bool inUseThisFrame = false;
        uint32_t unusedFrames = 0;
    };

    void AddDependencyEdge(uint32_t producerPass, uint32_t consumerPass);
    rhi::TextureHandle AcquireTransientTexture(const std::string& name, const RGTextureDesc& desc);
    static bool TextureDescsCompatible(const RGTextureDesc& a, const RGTextureDesc& b) noexcept;

    std::vector<TextureNode> m_textures;
    std::vector<PassNode> m_passes;
    std::vector<uint32_t> m_executionOrder;
    std::vector<rhi::TextureBarrierDesc> m_epilogueBarriers;
    int32_t m_lastSwapchainWriterPass = -1;

    std::vector<PooledTransientTexture> m_transientPool;
    std::vector<RGDebugTextureInfo> m_debugTextures;
    std::vector<RGPassStats> m_passStats;
};

} // namespace rg
