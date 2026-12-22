#include "rendergraph/RenderGraph.h"

#include <algorithm>
#include <queue>
#include <sstream>

#include "core/Log.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "utils/RenderProfiler.h"

namespace rg {

namespace {

constexpr uint32_t kWriteAccessMask =
    static_cast<uint32_t>(rhi::AccessFlags::ShaderStorageWrite) |
    static_cast<uint32_t>(rhi::AccessFlags::ColorAttachmentWrite) |
    static_cast<uint32_t>(rhi::AccessFlags::DepthStencilWrite) |
    static_cast<uint32_t>(rhi::AccessFlags::TransferWrite);

constexpr bool HasWriteAccess(rhi::AccessFlags flags) noexcept {
    return (static_cast<uint32_t>(flags) & kWriteAccessMask) != 0;
}

const char* StageToShortString(rhi::PipelineStage stage) {
    const uint32_t s = static_cast<uint32_t>(stage);
    if (s & static_cast<uint32_t>(rhi::PipelineStage::ColorAttachmentOutput)) return "ColorOut";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::LateFragmentTests))     return "DepthOut";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::EarlyFragmentTests))    return "EarlyZ";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::FragmentShader))        return "FragShader";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::ComputeShader))         return "Compute";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::Transfer))              return "Transfer";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::TopOfPipe))             return "TopOfPipe";
    if (s & static_cast<uint32_t>(rhi::PipelineStage::AllCommands))           return "AllCmds";
    return "None";
}

const char* LayoutToShortString(rhi::TextureLayout layout) {
    switch (layout) {
        case rhi::TextureLayout::Undefined: return "Undefined";
        case rhi::TextureLayout::General:   return "General";
        case rhi::TextureLayout::Present:   return "Present";
    }
    return "General";
}

} // namespace

// ============================================================================
// RenderGraphContext & RenderGraphBuilder
// ============================================================================

rhi::TextureHandle RenderGraphContext::GetTexture(RGTextureHandle handle) const {
    return m_graph.GetResolvedTexture(handle);
}

RGTextureHandle RenderGraphBuilder::CreateTexture(const char* name, const RGTextureDesc& desc) {
    return m_graph.CreateTexture(name, desc);
}

RGTextureHandle RenderGraphBuilder::ImportTexture(
    const char* name,
    rhi::TextureHandle handle,
    const RGTextureDesc& desc,
    const RGResourceState& initialState,
    rhi::TextureLayout finalLayout
) {
    return m_graph.ImportTexture(name, handle, desc, initialState, finalLayout);
}

RGTextureHandle RenderGraphBuilder::Read(RGTextureHandle texture, rhi::PipelineStage stage) {
    if (!texture.IsValid() || texture.id > m_graph.m_textures.size()) return {};
    auto& texNode = m_graph.m_textures[texture.id - 1];
    auto& passNode = m_graph.m_passes[m_passIndex];

    if (texNode.lastWriterPass >= 0 && static_cast<uint32_t>(texNode.lastWriterPass) != m_passIndex) {
        m_graph.AddDependencyEdge(static_cast<uint32_t>(texNode.lastWriterPass), m_passIndex);
    }
    texNode.readersSinceLastWrite.push_back(m_passIndex);

    passNode.accesses.push_back({
        texture,
        stage,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        false
    });
    return texture;
}

RGTextureHandle RenderGraphBuilder::Write(RGTextureHandle texture, rhi::PipelineStage stage, rhi::AccessFlags access) {
    if (!texture.IsValid() || texture.id > m_graph.m_textures.size()) return {};
    auto& texNode = m_graph.m_textures[texture.id - 1];
    auto& passNode = m_graph.m_passes[m_passIndex];

    if (texNode.lastWriterPass >= 0 && static_cast<uint32_t>(texNode.lastWriterPass) != m_passIndex) {
        m_graph.AddDependencyEdge(static_cast<uint32_t>(texNode.lastWriterPass), m_passIndex);
    }
    for (uint32_t readerIdx : texNode.readersSinceLastWrite) {
        if (readerIdx != m_passIndex) {
            m_graph.AddDependencyEdge(readerIdx, m_passIndex);
        }
    }
    texNode.readersSinceLastWrite.clear();
    texNode.lastWriterPass = static_cast<int32_t>(m_passIndex);

    passNode.accesses.push_back({
        texture,
        stage,
        access,
        rhi::TextureLayout::General,
        true
    });
    return texture;
}

