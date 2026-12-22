#include "components/SkyAtmosphere.h"

#include <algorithm>
#include <cstdint>

#include "components/SunLight.h"
#include "core/Editor.h"
#include "core/Log.h"
#include "renderer/Camera.h"
#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "utils/RenderProfiler.h"

namespace {

struct alignas(16) CloudShadowCSMParamsGPU {
    glm::mat4 viewProjections[2]{ glm::mat4(1.0f), glm::mat4(1.0f) };
    float depthRange = 1.0f;
    float strength = 0.0f;
    int32_t enabled = 0;
    int32_t _pad = 0;
};
static_assert(sizeof(CloudShadowCSMParamsGPU) == 144, "CloudShadowCSMParamsGPU must match Slang std140 layout");

struct alignas(16) SkyAtmosphereUBO {
    glm::mat4 invProjection{ 1.0f };
    glm::mat4 invView{ 1.0f };
    glm::mat4 shadowViewProjection{ 1.0f };
    CloudShadowCSMParamsGPU cloudShadow{};
    glm::vec3 cameraPos{ 0.0f };
    float cameraHeight = 100.0f;
    glm::vec3 lightDirection{ 0.0f, 1.0f, 0.0f };
    float lightIntensity = 1.0f;
    glm::vec3 lightColor{ 1.0f };
    float planetRadius = 6371000.0f;
    glm::vec3 moonDirection{ 0.0f, -1.0f, 0.0f };
    float moonIntensity = 0.0f;
    glm::vec3 moonColor{ 1.0f };
    float atmosphereRadius = 6471000.0f;
    glm::vec3 rayleighBeta{ 0.0f };
    float rayleighHeight = 8000.0f;
    glm::vec3 mieBeta{ 0.0f };
    float mieHeight = 1200.0f;
    glm::vec3 absorptionBeta{ 0.0f };
    float absorptionHeight = 30000.0f;
    float absorptionFalloff = 4000.0f;
    float mieG = 0.5f;
    float exposure = 1.0f;
    float gamma = 2.2f;
    int32_t primarySteps = 128;
    int32_t lightSteps = 8;
    int32_t transmittanceLUTSteps = 64;
    int32_t aerialPerspectiveSliceCount = 32;
    float aerialPerspectiveMaxDistance = 40000.0f;
    int32_t aerialPerspectiveSteps = 32;
    int32_t useRayleigh = 1;
    int32_t useMie = 1;
    int32_t useAbsorption = 1;
    int32_t useTransmittanceLUT = 1;
    int32_t useSkyViewLUT = 1;
    int32_t enableMoon = 0;
    int32_t useVolumeShadow = 0;
    float sunDiskAngularRadius = 0.0047124f; // 0.27 deg half-angle (UE5 physical default)
    float sunDiskIntensity = 120.0f;
    float coronaStrength = 0.15f;
    float multiScatteringFactor = 1.0f;
    int32_t useMultiScatteringLUT = 1;
    int32_t _skyPad0 = 0;
    int32_t _skyPad1 = 0;
};
static_assert(sizeof(SkyAtmosphereUBO) == 560, "SkyAtmosphereUBO must match Slang std140 layout");

struct alignas(16) SkyPushData {
    int32_t mode = 0;
    int32_t sliceId = 0;
    int32_t outputLinear = 1;
    int32_t isIBLBake = 0;
};
static_assert(sizeof(SkyPushData) == 16 && sizeof(SkyPushData) <= 128, "SkyPushData size check");

SkyAtmosphereUBO BuildBaseSkyUBO(const SkyAtmosphereParams& parameters, const SunLight& sunLight) {
    SkyAtmosphereUBO ubo{};
    ubo.cameraHeight = parameters.cameraHeight;
    ubo.lightDirection = glm::normalize(sunLight.direction);
    ubo.lightIntensity = sunLight.intensity;
    ubo.lightColor = sunLight.baseColor;
    ubo.planetRadius = parameters.planetRadius;
    ubo.moonDirection = glm::normalize(sunLight.moonDirection);
    ubo.moonIntensity = sunLight.moonIntensity;
    ubo.moonColor = sunLight.moonBaseColor;
    ubo.atmosphereRadius = parameters.atmosphereRadius;
    ubo.rayleighBeta = parameters.rayleighBeta;
    ubo.rayleighHeight = parameters.rayleighHeight;
    ubo.mieBeta = parameters.mieBeta;
    ubo.mieHeight = parameters.mieHeight;
    ubo.absorptionBeta = parameters.absorptionBeta;
    ubo.absorptionHeight = parameters.absorptionHeight;
    ubo.absorptionFalloff = parameters.absorptionFalloff;
    ubo.mieG = parameters.mieG;
    ubo.exposure = parameters.exposure;
    ubo.gamma = parameters.gamma;
    ubo.primarySteps = parameters.primarySteps;
    ubo.lightSteps = parameters.lightSteps;
    ubo.transmittanceLUTSteps = parameters.transmittanceLUTSteps;
    ubo.aerialPerspectiveSliceCount = std::max(parameters.aerialPerspectiveSize, 1);
    ubo.aerialPerspectiveMaxDistance = parameters.aerialPerspectiveMaxDistance;
    ubo.aerialPerspectiveSteps = parameters.aerialPerspectiveSteps;
    ubo.useRayleigh = parameters.useRayleigh ? 1 : 0;
    ubo.useMie = parameters.useMie ? 1 : 0;
    ubo.useAbsorption = parameters.useAbsorption ? 1 : 0;
    ubo.useTransmittanceLUT = parameters.useTransmittanceLUT ? 1 : 0;
    ubo.useSkyViewLUT = parameters.useSkyViewLUT ? 1 : 0;
    ubo.enableMoon = sunLight.enableMoon ? 1 : 0;
    ubo.useVolumeShadow = 0;
    ubo.sunDiskAngularRadius = glm::radians(std::max(sunLight.diskAngularRadiusDeg, 0.05f));
    ubo.sunDiskIntensity = std::max(sunLight.diskIntensity, 0.0f);
    ubo.coronaStrength = glm::clamp(parameters.coronaStrength, 0.0f, 0.5f);
    ubo.multiScatteringFactor = std::max(parameters.multiScatteringFactor, 0.0f);
    ubo.useMultiScatteringLUT = parameters.useMultiScatteringLUT ? 1 : 0;
    return ubo;
}

rg::RGTextureDesc MakeLUTDesc(const LUT& lut) {
    rg::RGTextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGB16F;
    desc.width = static_cast<uint32_t>(std::max(lut.GetWidth(), 1));
    desc.height = static_cast<uint32_t>(std::max(lut.GetHeight(), 1));
    desc.mipLevels = 1;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc;
    return desc;
}

} // namespace

