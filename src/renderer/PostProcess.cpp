#include "renderer/PostProcess.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

namespace {

struct alignas(16) TAAPassUBO {
    glm::mat4 invCurrViewProj;
    glm::mat4 prevViewProj;
    glm::mat4 invCurrProjection;
    glm::mat4 invCurrView;
    glm::vec3 prevCameraPos;
    float blendFactor;
    float varianceGamma;
    int32_t historyValid;
    glm::vec2 _pad{ 0.0f };
};
static_assert(sizeof(TAAPassUBO) == 288, "TAAPassUBO must match Slang std140 layout");

struct alignas(16) BloomDownsamplePushData {
    glm::vec2 srcTexelSize;
    int32_t mipLevel;
    float bloomThreshold;
    float bloomSoftKnee;
    float bloomMaxBrightness;
    float _pad1 = 0.0f;
    float _pad2 = 0.0f;
};
static_assert(sizeof(BloomDownsamplePushData) == 32 && sizeof(BloomDownsamplePushData) <= 128, "PushConstant size check");

struct alignas(16) BloomUpsamplePushData {
    glm::vec2 srcTexelSize;
    float filterRadius;
    float scatter;
};
static_assert(sizeof(BloomUpsamplePushData) == 16 && sizeof(BloomUpsamplePushData) <= 128, "PushConstant size check");

struct alignas(16) TonemapPushData {
    float bloomIntensity;
    float exposure;
    float gamma;
    int32_t toneMappingMode;
    int32_t enableBloom;
    int32_t _pad0 = 0;
    int32_t _pad1 = 0;
    int32_t _pad2 = 0;
};
static_assert(sizeof(TonemapPushData) == 32 && sizeof(TonemapPushData) <= 128, "PushConstant size check");

float Halton(int index, int base) {
    float result = 0.0f;
    float f = 1.0f / static_cast<float>(base);
    int i = index;
    while (i > 0) {
        result += f * static_cast<float>(i % base);
        i /= base;
        f /= static_cast<float>(base);
    }
    return result;
}

} // namespace

PostProcess::PostProcess() {
    if (rhi::HasDevice()) {
        EnsureShadersInitialized();
    }
}

PostProcess::~PostProcess() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    for (rhi::TextureHandle& h : m_taaHistory) {
        if (h) device.DestroyTexture(h);
        h = {};
    }
    if (m_taaUbo) device.DestroyBuffer(m_taaUbo);
    if (m_tonemapShader) device.DestroyShader(m_tonemapShader);
    if (m_taaShader) device.DestroyShader(m_taaShader);
    if (m_bloomDownsampleShader) device.DestroyShader(m_bloomDownsampleShader);
    if (m_bloomUpsampleShader) device.DestroyShader(m_bloomUpsampleShader);
}

void PostProcess::EnsureShadersInitialized() {
    rhi::RHIDevice& device = rhi::GetDevice();
    if (!m_tonemapShader) {
        m_tonemapShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("post_process/post_process", "PostProcess_Tonemap")
        );
    }
    if (!m_taaShader) {
        m_taaShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("post_process/taa", "PostProcess_TAA")
        );
    }
    if (!m_bloomDownsampleShader) {
        m_bloomDownsampleShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("post_process/bloom_downsample", "PostProcess_BloomDownsample")
        );
    }
    if (!m_bloomUpsampleShader) {
        m_bloomUpsampleShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("post_process/bloom_upsample", "PostProcess_BloomUpsample")
        );
    }
    if (!m_taaUbo) {
        rhi::BufferDesc bufDesc{};
        bufDesc.size = sizeof(TAAPassUBO);
        bufDesc.usage = rhi::BufferUsage::Uniform;
        bufDesc.memoryUsage = rhi::MemoryUsage::HostVisible;
        bufDesc.debugName = "PostProcess_TAA_UBO";
        m_taaUbo = device.CreateBuffer(bufDesc);
    }
}

