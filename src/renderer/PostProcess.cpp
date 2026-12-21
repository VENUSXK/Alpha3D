#include "renderer/PostProcess.h"

#include <algorithm>
#include <array>
#include <string>

#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

namespace {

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

rhi::ShaderHandle CreatePostProcessShader(const char* fragPath, const char* debugName) {
    rhi::ShaderProgramDesc desc{};
    desc.vertexShader.stage = rhi::ShaderStage::Vertex;
    desc.vertexShader.filePath = "shaders/post_process/full_screen.vert";
    desc.fragmentShader.stage = rhi::ShaderStage::Fragment;
    desc.fragmentShader.filePath = fragPath;
    desc.linkStages = true;
    desc.debugName = debugName;
    return rhi::GetDevice().CreateShaderProgram(desc);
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
    if (m_tonemapShader) device.DestroyShader(m_tonemapShader);
    if (m_taaShader) device.DestroyShader(m_taaShader);
    if (m_bloomDownsampleShader) device.DestroyShader(m_bloomDownsampleShader);
    if (m_bloomUpsampleShader) device.DestroyShader(m_bloomUpsampleShader);
}

void PostProcess::EnsureShadersInitialized() {
    if (!m_tonemapShader) {
        m_tonemapShader = CreatePostProcessShader("shaders/post_process/post_process.frag", "PostProcess_Tonemap");
    }
    if (!m_taaShader) {
        m_taaShader = CreatePostProcessShader("shaders/post_process/taa.frag", "PostProcess_TAA");
    }
    if (!m_bloomDownsampleShader) {
        m_bloomDownsampleShader = CreatePostProcessShader("shaders/post_process/bloom_downsample.frag", "PostProcess_BloomDownsample");
    }
    if (!m_bloomUpsampleShader) {
        m_bloomUpsampleShader = CreatePostProcessShader("shaders/post_process/bloom_upsample.frag", "PostProcess_BloomUpsample");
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
        const glm::mat4 capturedPrevVP = prevViewProj;
        const glm::vec3 capturedPrevPos = prevCameraPos;
        const bool capturedHistoryValid = taaHistoryValid;
        const float capturedBlend = taaBlend;
        const float capturedGamma = taaVarianceGamma;
        const rhi::ShaderHandle taaShader = m_taaShader;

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

                cmd.BindShader(taaShader);
                cmd.SetUniformInt("currentColorTex", static_cast<int>(ShaderBindings::PostPass::kTAACurrentColor));
                cmd.SetUniformInt("historyColorTex", static_cast<int>(ShaderBindings::PostPass::kTAAHistoryColor));
                cmd.SetUniformInt("sceneDepthTex", static_cast<int>(ShaderBindings::PostPass::kTAASceneDepth));
                cmd.SetUniformMat4("invCurrViewProj", glm::inverse(currViewProj));
                cmd.SetUniformMat4("prevViewProj", capturedPrevVP);
                cmd.SetUniformMat4("invCurrProjection", glm::inverse(unjitteredProjection));
                cmd.SetUniformMat4("invCurrView", glm::inverse(view));
                cmd.SetUniformVec3("prevCameraPos", capturedPrevPos);
                cmd.SetUniformFloat("blendFactor", capturedBlend);
                cmd.SetUniformFloat("varianceGamma", capturedGamma);
                cmd.SetUniformBool("historyValid", capturedHistoryValid);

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
        // Register unreferenced TAA pass so Dead-Pass Culling explicitly culls it when TAA is off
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

    const float capturedThreshold = bloomThreshold;
    const float capturedSoftKnee = bloomSoftKnee;
    const rhi::ShaderHandle downsampleShader = m_bloomDownsampleShader;

    rg::RGTextureHandle srcTex = resolvedHdr;
    glm::uvec2 srcSize(width, height);
    for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
        const rg::RGTextureHandle passSrc = srcTex;
        const rg::RGTextureHandle passDst = bloomMips[i];
        const glm::vec2 srcTexelSize(1.0f / static_cast<float>(srcSize.x), 1.0f / static_cast<float>(srcSize.y));
        const int level = i;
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
                cmd.SetUniformInt("srcTexture", static_cast<int>(ShaderBindings::PostPass::kBloomSrc));
                cmd.SetUniformFloat("bloomThreshold", capturedThreshold);
                cmd.SetUniformFloat("bloomSoftKnee", capturedSoftKnee);
                cmd.SetUniformVec2("srcTexelSize", srcTexelSize);
                cmd.SetUniformInt("mipLevel", level);
                cmd.BindTexture(ShaderBindings::PostPass::kBloomSrc, ctx.GetTexture(passSrc));
                cmd.Draw(3);
            }
        );