SkyAtmosphere::~SkyAtmosphere() {
    Unload();
}

void SkyAtmosphere::EnsureResourcesInitialized() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_skyShader) {
        m_skyShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("sky_atmosphere/sky_atmosphere", "SkyAtmosphere_Unified")
        );
    }

    if (!m_skyUbo) {
        rhi::BufferDesc desc{};
        desc.size = sizeof(SkyAtmosphereUBO);
        desc.usage = rhi::BufferUsage::Uniform;
        desc.memoryUsage = rhi::MemoryUsage::HostVisible;
        desc.debugName = "SkyAtmosphere_PassUBO";
        m_skyUbo = device.CreateBuffer(desc);
    }

    if (!m_dummyLut2D) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RGB16F;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.debugName = "SkyAtmosphere_DummyLUT2D";
        m_dummyLut2D = device.CreateTexture(desc);
    }

    if (!m_dummyShadowDepth) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::D32F;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::DepthStencilAttachment;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.compareEnable = true;
        desc.defaultSampler.compareOp = rhi::CompareOp::LessEqual;
        desc.debugName = "SkyAtmosphere_DummyShadowDepth";
        m_dummyShadowDepth = device.CreateTexture(desc);
    }

    if (!m_dummyCloudShadowArray) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2DArray;
        desc.format = rhi::Format::RGB16F;
        desc.width = 1;
        desc.height = 1;
        desc.depthOrLayers = 2;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.debugName = "SkyAtmosphere_DummyCloudShadow";
        m_dummyCloudShadowArray = device.CreateTexture(desc);
    }
}