void PostProcess::ResetTAAHistory() {
    taaHistoryValid = false;
}

glm::vec2 PostProcess::GetTAAJitterNDC(int width, int height) const {
    if (!enableTAA || width <= 0 || height <= 0) return glm::vec2(0.0f);
    const int sampleIdx = (taaFrameIndex % 16) + 1;
    const float jitterX = Halton(sampleIdx, 2) - 0.5f;
    const float jitterY = Halton(sampleIdx, 3) - 0.5f;
    return glm::vec2(
        (2.0f * jitterX) / static_cast<float>(width),
        (2.0f * jitterY) / static_cast<float>(height)
    );
}

void PostProcess::EnsureTAAHistoryTextures(int width, int height) {
    if (m_taaHistory[0] && taaWidth == width && taaHeight == height) return;

    rhi::RHIDevice& device = rhi::GetDevice();
    taaWidth = width;
    taaHeight = height;
    for (int i = 0; i < 2; ++i) {
        if (m_taaHistory[i]) device.DestroyTexture(m_taaHistory[i]);

        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RGBA16F;
        desc.width = static_cast<uint32_t>(taaWidth);
        desc.height = static_cast<uint32_t>(taaHeight);
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.debugName = i == 0 ? "PostProcess_TAAHistory0" : "PostProcess_TAAHistory1";
        m_taaHistory[i] = device.CreateTexture(desc);
    }
    taaHistoryValid = false;
}