RGTextureHandle RenderGraphBuilder::SetColorTarget(const RGAttachmentInfo& attachment) {
    auto& passNode = m_graph.m_passes[m_passIndex];
    passNode.autoBeginRendering = true;
    passNode.hasColorTarget = true;
    passNode.colorTarget = attachment;

    rhi::AccessFlags access = rhi::AccessFlags::ColorAttachmentWrite;
    if (attachment.loadOp == rhi::LoadOp::Load) {
        access = access | rhi::AccessFlags::ColorAttachmentRead;
    }
    return Write(attachment.texture, rhi::PipelineStage::ColorAttachmentOutput, access);
}

RGTextureHandle RenderGraphBuilder::SetColorTarget(
    RGTextureHandle texture,
    rhi::LoadOp loadOp,
    const rhi::ClearColorValue& clearColor,
    uint32_t mipLevel,
    uint32_t layerOrSlice,
    bool bindLayer
) {
    RGAttachmentInfo att{};
    att.texture = texture;
    att.mipLevel = mipLevel;
    att.layerOrSlice = layerOrSlice;
    att.bindLayer = bindLayer;
    att.loadOp = loadOp;
    att.storeOp = rhi::StoreOp::Store;
    att.clearColor = clearColor;
    return SetColorTarget(att);
}

RGTextureHandle RenderGraphBuilder::SetDepthTarget(const RGAttachmentInfo& attachment) {
    auto& passNode = m_graph.m_passes[m_passIndex];
    passNode.autoBeginRendering = true;
    passNode.hasDepthTarget = true;
    passNode.depthTarget = attachment;

    rhi::AccessFlags access = rhi::AccessFlags::DepthStencilWrite;
    if (attachment.loadOp == rhi::LoadOp::Load) {
        access = access | rhi::AccessFlags::DepthStencilRead;
    }
    return Write(
        attachment.texture,
        rhi::PipelineStage::EarlyFragmentTests | rhi::PipelineStage::LateFragmentTests,
        access
    );
}

RGTextureHandle RenderGraphBuilder::SetDepthTarget(
    RGTextureHandle texture,
    rhi::LoadOp loadOp,
    float clearDepth,
    rhi::StoreOp storeOp,
    uint32_t mipLevel,
    uint32_t layerOrSlice,
    bool bindLayer
) {
    RGAttachmentInfo att{};
    att.texture = texture;
    att.mipLevel = mipLevel;
    att.layerOrSlice = layerOrSlice;
    att.bindLayer = bindLayer;
    att.loadOp = loadOp;
    att.storeOp = storeOp;
    att.clearDepth = clearDepth;
    return SetDepthTarget(att);
}

void RenderGraphBuilder::SetRenderArea(uint32_t width, uint32_t height) {
    auto& passNode = m_graph.m_passes[m_passIndex];
    passNode.renderWidth = width;
    passNode.renderHeight = height;
}

