#include "renderer/GTAO.h"

#include <algorithm>

#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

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
        if (m_gtaoShader) device.DestroyShader(m_gtaoShader);
        if (m_blurShader) device.DestroyShader(m_blurShader);
    }
    m_gtaoShader = {};
    m_blurShader = {};
}

rg::RGTextureHandle GTAO::AddPasses(
    rg::RenderGraph& graph,
    rg::RGTextureHandle sceneDepth,
    const glm::mat4& projection,
    const glm::vec3& viewSunDir,
    uint32_t fullWidth,
    uint32_t fullHeight,
    int frameIndex
) {
    if (!sceneDepth.IsValid() || fullWidth == 0 || fullHeight == 0) {
        return {};
    }

    EnsureShadersInitialized();

    const uint32_t halfW = std::max(fullWidth / 2u, 1u);
    const uint32_t halfH = std::max(fullHeight / 2u, 1u);

    rg::RGTextureDesc aoDesc{};
    aoDesc.type = rhi::TextureType::Tex2D;
    aoDesc.format = rhi::Format::RG16F;
    aoDesc.width = halfW;
    aoDesc.height = halfH;
    aoDesc.mipLevels = 1;
    aoDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    aoDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    aoDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    aoDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    aoDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle gtaoRaw     = graph.CreateTexture("GTAO_Raw", aoDesc);
    const rg::RGTextureHandle gtaoBlurTmp = graph.CreateTexture("GTAO_BlurH", aoDesc);
    const rg::RGTextureHandle gtaoOut     = graph.CreateTexture("GTAO_RG16F", aoDesc);

    const glm::mat4 invProjection = glm::inverse(projection);
    const bool enableAO = enabled;
    const float aoRadius = radius;
    const float aoStrength = strength;
    const bool enableCS = enableContactShadows;
    const float csLen = contactShadowLength;
    const float csThick = contactShadowThickness;
    const rhi::ShaderHandle horizonShader = m_gtaoShader;
    const rhi::ShaderHandle bilateralShader = m_blurShader;

    // 1) Half-res GTAO horizon integration + screen-space contact shadow
    graph.AddPass(
        "GTAO/Horizon",
        [&](rg::RenderGraphBuilder& builder) {
            builder.Read(sceneDepth);
            builder.SetColorTarget(gtaoRaw, rhi::LoadOp::DontCare);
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

            cmd.BindShader(horizonShader);
            cmd.SetUniformInt("sceneDepthTex", static_cast<int>(ShaderBindings::GTAOPass::kHorizonSceneDepth));
            cmd.SetUniformMat4("invProjection", invProjection);
            cmd.SetUniformMat4("projection", projection);
            cmd.SetUniformVec2("fullResolution", glm::vec2(static_cast<float>(fullWidth), static_cast<float>(fullHeight)));
            cmd.SetUniformBool("enableGTAO", enableAO);
            cmd.SetUniformFloat("aoRadius", aoRadius);
            cmd.SetUniformFloat("aoStrength", aoStrength);
            cmd.SetUniformBool("enableContactShadows", enableCS);
            cmd.SetUniformVec3("viewSunDir", viewSunDir);
            cmd.SetUniformFloat("contactShadowLength", csLen);
            cmd.SetUniformFloat("contactShadowThickness", csThick);
            cmd.SetUniformInt("frameIndex", frameIndex);

            cmd.BindTexture(ShaderBindings::GTAOPass::kHorizonSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    // 2) Horizontal depth-aware bilateral blur
    graph.AddPass(
        "GTAO/BlurH",
        [&](rg::RenderGraphBuilder& builder) {
            builder.Read(gtaoRaw);
            builder.Read(sceneDepth);
            builder.SetColorTarget(gtaoBlurTmp, rhi::LoadOp::DontCare);
        },
        [=](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
            cmd.BindVertexBuffer(0, {});

            cmd.BindShader(bilateralShader);
            cmd.SetUniformInt("aoInputTex", static_cast<int>(ShaderBindings::GTAOPass::kBlurAOInput));
            cmd.SetUniformInt("sceneDepthTex", static_cast<int>(ShaderBindings::GTAOPass::kBlurSceneDepth));
            cmd.SetUniformMat4("invProjection", invProjection);
            cmd.SetUniformVec2("blurDirection", glm::vec2(1.0f / static_cast<float>(halfW), 0.0f));

            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurAOInput, ctx.GetTexture(gtaoRaw));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    // 3) Vertical depth-aware bilateral blur
    graph.AddPass(
        "GTAO/BlurV",
        [&](rg::RenderGraphBuilder& builder) {
            builder.Read(gtaoBlurTmp);
            builder.Read(sceneDepth);
            builder.SetColorTarget(gtaoOut, rhi::LoadOp::DontCare);
        },
        [=](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
            cmd.BindVertexBuffer(0, {});

            cmd.BindShader(bilateralShader);
            cmd.SetUniformInt("aoInputTex", static_cast<int>(ShaderBindings::GTAOPass::kBlurAOInput));
            cmd.SetUniformInt("sceneDepthTex", static_cast<int>(ShaderBindings::GTAOPass::kBlurSceneDepth));
            cmd.SetUniformMat4("invProjection", invProjection);
            cmd.SetUniformVec2("blurDirection", glm::vec2(0.0f, 1.0f / static_cast<float>(halfH)));

            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurAOInput, ctx.GetTexture(gtaoBlurTmp));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    return gtaoOut;
}