void SkyAtmosphere::Load(Window&, const SunLight& sunLight) {
    EnsureResourcesInitialized();

    luts.clear();
    luts.reserve(3);
    luts.emplace_back("transmittance_lut.png", 256, 64);
    luts.emplace_back("multi_scattering_lut.png", 32, 32);
    luts.emplace_back("sky_view_lut.png", 192, 108);
    for (LUT& lut : luts) lut.Allocate();

    RenderTransmittanceLUT(sunLight);
    SaveTransmittanceLUT("transmittance_lut.png");
    RenderMultiScatteringLUT(sunLight);
    SaveMultiScatteringLUT("multi_scattering_lut.png");
    RenderSkyViewLUT(sunLight);
    SaveSkyViewLUT("sky_view_lut.png");
    parametersDirty = false;
    skyViewDirty = false;
}

void SkyAtmosphere::RefreshLUTsIfDirty(const SunLight& sunLight) {
    if (!parametersDirty && !skyViewDirty) return;
    EnsureResourcesInitialized();
    if (parametersDirty) {
        RenderTransmittanceLUT(sunLight);
        if (LUT* transLut = GetLUT("transmittance_lut.png")) transLut->InvalidateCpuCache();
        RenderMultiScatteringLUT(sunLight);
    }
    RenderSkyViewLUT(sunLight);
    parametersDirty = false;
    skyViewDirty = false;
}

void SkyAtmosphere::ImportLUTs(
    rg::RenderGraph& graph,
    rg::RGTextureHandle& outTransmittanceLUT,
    rg::RGTextureHandle& outMultiScatteringLUT,
    rg::RGTextureHandle& outSkyViewLUT
) {
    EnsureResourcesInitialized();
    LUT* transLut = GetLUT("transmittance_lut.png");
    LUT* msLut = GetLUT("multi_scattering_lut.png");
    LUT* skyLut = GetLUT("sky_view_lut.png");
    if (!transLut || !msLut || !skyLut) return;
    transLut->Allocate();
    msLut->Allocate();
    skyLut->Allocate();

    if (!outTransmittanceLUT.IsValid()) {
        outTransmittanceLUT = graph.ImportTexture("TransmittanceLUT", transLut->GetTextureHandle(), MakeLUTDesc(*transLut));
    }
    if (!outMultiScatteringLUT.IsValid()) {
        outMultiScatteringLUT = graph.ImportTexture("MultiScatteringLUT", msLut->GetTextureHandle(), MakeLUTDesc(*msLut));
    }
    if (!outSkyViewLUT.IsValid()) {
        outSkyViewLUT = graph.ImportTexture("SkyViewLUT", skyLut->GetTextureHandle(), MakeLUTDesc(*skyLut));
    }
}

