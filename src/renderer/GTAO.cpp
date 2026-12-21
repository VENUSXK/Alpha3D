#include "renderer/GTAO.h"

#include <algorithm>

#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "utils/RenderProfiler.h"

namespace {

rhi::ShaderHandle CreateGTAOShader(const char* fragPath, const char* debugName) {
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

GTAO::GTAO() {
    if (rhi::HasDevice()) {
        EnsureShadersInitialized();
    }
}

GTAO::~GTAO() {
    Unload();
}

void GTAO::EnsureShadersInitialized() {
    if (!m_gtaoShader) {
        m_gtaoShader = CreateGTAOShader("shaders/gtao/gtao.frag", "GTAO_HorizonIntegrate");
    }
    if (!m_blurShader) {
        m_blurShader = CreateGTAOShader("shaders/gtao/gtao_blur.frag", "GTAO_BilateralBlur");
    }
}

void GTAO::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (rhi::TextureHandle& h : m_gtaoTextures) {
            if (h) device.DestroyTexture(h);
            h = {};
        }
        if (m_gtaoShader) {
            device.DestroyShader(m_gtaoShader);
            m_gtaoShader = {};
        }
        if (m_blurShader) {
            device.DestroyShader(m_blurShader);
            m_blurShader = {};
        }
    } else {
        m_gtaoTextures[0] = {};
        m_gtaoTextures[1] = {};
        m_gtaoShader = {};
        m_blurShader = {};
    }
    width = 0;
    height = 0;
}

rhi::TextureHandle GTAO::Render(
    rhi::TextureHandle sceneDepthTexture,
    const glm::mat4& projection,
    const glm::vec3& viewSunDir,
    int fullWidth,
    int fullHeight,
    int frameIndex,
    RenderProfiler& profiler
) {
    if ((!enabled && !enableContactShadows) || !sceneDepthTexture || fullWidth <= 0 || fullHeight <= 0) {
        return {};
    }

    A3_PROFILE_PASS(profiler, "GTAO");

    EnsureShadersInitialized();
    rhi::RHIDevice& device = rhi::GetDevice();

    const int targetW = std::max(fullWidth / 2, 1);
    const int targetH = std::max(fullHeight / 2, 1);

    if (!m_gtaoTextures[0] || width != targetW || height != targetH) {
        width = targetW;
        height = targetH;
        for (int i = 0; i < 2; ++i) {
            if (m_gtaoTextures[i]) device.DestroyTexture(m_gtaoTextures[i]);

            rhi::TextureDesc desc{};
            desc.type = rhi::TextureType::Tex2D;
            desc.format = rhi::Format::RG16F;
            desc.width = static_cast<uint32_t>(width);
            desc.height = static_cast<uint32_t>(height);
            desc.mipLevels = 1;
            desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
            desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
            desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
            desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
            desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
            desc.debugName = i == 0 ? "GTAO_Ping0" : "GTAO_Pong1";
            m_gtaoTextures[i] = device.CreateTexture(desc);
        }
    }

    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "GTAO");

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    const glm::mat4 invProjection = glm::inverse(projection);
    const rhi::Rect2D renderArea{ 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height) };

    // 1) Half-res GTAO horizon integration -> m_gtaoTextures[0]
    {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_gtaoTextures[0];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = renderArea;
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.BindShader(m_gtaoShader);
        cmd.SetUniformInt("sceneDepthTex", 0);
        cmd.SetUniformMat4("invProjection", invProjection);
        cmd.SetUniformMat4("projection", projection);
        cmd.SetUniformVec2("fullResolution", glm::vec2(static_cast<float>(fullWidth), static_cast<float>(fullHeight)));
        cmd.SetUniformBool("enableGTAO", enabled);
        cmd.SetUniformFloat("aoRadius", radius);
        cmd.SetUniformFloat("aoStrength", strength);
        cmd.SetUniformBool("enableContactShadows", enableContactShadows);
        cmd.SetUniformVec3("viewSunDir", viewSunDir);
        cmd.SetUniformFloat("contactShadowLength", contactShadowLength);
        cmd.SetUniformFloat("contactShadowThickness", contactShadowThickness);
        cmd.SetUniformInt("frameIndex", frameIndex);

        cmd.BindTexture(0, sceneDepthTexture);
        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_gtaoTextures[0],
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });
    }

    // 2) Horizontal depth-aware bilateral blur: m_gtaoTextures[0] -> m_gtaoTextures[1]
    {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_gtaoTextures[1];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = renderArea;
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.BindShader(m_blurShader);
        cmd.SetUniformInt("aoInputTex", 0);
        cmd.SetUniformInt("sceneDepthTex", 1);
        cmd.SetUniformMat4("invProjection", invProjection);
        cmd.SetUniformVec2("blurDirection", glm::vec2(1.0f / static_cast<float>(width), 0.0f));

        cmd.BindTexture(0, m_gtaoTextures[0]);
        cmd.BindTexture(1, sceneDepthTexture);
        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_gtaoTextures[1],
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });
    }

    // 3) Vertical depth-aware bilateral blur: m_gtaoTextures[1] -> m_gtaoTextures[0]
    {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_gtaoTextures[0];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = renderArea;
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.BindShader(m_blurShader);
        cmd.SetUniformVec2("blurDirection", glm::vec2(0.0f, 1.0f / static_cast<float>(height)));
        cmd.BindTexture(0, m_gtaoTextures[1]);
        cmd.BindTexture(1, sceneDepthTexture);
        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_gtaoTextures[0],
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });
    }

    return m_gtaoTextures[0];
}
