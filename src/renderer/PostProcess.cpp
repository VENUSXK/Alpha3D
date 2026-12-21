#include "renderer/PostProcess.h"

#include <algorithm>
#include <string>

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
    for (rhi::TextureHandle& h : m_bloomMips) {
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

rhi::TextureHandle PostProcess::ResolveTAA(
    rhi::TextureHandle currentHdrTexture,
    rhi::TextureHandle sceneDepthTexture,
    const glm::mat4& unjitteredProjection,
    const glm::mat4& view,
    const glm::vec3& cameraPos,
    int width,
    int height
) {
    if (!enableTAA || width <= 0 || height <= 0 || !currentHdrTexture || !sceneDepthTexture) {
        taaHistoryValid = false;
        return currentHdrTexture;
    }

    EnsureShadersInitialized();
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_taaHistory[0] || taaWidth != width || taaHeight != height) {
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

    const int readIndex = 1 - taaWriteIndex;
    const rhi::TextureHandle outputTexture = m_taaHistory[taaWriteIndex];
    const rhi::TextureHandle historyTexture = m_taaHistory[readIndex];

    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "PostProcess/TAA");

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = outputTexture;
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(taaWidth), static_cast<uint32_t>(taaHeight) };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);

    const glm::mat4 currViewProj = unjitteredProjection * view;
    cmd.BindShader(m_taaShader);
    cmd.SetUniformInt("currentColorTex", 0);
    cmd.SetUniformInt("historyColorTex", 1);
    cmd.SetUniformInt("sceneDepthTex", 2);
    cmd.SetUniformMat4("invCurrViewProj", glm::inverse(currViewProj));
    cmd.SetUniformMat4("prevViewProj", prevViewProj);
    cmd.SetUniformMat4("invCurrProjection", glm::inverse(unjitteredProjection));
    cmd.SetUniformMat4("invCurrView", glm::inverse(view));
    cmd.SetUniformVec3("prevCameraPos", prevCameraPos);
    cmd.SetUniformFloat("blendFactor", taaBlend);
    cmd.SetUniformFloat("varianceGamma", taaVarianceGamma);
    cmd.SetUniformBool("historyValid", taaHistoryValid);

    cmd.BindTexture(0, currentHdrTexture);
    cmd.BindTexture(1, historyTexture);
    cmd.BindTexture(2, sceneDepthTexture);
    cmd.BindVertexBuffer(0, {});
    cmd.Draw(3);
    cmd.EndRendering();

    cmd.Barrier({
        outputTexture,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });

    prevViewProj = currViewProj;
    prevCameraPos = cameraPos;
    taaHistoryValid = true;
    taaWriteIndex = readIndex;
    ++taaFrameIndex;

    return outputTexture;
}