void SkyAtmosphere::AddLUTPasses(
    rg::RenderGraph& graph,
    SunLight& sunLight,
    float observerAltitude,
    bool forceRefresh,
    rg::RGTextureHandle& outTransmittanceLUT,
    rg::RGTextureHandle& outMultiScatteringLUT,
    rg::RGTextureHandle& outSkyViewLUT
) {
    ImportLUTs(graph, outTransmittanceLUT, outMultiScatteringLUT, outSkyViewLUT);
    LUT* transLut = GetLUT("transmittance_lut.png");
    LUT* msLut = GetLUT("multi_scattering_lut.png");
    LUT* skyLut = GetLUT("sky_view_lut.png");
    if (!transLut || !msLut || !skyLut) return;

    const bool rebuildTransmittance = parametersDirty || forceRefresh;
    const bool rebuildSkyView = rebuildTransmittance || skyViewDirty;

    if (rebuildTransmittance) {
        graph.ExportTexture(outTransmittanceLUT);
        graph.ExportTexture(outMultiScatteringLUT);

        graph.AddPass(
            "SkyAtmosphere/TransmittanceLUT",
            [&](rg::RenderGraphBuilder& builder) {
                builder.SetColorTarget(outTransmittanceLUT, rhi::LoadOp::DontCare);
            },
            [this, &sunLight, observerAltitude, transLut](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
                const SkyPushData push{ /*mode=*/1, /*sliceId=*/0, /*outputLinear=*/1, 0 };

                rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
                cmd.BindShader(m_skyShader);
                cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
                cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, m_dummyLut2D);
                cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
                cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
                cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
                cmd.BindTexture(ShaderBindings::SkyPass::kMultiScatteringLUT, m_dummyLut2D);
                cmd.Draw(3);

                sunLight.UpdateColorFromTransmittanceLUT(
                    *transLut,
                    observerAltitude,
                    parameters.planetRadius,
                    parameters.atmosphereRadius
                );
                this->parametersDirty = false;
            }
        );

        const rg::RGTextureHandle transHandleForMS = outTransmittanceLUT;
        graph.AddPass(
            "SkyAtmosphere/MultiScatteringLUT",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(transHandleForMS);
                builder.SetColorTarget(outMultiScatteringLUT, rhi::LoadOp::DontCare);
            },
            [this, &sunLight, transHandleForMS](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
                const SkyPushData push{ /*mode=*/4, /*sliceId=*/0, /*outputLinear=*/1, 0 };

                rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
                cmd.BindShader(m_skyShader);
                cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
                cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, ctx.GetTexture(transHandleForMS));
                cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
                cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
                cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
                cmd.BindTexture(ShaderBindings::SkyPass::kMultiScatteringLUT, m_dummyLut2D);
                cmd.Draw(3);
            }
        );
    }

    if (rebuildSkyView) {
        graph.ExportTexture(outSkyViewLUT);

        const rg::RGTextureHandle transHandle = outTransmittanceLUT;
        const rg::RGTextureHandle msHandle = outMultiScatteringLUT;
        graph.AddPass(
            "SkyAtmosphere/SkyViewLUT",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(transHandle);
                if (msHandle.IsValid()) builder.Read(msHandle);
                builder.SetColorTarget(outSkyViewLUT, rhi::LoadOp::DontCare);
            },
            [this, &sunLight, observerAltitude, transLut, transHandle, msHandle, rebuildTransmittance](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
                const SkyPushData push{ /*mode=*/2, /*sliceId=*/0, /*outputLinear=*/1, 0 };

                rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
                cmd.BindShader(m_skyShader);
                cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
                cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, ctx.GetTexture(transHandle));
                cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
                cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
                cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
                cmd.BindTexture(
                    ShaderBindings::SkyPass::kMultiScatteringLUT,
                    msHandle.IsValid() ? ctx.GetTexture(msHandle) : m_dummyLut2D
                );
                cmd.Draw(3);
                if (!rebuildTransmittance) {
                    sunLight.UpdateColorFromTransmittanceLUT(
                        *transLut,
                        observerAltitude,
                        parameters.planetRadius,
                        parameters.atmosphereRadius
                    );
                }
                this->skyViewDirty = false;
            }
        );
    } else {
        sunLight.UpdateColorFromTransmittanceLUT(
            *transLut,
            observerAltitude,
            parameters.planetRadius,
            parameters.atmosphereRadius
        );
    }
}