        srcTex = passDst;
        srcSize = mipSizes[i];
    }

    const float capturedRadius = bloomFilterRadius;
    const float aspectRatio = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const rhi::ShaderHandle upsampleShader = m_bloomUpsampleShader;

    for (int i = BLOOM_MIP_COUNT - 1; i > 0; --i) {
        const rg::RGTextureHandle passSrc = bloomMips[i];
        const rg::RGTextureHandle passDst = bloomMips[i - 1];
        const std::string passName = "PostProcess/BloomUp" + std::to_string(i - 1);

        graph.AddPass(
            passName.c_str(),
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(passSrc);
                builder.SetColorTarget(passDst, rhi::LoadOp::Load);
            },
            [=](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::One, rhi::BlendFactor::One, rhi::BlendFactor::One });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                cmd.BindShader(upsampleShader);
                cmd.SetUniformInt("srcTexture", static_cast<int>(ShaderBindings::PostPass::kBloomSrc));
                cmd.SetUniformFloat("filterRadius", capturedRadius);
                cmd.SetUniformFloat("aspectRatio", aspectRatio);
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
    const float capturedBloomIntensity = bloomIntensity;
    const float capturedExposure = exposure;
    const float capturedGammaOut = gamma;
    const int capturedToneMode = toneMappingMode;
    const rhi::ShaderHandle tonemapShader = m_tonemapShader;

    if (explicitOutputTarget.IsValid()) {
        graph.ExportTexture(explicitOutputTarget);
    }

    graph.AddPass(
        "PostProcess/Tonemap",
        [&](rg::RenderGraphBuilder& builder) {
            builder.Read(resolvedHdr);
            // Only declare Read(finalBloom) when Bloom is active; otherwise all 9 Bloom passes get culled!
            if (useBloom) {
                builder.Read(finalBloom);
            }
            if (explicitOutputTarget.IsValid()) {
                builder.SetColorTarget(explicitOutputTarget, rhi::LoadOp::DontCare);
            } else {
                builder.SetSwapchainTarget(width, height, rhi::LoadOp::Clear, { 0.0f, 0.0f, 0.0f, 1.0f }, true, rhi::LoadOp::Clear);
            }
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

            const rhi::TextureHandle bloomRhi = useBloom ? ctx.GetTexture(finalBloom) : rhi::TextureHandle{};

            cmd.BindShader(tonemapShader);
            cmd.SetUniformInt("hdrSceneTexture", static_cast<int>(ShaderBindings::PostPass::kTonemapSceneHDR));
            cmd.SetUniformInt("bloomTexture", static_cast<int>(ShaderBindings::PostPass::kTonemapBloom));
            cmd.SetUniformBool("enableBloom", bloomRhi.IsValid());
            cmd.SetUniformFloat("bloomIntensity", capturedBloomIntensity);
            cmd.SetUniformFloat("exposure", capturedExposure);
            cmd.SetUniformFloat("gamma", capturedGammaOut);
            cmd.SetUniformInt("toneMappingMode", capturedToneMode);

            cmd.BindTexture(ShaderBindings::PostPass::kTonemapSceneHDR, ctx.GetTexture(resolvedHdr));
            cmd.BindTexture(ShaderBindings::PostPass::kTonemapBloom, bloomRhi);
            cmd.Draw(3);
        }
    );
}