rhi::TextureHandle PostProcess::RenderBloom(rhi::TextureHandle hdrTexture, int width, int height) {
    if (!enableBloom || bloomIntensity <= 0.0f || !hdrTexture || width <= 1 || height <= 1) {
        return {};
    }

    EnsureShadersInitialized();
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_bloomMips[0] || bloomSourceWidth != width || bloomSourceHeight != height) {
        bloomSourceWidth = width;
        bloomSourceHeight = height;
        int mipW = width;
        int mipH = height;
        for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
            if (m_bloomMips[i]) device.DestroyTexture(m_bloomMips[i]);

            mipW = std::max(mipW / 2, 1);
            mipH = std::max(mipH / 2, 1);
            bloomMipSizes[i] = glm::ivec2(mipW, mipH);

            const std::string debugName = "PostProcess_BloomMip" + std::to_string(i);
            rhi::TextureDesc desc{};
            desc.type = rhi::TextureType::Tex2D;
            desc.format = rhi::Format::RGBA16F;
            desc.width = static_cast<uint32_t>(mipW);
            desc.height = static_cast<uint32_t>(mipH);
            desc.mipLevels = 1;
            desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
            desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
            desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
            desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
            desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
            desc.debugName = debugName.c_str();
            m_bloomMips[i] = device.CreateTexture(desc);
        }
    }

    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "PostProcess/Bloom");

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    // 1) Progressive 13-tap downsample (level 0 applies soft threshold + Karis average)
    cmd.BindShader(m_bloomDownsampleShader);
    cmd.SetUniformInt("srcTexture", 0);
    cmd.SetUniformFloat("bloomThreshold", bloomThreshold);
    cmd.SetUniformFloat("bloomSoftKnee", bloomSoftKnee);

    rhi::TextureHandle srcTex = hdrTexture;
    glm::ivec2 srcSize(width, height);
    for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_bloomMips[i];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(bloomMipSizes[i].x), static_cast<uint32_t>(bloomMipSizes[i].y) };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.SetUniformVec2("srcTexelSize", glm::vec2(1.0f / static_cast<float>(srcSize.x), 1.0f / static_cast<float>(srcSize.y)));
        cmd.SetUniformInt("mipLevel", i);
        cmd.BindTexture(0, srcTex);
        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_bloomMips[i],
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });

        srcTex = m_bloomMips[i];
        srcSize = bloomMipSizes[i];
    }

    // 2) Progressive 3x3 tent upsample with additive blending
    rhi::BlendState additiveBlend{};
    additiveBlend.enable = true;
    additiveBlend.srcColor = rhi::BlendFactor::One;
    additiveBlend.dstColor = rhi::BlendFactor::One;
    additiveBlend.srcAlpha = rhi::BlendFactor::One;
    additiveBlend.dstAlpha = rhi::BlendFactor::One;
    cmd.SetBlendState(additiveBlend);

    cmd.BindShader(m_bloomUpsampleShader);
    cmd.SetUniformInt("srcTexture", 0);
    cmd.SetUniformFloat("filterRadius", bloomFilterRadius);
    cmd.SetUniformFloat("aspectRatio", static_cast<float>(width) / static_cast<float>(std::max(height, 1)));

    for (int i = BLOOM_MIP_COUNT - 1; i > 0; --i) {
        const glm::ivec2 nextSize = bloomMipSizes[i - 1];

        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_bloomMips[i - 1];
        colorAtt.loadOp = rhi::LoadOp::Load;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(nextSize.x), static_cast<uint32_t>(nextSize.y) };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.BindTexture(0, m_bloomMips[i]);
        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_bloomMips[i - 1],
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });
    }

    return m_bloomMips[0];
}

void PostProcess::RecordTonemapDraw(rhi::TextureHandle hdrTexture, rhi::TextureHandle bloomTex) {
    EnsureShadersInitialized();
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "PostProcess/Tonemap");

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);

    cmd.BindShader(m_tonemapShader);
    cmd.SetUniformInt("hdrSceneTexture", 0);
    cmd.SetUniformInt("bloomTexture", 1);
    cmd.SetUniformBool("enableBloom", bloomTex.IsValid());
    cmd.SetUniformFloat("bloomIntensity", bloomIntensity);
    cmd.SetUniformFloat("exposure", exposure);
    cmd.SetUniformFloat("gamma", gamma);
    cmd.SetUniformInt("toneMappingMode", toneMappingMode);

    cmd.BindTexture(0, hdrTexture);
    cmd.BindTexture(1, bloomTex);
    cmd.BindVertexBuffer(0, {});
    cmd.Draw(3);
}

void PostProcess::RenderToTarget(rhi::TextureHandle hdrTexture, const rhi::RenderingInfo& targetInfo) {
    const rhi::TextureHandle bloomTex = RenderBloom(
        hdrTexture,
        static_cast<int>(targetInfo.renderArea.width),
        static_cast<int>(targetInfo.renderArea.height)
    );
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BeginRendering(targetInfo);
    RecordTonemapDraw(hdrTexture, bloomTex);
    cmd.EndRendering();
}