rg::RGTextureHandle SkyAtmosphere::AddAerialPerspectivePass(
    rg::RenderGraph& graph,
    Camera& camera,
    const SunLight& sunLight,
    rg::RGTextureHandle transmittanceLUT,
    rg::RGTextureHandle multiScatteringLUT,
    rg::RGTextureHandle skyViewLUT,
    rg::RGTextureHandle terrainShadow,
    const glm::mat4& terrainShadowVP,
    rg::RGTextureHandle cloudShadow,
    bool hasCloudShadow,
    const glm::mat4* cloudShadowVPs,
    float cloudDepthRange,
    float cloudStrength
) {
    EnsureResourcesInitialized();
    const uint32_t size = static_cast<uint32_t>(std::max(parameters.aerialPerspectiveSize, 1));

    rg::RGTextureDesc apDesc{};
    apDesc.type = rhi::TextureType::Tex3D;
    apDesc.format = rhi::Format::RGBA16F;
    apDesc.width = size;
    apDesc.height = size;
    apDesc.depthOrLayers = size;
    apDesc.mipLevels = 1;
    apDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    apDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    apDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    apDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    apDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    apDesc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle aerialVolume = graph.CreateTexture("AerialPerspective3D", apDesc);

    const glm::mat4 invProj = glm::inverse(camera.GetProjection());
    const glm::mat4 invView = glm::inverse(camera.GetView());
    const glm::vec3 camPos = camera.GetPosition();
    const glm::mat4 csmVP0 = cloudShadowVPs ? cloudShadowVPs[0] : glm::mat4(1.0f);
    const glm::mat4 csmVP1 = cloudShadowVPs ? cloudShadowVPs[1] : glm::mat4(1.0f);
    const bool useCloud = hasCloudShadow && cloudShadow.IsValid() && cloudStrength > 0.0f;

    graph.AddPass(
        "SkyAtmosphere/AerialPerspective3D",
        [&](rg::RenderGraphBuilder& builder) {
            if (transmittanceLUT.IsValid()) builder.Read(transmittanceLUT);
            if (multiScatteringLUT.IsValid()) builder.Read(multiScatteringLUT);
            if (skyViewLUT.IsValid()) builder.Read(skyViewLUT);
            if (terrainShadow.IsValid()) builder.Read(terrainShadow);
            if (useCloud) builder.Read(cloudShadow);
            builder.Write(aerialVolume, rhi::PipelineStage::ColorAttachmentOutput, rhi::AccessFlags::ColorAttachmentWrite);
        },
        [=, &sunLight](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            const rhi::TextureHandle volumeRhi = ctx.GetTexture(aerialVolume);
            const rhi::TextureHandle shadowRhi = terrainShadow.IsValid() ? ctx.GetTexture(terrainShadow) : rhi::TextureHandle{};
            const rhi::TextureHandle cloudRhi = useCloud ? ctx.GetTexture(cloudShadow) : rhi::TextureHandle{};

            cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetColorWriteMask({ true, true, true, true });
            cmd.SetScissor(false);
            cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
            cmd.BindVertexBuffer(0, {});

            SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
            ubo.invProjection = invProj;
            ubo.invView = invView;
            ubo.cameraPos = camPos;
            ubo.aerialPerspectiveSliceCount = static_cast<int32_t>(size);
            ubo.useVolumeShadow = (shadowRhi.IsValid() || useCloud) ? 1 : 0;
            ubo.shadowViewProjection = terrainShadowVP;
            ubo.cloudShadow.viewProjections[0] = csmVP0;
            ubo.cloudShadow.viewProjections[1] = csmVP1;
            ubo.cloudShadow.depthRange = cloudDepthRange;
            ubo.cloudShadow.strength = cloudStrength;
            ubo.cloudShadow.enabled = useCloud ? 1 : 0;

            rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
            cmd.BindShader(m_skyShader);
            cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));

            cmd.BindTexture(
                ShaderBindings::SkyPass::kTransmittanceLUT,
                transmittanceLUT.IsValid() ? ctx.GetTexture(transmittanceLUT) : m_dummyLut2D
            );
            cmd.BindTexture(
                ShaderBindings::SkyPass::kSkyViewLUT,
                skyViewLUT.IsValid() ? ctx.GetTexture(skyViewLUT) : m_dummyLut2D
            );
            cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, shadowRhi.IsValid() ? shadowRhi : m_dummyShadowDepth);
            cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, cloudRhi.IsValid() ? cloudRhi : m_dummyCloudShadowArray);
            cmd.BindTexture(
                ShaderBindings::SkyPass::kMultiScatteringLUT,
                multiScatteringLUT.IsValid() ? ctx.GetTexture(multiScatteringLUT) : m_dummyLut2D
            );

            for (uint32_t slice = 0; slice < size; ++slice) {
                rhi::RenderingAttachmentDesc colorAtt{};
                colorAtt.texture = volumeRhi;
                colorAtt.mipLevel = 0;
                colorAtt.layerOrSlice = slice;
                colorAtt.bindLayer = true;
                colorAtt.loadOp = rhi::LoadOp::DontCare;
                colorAtt.storeOp = rhi::StoreOp::Store;

                rhi::RenderingInfo renderInfo{};
                renderInfo.renderArea = { 0, 0, size, size };
                renderInfo.colorAttachments = { colorAtt };

                const SkyPushData push{ /*mode=*/3, static_cast<int32_t>(slice), /*outputLinear=*/1, 0 };
                cmd.BeginRendering(renderInfo);
                cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.Draw(3);
                cmd.EndRendering();
            }
        }
    );

    return aerialVolume;
}