void RenderGraphBuilder::SetSwapchainTarget(
    uint32_t width,
    uint32_t height,
    rhi::LoadOp colorLoad,
    const rhi::ClearColorValue& clearColor,
    bool hasDepth,
    rhi::LoadOp depthLoad
) {
    auto& passNode = m_graph.m_passes[m_passIndex];
    if (m_graph.m_lastSwapchainWriterPass >= 0 && static_cast<uint32_t>(m_graph.m_lastSwapchainWriterPass) != m_passIndex) {
        m_graph.AddDependencyEdge(static_cast<uint32_t>(m_graph.m_lastSwapchainWriterPass), m_passIndex);
    }
    m_graph.m_lastSwapchainWriterPass = static_cast<int32_t>(m_passIndex);

    passNode.autoBeginRendering = true;
    passNode.targetSwapchain = true;
    passNode.hasSideEffect = true;
    passNode.renderWidth = width;
    passNode.renderHeight = height;
    passNode.hasColorTarget = true;
    passNode.colorTarget.loadOp = colorLoad;
    passNode.colorTarget.storeOp = rhi::StoreOp::Store;
    passNode.colorTarget.clearColor = clearColor;
    passNode.hasDepthTarget = hasDepth;
    if (hasDepth) {
        passNode.depthTarget.loadOp = depthLoad;
        passNode.depthTarget.storeOp = rhi::StoreOp::DontCare;
        passNode.depthTarget.clearDepth = 1.0f;
    }
}

void RenderGraphBuilder::MarkSideEffect() {
    m_graph.m_passes[m_passIndex].hasSideEffect = true;
}

// ============================================================================
// RenderGraph Core
// ============================================================================

RenderGraph::~RenderGraph() {
    Shutdown();
}

void RenderGraph::Shutdown() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (auto& entry : m_transientPool) {
            if (entry.handle) device.DestroyTexture(entry.handle);
            entry.handle = {};
        }
    }
    m_transientPool.clear();
    m_textures.clear();
    m_passes.clear();
    m_executionOrder.clear();
    m_epilogueBarriers.clear();
    m_lastSwapchainWriterPass = -1;
    m_debugTextures.clear();
    m_passStats.clear();
}

void RenderGraph::BeginFrame() {
    m_textures.clear();
    m_passes.clear();
    m_executionOrder.clear();
    m_epilogueBarriers.clear();
    m_lastSwapchainWriterPass = -1;
    m_debugTextures.clear();
    m_passStats.clear();

    for (auto& entry : m_transientPool) {
        entry.inUseThisFrame = false;
    }
}

RGTextureHandle RenderGraph::CreateTexture(const char* name, const RGTextureDesc& desc) {
    TextureNode node{};
    node.name = name ? name : "TransientTex";
    node.desc = desc;
    node.desc.width = std::max(node.desc.width, 1u);
    node.desc.height = std::max(node.desc.height, 1u);
    node.desc.depthOrLayers = std::max(node.desc.depthOrLayers, 1u);
    node.imported = false;
    node.initialState = { rhi::PipelineStage::None, rhi::AccessFlags::None, rhi::TextureLayout::Undefined };
    node.finalLayout = rhi::TextureLayout::General;

    m_textures.push_back(std::move(node));
    return RGTextureHandle{ static_cast<uint32_t>(m_textures.size()) };
}

RGTextureHandle RenderGraph::ImportTexture(
    const char* name,
    rhi::TextureHandle handle,
    const RGTextureDesc& desc,
    const RGResourceState& initialState,
    rhi::TextureLayout finalLayout
) {
    TextureNode node{};
    node.name = name ? name : "ImportedTex";
    node.desc = desc;
    node.rhiHandle = handle;
    node.imported = true;
    node.initialState = initialState;
    node.finalLayout = finalLayout;

    m_textures.push_back(std::move(node));
    return RGTextureHandle{ static_cast<uint32_t>(m_textures.size()) };
}

void RenderGraph::ExportTexture(RGTextureHandle handle, rhi::TextureLayout finalLayout) {
    if (!handle.IsValid() || handle.id > m_textures.size()) return;
    TextureNode& node = m_textures[handle.id - 1];
    node.exported = true;
    node.finalLayout = finalLayout;
}

RGPassHandle RenderGraph::AddPass(const char* name, const SetupCallback& setup, ExecuteCallback execute) {
    const uint32_t passIndex = static_cast<uint32_t>(m_passes.size());
    PassNode node{};
    node.name = name ? name : "UnnamedPass";
    node.execute = std::move(execute);
    m_passes.push_back(std::move(node));

    RenderGraphBuilder builder(*this, passIndex);
    if (setup) setup(builder);

    return RGPassHandle{ passIndex + 1 };
}

