#include "renderer/GTAO.h"

#include <algorithm>
#include <cstdint>

#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

namespace {

struct alignas(16) GTAOPassUBO {
    glm::mat4 invProjection;
    glm::mat4 projection;
    glm::vec2 fullResolution;
    float aoRadius;
    float aoStrength;
    glm::vec3 viewSunDir;
    float contactShadowLength;
    float contactShadowThickness;
    int32_t enableGTAO;
    int32_t enableContactShadows;
    int32_t frameIndex;
};
static_assert(sizeof(GTAOPassUBO) == 176, "GTAOPassUBO must match Slang std140 layout");

struct alignas(16) GTAOBlurPushData {
    glm::mat4 invProjection;
    glm::vec2 blurDirection;
    glm::vec2 _pad{ 0.0f };
};
static_assert(sizeof(GTAOBlurPushData) == 80 && sizeof(GTAOBlurPushData) <= 128, "PushConstant size check");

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
    rhi::RHIDevice& device = rhi::GetDevice();
    if (!m_gtaoShader) {
        m_gtaoShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("gtao/gtao", "GTAO_HorizonIntegrate")
        );
    }
    if (!m_blurShader) {
        m_blurShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("gtao/gtao_blur", "GTAO_BilateralBlur")
        );
    }
    if (!m_gtaoUbo) {
        rhi::BufferDesc desc{};
        desc.size = sizeof(GTAOPassUBO);
        desc.usage = rhi::BufferUsage::Uniform;
        desc.memoryUsage = rhi::MemoryUsage::HostVisible;
        desc.debugName = "GTAO_PassUBO";
        m_gtaoUbo = device.CreateBuffer(desc);
    }
}

void GTAO::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_gtaoShader) device.DestroyShader(m_gtaoShader);
        if (m_blurShader) device.DestroyShader(m_blurShader);
        if (m_gtaoUbo) device.DestroyBuffer(m_gtaoUbo);
    }
    m_gtaoShader = {};
    m_blurShader = {};
    m_gtaoUbo = {};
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

    GTAOPassUBO uboData{};
    uboData.invProjection = invProjection;
    uboData.projection = projection;
    uboData.fullResolution = glm::vec2(static_cast<float>(fullWidth), static_cast<float>(fullHeight));
    uboData.aoRadius = radius;
    uboData.aoStrength = strength;
    uboData.viewSunDir = viewSunDir;
    uboData.contactShadowLength = contactShadowLength;
    uboData.contactShadowThickness = contactShadowThickness;
    uboData.enableGTAO = enabled ? 1 : 0;
    uboData.enableContactShadows = enableContactShadows ? 1 : 0;
    uboData.frameIndex = frameIndex;

    const rhi::ShaderHandle horizonShader = m_gtaoShader;
    const rhi::ShaderHandle bilateralShader = m_blurShader;
    const rhi::BufferHandle gtaoUbo = m_gtaoUbo;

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

            rhi::GetDevice().UpdateBuffer(gtaoUbo, 0, sizeof(GTAOPassUBO), &uboData);
            cmd.BindShader(horizonShader);
            cmd.BindUniformBuffer(1, gtaoUbo, 0, sizeof(GTAOPassUBO));
            cmd.BindTexture(ShaderBindings::GTAOPass::kHorizonSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    // 2) Horizontal depth-aware bilateral blur
    GTAOBlurPushData blurHPush{};
    blurHPush.invProjection = invProjection;
    blurHPush.blurDirection = glm::vec2(1.0f / static_cast<float>(halfW), 0.0f);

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
            cmd.PushConstants(rhi::ShaderStage::Fragment, &blurHPush, sizeof(blurHPush));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurAOInput, ctx.GetTexture(gtaoRaw));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    // 3) Vertical depth-aware bilateral blur
    GTAOBlurPushData blurVPush{};
    blurVPush.invProjection = invProjection;
    blurVPush.blurDirection = glm::vec2(0.0f, 1.0f / static_cast<float>(halfH));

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
            cmd.PushConstants(rhi::ShaderStage::Fragment, &blurVPush, sizeof(blurVPush));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurAOInput, ctx.GetTexture(gtaoBlurTmp));
            cmd.BindTexture(ShaderBindings::GTAOPass::kBlurSceneDepth, ctx.GetTexture(sceneDepth));
            cmd.Draw(3);
        }
    );

    return gtaoOut;
}