void SkyAtmosphere::RecordSkyDraw(
    Camera& camera,
    const SunLight& sunLight,
    bool outputLinear,
    bool useSceneShadow,
    rhi::TextureHandle terrainShadow,
    const glm::mat4& terrainShadowVP,
    rhi::TextureHandle cloudShadow,
    bool hasCloudShadow,
    const glm::mat4* cloudShadowVPs,
    float cloudDepthRange,
    float cloudStrength,
    bool isIBLBake,
    bool depthTestAtFarPlane
) {
    EnsureResourcesInitialized();
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "SkyAtmosphere/Sky");

    cmd.SetDepthState({ depthTestAtFarPlane, false, depthTestAtFarPlane ? rhi::CompareOp::LessEqual : rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    const bool useCloud = useSceneShadow && hasCloudShadow && cloudShadow.IsValid() && cloudStrength > 0.0f;

    SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
    ubo.invProjection = glm::inverse(camera.GetProjection());
    ubo.invView = glm::inverse(camera.GetView());
    ubo.cameraPos = camera.GetPosition();
    ubo.useVolumeShadow = ((terrainShadow.IsValid() || useCloud) && useSceneShadow) ? 1 : 0;
    ubo.shadowViewProjection = terrainShadowVP;
    ubo.cloudShadow.viewProjections[0] = cloudShadowVPs ? cloudShadowVPs[0] : glm::mat4(1.0f);
    ubo.cloudShadow.viewProjections[1] = cloudShadowVPs ? cloudShadowVPs[1] : glm::mat4(1.0f);
    ubo.cloudShadow.depthRange = cloudDepthRange;
    ubo.cloudShadow.strength = cloudStrength;
    ubo.cloudShadow.enabled = useCloud ? 1 : 0;

    const SkyPushData push{ /*mode=*/0, /*sliceId=*/0, outputLinear ? 1 : 0, isIBLBake ? 1 : 0 };

    rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
    cmd.BindShader(m_skyShader);
    cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));

    const LUT* transmittanceLUT = GetLUT("transmittance_lut.png");
    const LUT* multiScatteringLUT = GetLUT("multi_scattering_lut.png");
    const LUT* skyViewLUT = GetLUT("sky_view_lut.png");
    cmd.BindTexture(
        ShaderBindings::SkyPass::kTransmittanceLUT,
        (transmittanceLUT && transmittanceLUT->IsValid()) ? transmittanceLUT->GetTextureHandle() : m_dummyLut2D
    );
    cmd.BindTexture(
        ShaderBindings::SkyPass::kSkyViewLUT,
        (skyViewLUT && skyViewLUT->IsValid()) ? skyViewLUT->GetTextureHandle() : m_dummyLut2D
    );
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, terrainShadow.IsValid() ? terrainShadow : m_dummyShadowDepth);
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, (useCloud && cloudShadow.IsValid()) ? cloudShadow : m_dummyCloudShadowArray);
    cmd.BindTexture(
        ShaderBindings::SkyPass::kMultiScatteringLUT,
        (multiScatteringLUT && multiScatteringLUT->IsValid()) ? multiScatteringLUT->GetTextureHandle() : m_dummyLut2D
    );

    cmd.Draw(3);
}

void SkyAtmosphere::Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, bool outputLinear, bool useSceneShadow) {
    A3_PROFILE_PASS(profiler, "Atmosphere");
    RecordSkyDraw(camera, sunLight, outputLinear, useSceneShadow, {}, glm::mat4(1.0f), {}, false, nullptr, 1.0f, 0.0f);
}