void RenderGraph::AddDependencyEdge(uint32_t producerPass, uint32_t consumerPass) {
    if (producerPass == consumerPass || consumerPass >= m_passes.size()) return;
    auto& deps = m_passes[consumerPass].dependencies;
    if (std::find(deps.begin(), deps.end(), producerPass) == deps.end()) {
        deps.push_back(producerPass);
    }
}

bool RenderGraph::TextureDescsCompatible(const RGTextureDesc& a, const RGTextureDesc& b) noexcept {
    return a.type == b.type &&
           a.format == b.format &&
           a.width == b.width &&
           a.height == b.height &&
           a.depthOrLayers == b.depthOrLayers &&
           a.mipLevels == b.mipLevels &&
           a.usage == b.usage &&
           a.defaultSampler == b.defaultSampler;
}

rhi::TextureHandle RenderGraph::AcquireTransientTexture(const std::string& name, const RGTextureDesc& desc) {
    // Prefer exact debug-name match first to keep RenderDoc resource labels stable across frames
    for (auto& entry : m_transientPool) {
        if (!entry.inUseThisFrame && entry.debugName == name && TextureDescsCompatible(entry.desc, desc)) {
            entry.inUseThisFrame = true;
            entry.unusedFrames = 0;
            return entry.handle;
        }
    }
    for (auto& entry : m_transientPool) {
        if (!entry.inUseThisFrame && TextureDescsCompatible(entry.desc, desc)) {
            entry.inUseThisFrame = true;
            entry.unusedFrames = 0;
            return entry.handle;
        }
    }

    RGTextureDesc createDesc = desc;
    createDesc.debugName = name.c_str();
    rhi::TextureHandle handle = rhi::GetDevice().CreateTexture(createDesc);

    PooledTransientTexture pooled{};
    pooled.desc = desc;
    pooled.handle = handle;
    pooled.debugName = name;
    pooled.inUseThisFrame = true;
    pooled.unusedFrames = 0;
    m_transientPool.push_back(std::move(pooled));
    return handle;
}