void PostProcess::AddPasses(
    rg::RenderGraph& graph,
    rg::RGTextureHandle sceneColorHdr,
    rg::RGTextureHandle sceneDepth,
    const glm::mat4& unjitteredProjection,
    const glm::mat4& view,
    const glm::vec3& cameraPos,
    uint32_t width,
    uint32_t height,
    bool allowTAA,
    rg::RGTextureHandle explicitOutputTarget
) {
    if (!sceneColorHdr.IsValid() || width == 0 || height == 0) return;

    EnsureShadersInitialized();

    const bool runTAA = allowTAA && enableTAA && sceneDepth.IsValid();
    rg::RGTextureHandle resolvedHdr = sceneColorHdr;

    // =========================================================================
    // 1) Temporal Anti-Aliasing (TAA) Pass
    // =========================================================================
    rg::RGTextureDesc taaDesc{};
    taaDesc.type = rhi::TextureType::Tex2D;
    taaDesc.format = rhi::Format::RGBA16F;
    taaDesc.width = width;
    taaDesc.height = height;
    taaDesc.mipLevels = 1;
    taaDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    taaDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    taaDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    taaDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    taaDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    if (runTAA) {
        EnsureTAAHistoryTextures(static_cast<int>(width), static_cast<int>(height));
        const int readIndex = 1 - taaWriteIndex;
        const rg::RGTextureHandle historyRead = graph.ImportTexture(
            "TAAHistory_Prev",
            m_taaHistory[readIndex],
            taaDesc
        );
        const rg::RGTextureHandle historyWrite = graph.ImportTexture(
            "TAAHistory_Resolved",
            m_taaHistory[taaWriteIndex],
            taaDesc,
            { rhi::PipelineStage::FragmentShader, rhi::AccessFlags::ShaderSampledRead, rhi::TextureLayout::General }
        );

        const glm::mat4 currViewProj = unjitteredProjection * view;
        TAAPassUBO uboData{};
        uboData.invCurrViewProj = glm::inverse(currViewProj);
        uboData.prevViewProj = prevViewProj;
        uboData.invCurrProjection = glm::inverse(unjitteredProjection);
        uboData.invCurrView = glm::inverse(view);
        uboData.prevCameraPos = prevCameraPos;
        uboData.blendFactor = taaBlend;
        uboData.varianceGamma = taaVarianceGamma;
        uboData.historyValid = taaHistoryValid ? 1 : 0;

        const rhi::ShaderHandle taaShader = m_taaShader;
        const rhi::BufferHandle taaUbo = m_taaUbo;

        graph.AddPass(
            "PostProcess/TAA",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(sceneColorHdr);
                builder.Read(historyRead);
                builder.Read(sceneDepth);
                builder.SetColorTarget(historyWrite, rhi::LoadOp::DontCare);
            },
            [=](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                rhi::GetDevice().UpdateBuffer(taaUbo, 0, sizeof(TAAPassUBO), &uboData);
                cmd.BindShader(taaShader);
                cmd.BindUniformBuffer(1, taaUbo, 0, sizeof(TAAPassUBO));
                cmd.BindTexture(ShaderBindings::PostPass::kTAACurrentColor, ctx.GetTexture(sceneColorHdr));
                cmd.BindTexture(ShaderBindings::PostPass::kTAAHistoryColor, ctx.GetTexture(historyRead));
                cmd.BindTexture(ShaderBindings::PostPass::kTAASceneDepth, ctx.GetTexture(sceneDepth));
                cmd.Draw(3);

                this->prevViewProj = currViewProj;
                this->prevCameraPos = cameraPos;
                this->taaHistoryValid = true;
                this->taaWriteIndex = readIndex;
                ++this->taaFrameIndex;
            }
        );

        resolvedHdr = historyWrite;
    } else {
        if (!enableTAA) {
            taaHistoryValid = false;
        }
        const rg::RGTextureHandle unusedTaaOut = graph.CreateTexture("TAA_CulledOut", taaDesc);
        graph.AddPass(
            "PostProcess/TAA",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(sceneColorHdr);
                if (sceneDepth.IsValid()) builder.Read(sceneDepth);
                builder.SetColorTarget(unusedTaaOut, rhi::LoadOp::DontCare);
            },
            [](const rg::RenderGraphContext&) {}
        );
    }

    // =========================================================================
    // 2) 5-Mip Progressive HDR Bloom (Downsample + Additive Tent Upsample)
    // =========================================================================
    std::array<rg::RGTextureHandle, BLOOM_MIP_COUNT> bloomMips{};
    std::array<glm::uvec2, BLOOM_MIP_COUNT> mipSizes{};
    uint32_t mipW = width;
    uint32_t mipH = height;
    for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
        mipW = std::max(mipW / 2u, 1u);
        mipH = std::max(mipH / 2u, 1u);
        mipSizes[i] = glm::uvec2(mipW, mipH);

        rg::RGTextureDesc mipDesc = taaDesc;
        mipDesc.width = mipW;
        mipDesc.height = mipH;
        const std::string name = "BloomMip" + std::to_string(i);
        bloomMips[i] = graph.CreateTexture(name.c_str(), mipDesc);
    }

    const rhi::ShaderHandle downsampleShader = m_bloomDownsampleShader;
    rg::RGTextureHandle srcTex = resolvedHdr;
    glm::uvec2 srcSize(width, height);
    for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
        const rg::RGTextureHandle passSrc = srcTex;
        const rg::RGTextureHandle passDst = bloomMips[i];
        BloomDownsamplePushData push{};
        push.srcTexelSize = glm::vec2(1.0f / static_cast<float>(srcSize.x), 1.0f / static_cast<float>(srcSize.y));
        push.mipLevel = i;
        push.bloomThreshold = bloomThreshold;
        push.bloomSoftKnee = bloomSoftKnee;
        push.bloomMaxBrightness = bloomMaxBrightness;
        const std::string passName = "PostProcess/BloomDown" + std::to_string(i);

        graph.AddPass(
            passName.c_str(),
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(passSrc);
                builder.SetColorTarget(passDst, rhi::LoadOp::DontCare);
            },
            [=](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                cmd.BindShader(downsampleShader);
                cmd.PushConstants(rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.BindTexture(ShaderBindings::PostPass::kBloomSrc, ctx.GetTexture(passSrc));
                cmd.Draw(3);
            }
        );

        srcTex = passDst;
        srcSize = mipSizes[i];
    }

    const rhi::ShaderHandle upsampleShader = m_bloomUpsampleShader;

    for (int i = BLOOM_MIP_COUNT - 1; i > 0; --i) {
        const rg::RGTextureHandle passSrc = bloomMips[i];
        const rg::RGTextureHandle passDst = bloomMips[i - 1];
        const std::string passName = "PostProcess/BloomUp" + std::to_string(i - 1);

        BloomUpsamplePushData upPush{};
        upPush.srcTexelSize = glm::vec2(
            1.0f / static_cast<float>(std::max(mipSizes[i].x, 1u)),
            1.0f / static_cast<float>(std::max(mipSizes[i].y, 1u))
        );
        upPush.filterRadius = std::clamp(bloomFilterRadius, 0.25f, 3.0f);
        upPush.scatter = std::clamp(bloomScatter, 0.05f, 0.98f);

        graph.AddPass(
            passName.c_str(),
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(passSrc);
                builder.SetColorTarget(passDst, rhi::LoadOp::Load);
            },
            [=](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                // Shader outputs (upsample * scatter, 1 - scatter); One + SrcAlpha computes exact lerp(dst, upsample, scatter)
                cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::SrcAlpha, rhi::BlendFactor::Zero, rhi::BlendFactor::One });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                cmd.BindShader(upsampleShader);
                cmd.PushConstants(rhi::ShaderStage::Fragment, &upPush, sizeof(upPush));
                cmd.BindTexture(ShaderBindings::PostPass::kBloomSrc, ctx.GetTexture(passSrc));
                cmd.Draw(3);
            }
        );
    }

    // =========================================================================
    // 3) Final Tone Mapping Pass (Reinhard / ACES Filmic)
    // =========================================================================
    const bool useBloom = enableBloom && bloomIntensity > 0.0f && width > 1 && height > 1;
    const rg::RGTextureHandle finalBloom = bloomMips[0];
    const rhi::ShaderHandle tonemapShader = m_tonemapShader;

    TonemapPushData tonePush{};
    tonePush.bloomIntensity = bloomIntensity;
    tonePush.exposure = exposure;
    tonePush.gamma = gamma;
    tonePush.toneMappingMode = toneMappingMode;

    if (explicitOutputTarget.IsValid()) {
        graph.ExportTexture(explicitOutputTarget);
    }

    graph.AddPass(
        "PostProcess/Tonemap",
        [&](rg::RenderGraphBuilder& builder) {
            builder.Read(resolvedHdr);
            if (useBloom) {
                builder.Read(finalBloom);
            }
            if (explicitOutputTarget.IsValid()) {
                builder.SetColorTarget(explicitOutputTarget, rhi::LoadOp::DontCare);
            } else {
                builder.SetSwapchainTarget(width, height, rhi::LoadOp::Clear, { 0.0f, 0.0f, 0.0f, 1.0f }, true, rhi::LoadOp::Clear);
            }
        },
        [=](const rg::RenderGraphContext& ctx) mutable {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetColorWriteMask({ true, true, true, true });
            cmd.SetScissor(false);
            cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
            cmd.BindVertexBuffer(0, {});

            const rhi::TextureHandle bloomRhi = useBloom ? ctx.GetTexture(finalBloom) : rhi::TextureHandle{};
            tonePush.enableBloom = bloomRhi.IsValid() ? 1 : 0;

            cmd.BindShader(tonemapShader);
            cmd.PushConstants(rhi::ShaderStage::Fragment, &tonePush, sizeof(tonePush));
            cmd.BindTexture(ShaderBindings::PostPass::kTonemapSceneHDR, ctx.GetTexture(resolvedHdr));
            cmd.BindTexture(ShaderBindings::PostPass::kTonemapBloom, bloomRhi);
            cmd.Draw(3);
        }
    );
}