void SkyAtmosphere::RenderTransmittanceLUT(const SunLight& sunLight) {
    EnsureResourcesInitialized();
    LUT* lut = GetLUT("transmittance_lut.png");
    if (!lut) return;
    lut->Allocate();
    if (!lut->IsValid()) return;

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, lut->GetName().c_str());

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = lut->GetTextureHandle();
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(lut->GetWidth()), static_cast<uint32_t>(lut->GetHeight()) };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
    const SkyPushData push{ /*mode=*/1, /*sliceId=*/0, /*outputLinear=*/1, 0 };

    rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
    cmd.BindShader(m_skyShader);
    cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
    cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, m_dummyLut2D);
    cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
    cmd.BindTexture(ShaderBindings::SkyPass::kMultiScatteringLUT, m_dummyLut2D);
    cmd.Draw(3);
    cmd.EndRendering();
    cmd.Barrier({
        lut->GetTextureHandle(),
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
}

void SkyAtmosphere::RenderMultiScatteringLUT(const SunLight& sunLight) {
    EnsureResourcesInitialized();
    LUT* lut = GetLUT("multi_scattering_lut.png");
    if (!lut) return;
    lut->Allocate();
    if (!lut->IsValid()) return;

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, lut->GetName().c_str());

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = lut->GetTextureHandle();
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(lut->GetWidth()), static_cast<uint32_t>(lut->GetHeight()) };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
    const SkyPushData push{ /*mode=*/4, /*sliceId=*/0, /*outputLinear=*/1, 0 };
    const LUT* transmittanceLUT = GetLUT("transmittance_lut.png");

    rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
    cmd.BindShader(m_skyShader);
    cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
    cmd.BindTexture(
        ShaderBindings::SkyPass::kTransmittanceLUT,
        (transmittanceLUT && transmittanceLUT->IsValid()) ? transmittanceLUT->GetTextureHandle() : m_dummyLut2D
    );
    cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
    cmd.BindTexture(ShaderBindings::SkyPass::kMultiScatteringLUT, m_dummyLut2D);
    cmd.Draw(3);
    cmd.EndRendering();
    cmd.Barrier({
        lut->GetTextureHandle(),
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
}

void SkyAtmosphere::RenderSkyViewLUT(const SunLight& sunLight) {
    EnsureResourcesInitialized();
    LUT* lut = GetLUT("sky_view_lut.png");
    if (!lut) return;
    lut->Allocate();
    if (!lut->IsValid()) return;

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, lut->GetName().c_str());

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = lut->GetTextureHandle();
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(lut->GetWidth()), static_cast<uint32_t>(lut->GetHeight()) };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    const SkyAtmosphereUBO ubo = BuildBaseSkyUBO(parameters, sunLight);
    const SkyPushData push{ /*mode=*/2, /*sliceId=*/0, /*outputLinear=*/1, 0 };
    const LUT* transmittanceLUT = GetLUT("transmittance_lut.png");
    const LUT* multiScatteringLUT = GetLUT("multi_scattering_lut.png");

    rhi::GetDevice().UpdateBuffer(m_skyUbo, 0, sizeof(ubo), &ubo);
    cmd.BindShader(m_skyShader);
    cmd.BindUniformBuffer(1, m_skyUbo, 0, sizeof(ubo));
    cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
    cmd.BindTexture(
        ShaderBindings::SkyPass::kTransmittanceLUT,
        (transmittanceLUT && transmittanceLUT->IsValid()) ? transmittanceLUT->GetTextureHandle() : m_dummyLut2D
    );
    cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, m_dummyLut2D);
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
    cmd.BindTexture(
        ShaderBindings::SkyPass::kMultiScatteringLUT,
        (multiScatteringLUT && multiScatteringLUT->IsValid()) ? multiScatteringLUT->GetTextureHandle() : m_dummyLut2D
    );
    cmd.Draw(3);
    cmd.EndRendering();
    cmd.Barrier({
        lut->GetTextureHandle(),
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
}

bool SkyAtmosphere::SaveTransmittanceLUT(const std::string& outputPath) const {
    const LUT* lut = GetLUT("transmittance_lut.png");
    return lut && lut->Save("./generated/LUT/" + outputPath);
}

bool SkyAtmosphere::SaveMultiScatteringLUT(const std::string& outputPath) const {
    const LUT* lut = GetLUT("multi_scattering_lut.png");
    return lut && lut->Save("./generated/LUT/" + outputPath);
}

bool SkyAtmosphere::SaveSkyViewLUT(const std::string& outputPath) const {
    const LUT* lut = GetLUT("sky_view_lut.png");
    return lut && lut->Save("./generated/LUT/" + outputPath);
}

void SkyAtmosphere::Unload() {
    luts.clear();
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_skyShader) device.DestroyShader(m_skyShader);
        if (m_skyUbo) device.DestroyBuffer(m_skyUbo);
        if (m_dummyLut2D) device.DestroyTexture(m_dummyLut2D);
        if (m_dummyShadowDepth) device.DestroyTexture(m_dummyShadowDepth);
        if (m_dummyCloudShadowArray) device.DestroyTexture(m_dummyCloudShadowArray);
    }
    m_skyShader = {};
    m_skyUbo = {};
    m_dummyLut2D = {};
    m_dummyShadowDepth = {};
    m_dummyCloudShadowArray = {};
}

void SkyAtmosphere::RenderEditor(Editor& editor) {
    editor.BeginSkyAtmosphere(*this);
}

LUT* SkyAtmosphere::GetLUT(const std::string& name) {
    for (LUT& lut : luts) if (lut.GetName() == name) return &lut;
    return nullptr;
}

const LUT* SkyAtmosphere::GetLUT(const std::string& name) const {
    for (const LUT& lut : luts) if (lut.GetName() == name) return &lut;
    return nullptr;
}