void RenderGraph::Compile() {
    const uint32_t numPasses = static_cast<uint32_t>(m_passes.size());
    const uint32_t numTextures = static_cast<uint32_t>(m_textures.size());

    // 1) Backward Liveness Analysis (Dead-Pass Culling)
    std::queue<uint32_t> worklist;
    for (uint32_t p = 0; p < numPasses; ++p) {
        if (m_passes[p].hasSideEffect) {
            m_passes[p].alive = true;
            worklist.push(p);
        }
    }
    for (uint32_t t = 0; t < numTextures; ++t) {
        if (m_textures[t].exported && m_textures[t].lastWriterPass >= 0) {
            const uint32_t writer = static_cast<uint32_t>(m_textures[t].lastWriterPass);
            if (!m_passes[writer].alive) {
                m_passes[writer].alive = true;
                worklist.push(writer);
            }
        }
    }

    while (!worklist.empty()) {
        const uint32_t curr = worklist.front();
        worklist.pop();
        for (uint32_t dep : m_passes[curr].dependencies) {
            if (!m_passes[dep].alive) {
                m_passes[dep].alive = true;
                worklist.push(dep);
            }
        }
    }

    for (uint32_t p = 0; p < numPasses; ++p) {
        if (!m_passes[p].alive) continue;
        for (const auto& acc : m_passes[p].accesses) {
            if (acc.texture.IsValid() && acc.texture.id <= numTextures) {
                m_textures[acc.texture.id - 1].alive = true;
            }
        }
    }

    // 2) Topological Sort (Kahn's Algorithm preserving registration order on ties)
    std::vector<uint32_t> inDegree(numPasses, 0);
    std::vector<std::vector<uint32_t>> dependents(numPasses);
    for (uint32_t p = 0; p < numPasses; ++p) {
        if (!m_passes[p].alive) continue;
        for (uint32_t dep : m_passes[p].dependencies) {
            if (!m_passes[dep].alive) continue;
            dependents[dep].push_back(p);
            ++inDegree[p];
        }
    }

    std::priority_queue<uint32_t, std::vector<uint32_t>, std::greater<uint32_t>> ready;
    for (uint32_t p = 0; p < numPasses; ++p) {
        if (m_passes[p].alive && inDegree[p] == 0) {
            ready.push(p);
        }
    }

    m_executionOrder.clear();
    m_executionOrder.reserve(numPasses);
    while (!ready.empty()) {
        const uint32_t p = ready.top();
        ready.pop();
        m_executionOrder.push_back(p);
        for (uint32_t next : dependents[p]) {
            if (--inDegree[next] == 0) {
                ready.push(next);
            }
        }
    }

    // 3) Allocate live transient textures & evict stale unused pool entries
    for (uint32_t t = 0; t < numTextures; ++t) {
        TextureNode& tex = m_textures[t];
        if (tex.alive && !tex.imported) {
            tex.rhiHandle = AcquireTransientTexture(tex.name, tex.desc);
        }
    }

    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (auto it = m_transientPool.begin(); it != m_transientPool.end();) {
            if (!it->inUseThisFrame) {
                if (++it->unusedFrames > 2) {
                    if (it->handle) device.DestroyTexture(it->handle);
                    it = m_transientPool.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }

    // 4) Derive Sync2 + Unified Image Layout Barriers along executionOrder
    std::vector<RGResourceState> trackedStates(numTextures);
    for (uint32_t t = 0; t < numTextures; ++t) {
        trackedStates[t] = m_textures[t].initialState;
    }

    for (uint32_t passIdx : m_executionOrder) {
        PassNode& pass = m_passes[passIdx];
        pass.preBarriers.clear();
        pass.barrierDescriptions.clear();

        for (const ResourceAccessDecl& req : pass.accesses) {
            if (!req.texture.IsValid() || req.texture.id > numTextures) continue;
            const uint32_t tIdx = req.texture.id - 1;
            const TextureNode& tex = m_textures[tIdx];
            if (!tex.rhiHandle.IsValid()) continue;

            RGResourceState& cur = trackedStates[tIdx];
            const bool layoutChange = cur.layout != req.layout;
            const bool hazard = HasWriteAccess(cur.access) || req.isWrite;

            if (!layoutChange && !hazard) {
                // Compatible Read-After-Read: skip redundant barrier (SIGGRAPH 2026 slide 109)
                cur.stage = cur.stage | req.stage;
                cur.access = cur.access | req.access;
                continue;
            }

            rhi::TextureBarrierDesc barrier{};
            barrier.texture = tex.rhiHandle;
            barrier.srcStage = (cur.stage == rhi::PipelineStage::None) ? rhi::PipelineStage::TopOfPipe : cur.stage;
            barrier.srcAccess = cur.access;
            barrier.dstStage = req.stage;
            barrier.dstAccess = req.access;
            barrier.oldLayout = cur.layout;
            barrier.newLayout = req.layout;
            pass.preBarriers.push_back(barrier);

            std::ostringstream oss;
            oss << tex.name << ": " << StageToShortString(barrier.srcStage)
                << "(" << LayoutToShortString(barrier.oldLayout) << ") -> "
                << StageToShortString(barrier.dstStage)
                << "(" << LayoutToShortString(barrier.newLayout) << ")";
            pass.barrierDescriptions.push_back(oss.str());

            cur.stage = req.stage;
            cur.access = req.access;
            cur.layout = req.layout;
        }
    }

    // Epilogue transitions for exported/imported targets needing finalLayout (e.g., Present)
    m_epilogueBarriers.clear();
    for (uint32_t t = 0; t < numTextures; ++t) {
        const TextureNode& tex = m_textures[t];
        if (!tex.alive || !tex.rhiHandle.IsValid()) continue;
        const RGResourceState& cur = trackedStates[t];
        if (tex.finalLayout != cur.layout) {
            rhi::TextureBarrierDesc barrier{};
            barrier.texture = tex.rhiHandle;
            barrier.srcStage = (cur.stage == rhi::PipelineStage::None) ? rhi::PipelineStage::TopOfPipe : cur.stage;
            barrier.srcAccess = cur.access;
            barrier.dstStage = rhi::PipelineStage::AllCommands;
            barrier.dstAccess = rhi::AccessFlags::None;
            barrier.oldLayout = cur.layout;
            barrier.newLayout = tex.finalLayout;
            m_epilogueBarriers.push_back(barrier);
        }
    }

    // 5) Populate Debug Textures & Pass Stats for Editor UI inspection
    m_debugTextures.clear();
    m_debugTextures.reserve(numTextures);
    for (uint32_t t = 0; t < numTextures; ++t) {
        const TextureNode& tex = m_textures[t];
        if (!tex.alive || !tex.rhiHandle.IsValid()) continue;
        RGDebugTextureInfo info{};
        info.name = tex.name;
        info.rgHandle = RGTextureHandle{ t + 1 };
        info.rhiHandle = tex.rhiHandle;
        info.type = tex.desc.type;
        info.format = tex.desc.format;
        info.width = tex.desc.width;
        info.height = tex.desc.height;
        info.depthOrLayers = tex.desc.depthOrLayers;
        info.mipLevels = tex.desc.mipLevels;
        info.imported = tex.imported;
        info.alive = tex.alive;
        m_debugTextures.push_back(std::move(info));
    }

    m_passStats.clear();
    m_passStats.reserve(numPasses);
    for (uint32_t p = 0; p < numPasses; ++p) {
        const PassNode& pass = m_passes[p];
        RGPassStats stats{};
        stats.name = pass.name;
        stats.culled = !pass.alive;
        stats.barriers = pass.barrierDescriptions;
        for (const auto& acc : pass.accesses) {
            if (!acc.texture.IsValid() || acc.texture.id > numTextures) continue;
            const std::string& texName = m_textures[acc.texture.id - 1].name;
            if (acc.isWrite) stats.writes.push_back(texName);
            else stats.reads.push_back(texName);
        }
        m_passStats.push_back(std::move(stats));
    }
}

void RenderGraph::Execute(rhi::RHICommandList& cmd, RenderProfiler* profiler) {
    RenderGraphContext ctx(*this, cmd, profiler);

    for (uint32_t passIdx : m_executionOrder) {
        const PassNode& pass = m_passes[passIdx];

        for (const rhi::TextureBarrierDesc& barrier : pass.preBarriers) {
            cmd.Barrier(barrier);
        }

        rhi::ScopedDebugLabel debugLabel(cmd, pass.name.c_str());
        std::unique_ptr<RenderProfileScope> profileScope;
        if (profiler) {
            profileScope = std::make_unique<RenderProfileScope>(*profiler, pass.name.c_str());
        }

        if (pass.autoBeginRendering) {
            rhi::RenderingInfo info{};
            info.targetSwapchain = pass.targetSwapchain;

            uint32_t areaW = pass.renderWidth;
            uint32_t areaH = pass.renderHeight;

            if (pass.targetSwapchain) {
                if (pass.hasColorTarget) {
                    rhi::RenderingAttachmentDesc colorAtt{};
                    colorAtt.loadOp = pass.colorTarget.loadOp;
                    colorAtt.storeOp = pass.colorTarget.storeOp;
                    colorAtt.clearColor = pass.colorTarget.clearColor;
                    info.colorAttachments.push_back(colorAtt);
                }
                if (pass.hasDepthTarget) {
                    info.hasDepthAttachment = true;
                    info.depthAttachment.loadOp = pass.depthTarget.loadOp;
                    info.depthAttachment.storeOp = pass.depthTarget.storeOp;
                    info.depthAttachment.clearDepth = pass.depthTarget.clearDepth;
                }
            } else {
                if (pass.hasColorTarget && pass.colorTarget.texture.IsValid()) {
                    const TextureNode& tex = m_textures[pass.colorTarget.texture.id - 1];
                    rhi::RenderingAttachmentDesc colorAtt{};
                    colorAtt.texture = tex.rhiHandle;
                    colorAtt.mipLevel = pass.colorTarget.mipLevel;
                    colorAtt.layerOrSlice = pass.colorTarget.layerOrSlice;
                    colorAtt.bindLayer = pass.colorTarget.bindLayer;
                    colorAtt.loadOp = pass.colorTarget.loadOp;
                    colorAtt.storeOp = pass.colorTarget.storeOp;
                    colorAtt.clearColor = pass.colorTarget.clearColor;
                    info.colorAttachments.push_back(colorAtt);
                    if (areaW == 0 || areaH == 0) {
                        areaW = std::max(tex.desc.width >> pass.colorTarget.mipLevel, 1u);
                        areaH = std::max(tex.desc.height >> pass.colorTarget.mipLevel, 1u);
                    }
                }
                if (pass.hasDepthTarget && pass.depthTarget.texture.IsValid()) {
                    const TextureNode& tex = m_textures[pass.depthTarget.texture.id - 1];
                    rhi::RenderingAttachmentDesc depthAtt{};
                    depthAtt.texture = tex.rhiHandle;
                    depthAtt.mipLevel = pass.depthTarget.mipLevel;
                    depthAtt.layerOrSlice = pass.depthTarget.layerOrSlice;
                    depthAtt.bindLayer = pass.depthTarget.bindLayer;
                    depthAtt.loadOp = pass.depthTarget.loadOp;
                    depthAtt.storeOp = pass.depthTarget.storeOp;
                    depthAtt.clearDepth = pass.depthTarget.clearDepth;
                    info.hasDepthAttachment = true;
                    info.depthAttachment = depthAtt;
                    if (areaW == 0 || areaH == 0) {
                        areaW = std::max(tex.desc.width >> pass.depthTarget.mipLevel, 1u);
                        areaH = std::max(tex.desc.height >> pass.depthTarget.mipLevel, 1u);
                    }
                }
            }

            info.renderArea = { 0, 0, areaW, areaH };
            cmd.BeginRendering(info);
            if (pass.execute) pass.execute(ctx);
            cmd.EndRendering();
        } else {
            if (pass.execute) pass.execute(ctx);
        }
    }

    for (const rhi::TextureBarrierDesc& barrier : m_epilogueBarriers) {
        cmd.Barrier(barrier);
    }
}

rhi::TextureHandle RenderGraph::GetResolvedTexture(RGTextureHandle handle) const {
    if (!handle.IsValid() || handle.id > m_textures.size()) return {};
    return m_textures[handle.id - 1].rhiHandle;
}

RGTextureHandle RenderGraph::FindTexture(const std::string& name) const {
    if (name.empty()) return {};
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_textures.size()); ++i) {
        if (m_textures[i].name == name) {
            return RGTextureHandle{ i + 1 };
        }
    }
    return {};
}

const RGTextureDesc* RenderGraph::GetTextureDesc(RGTextureHandle handle) const {
    if (!handle.IsValid() || handle.id > m_textures.size()) return nullptr;
    return &m_textures[handle.id - 1].desc;
}

void RenderGraph::DumpGraphToLog() const {
    LOG_INFO("=== RenderGraph Compiled DAG ({} executed / {} culled / {} pooled transient) ===",
        GetExecutedPassCount(), GetCulledPassCount(), GetTransientPoolSize());

    uint32_t orderIdx = 0;
    for (uint32_t passIdx : m_executionOrder) {
        const PassNode& pass = m_passes[passIdx];
        LOG_INFO("  [#{:02d}] PASS '{}'", orderIdx++, pass.name);
        for (const std::string& b : pass.barrierDescriptions) {
            LOG_INFO("         Barrier: {}", b);
        }
    }
    for (const PassNode& pass : m_passes) {
        if (!pass.alive) {
            LOG_INFO("  [CULLED] PASS '{}'", pass.name);
        }
    }
}

} // namespace rg
