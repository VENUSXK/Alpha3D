#include "components/SkyAtmosphere.h"

#include <algorithm>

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

void SetAtmosphereUniforms(const Shader& shader, const SkyAtmosphereParams& parameters) {
    shader.setBool("useRayleigh", parameters.useRayleigh);
    shader.setBool("useMie", parameters.useMie);
    shader.setBool("useAbsorption", parameters.useAbsorption);

    shader.setFloat("planetRadius", parameters.planetRadius);
    shader.setFloat("atmosphereRadius", parameters.atmosphereRadius);

    shader.setVec3("rayleighBeta", parameters.rayleighBeta);
    shader.setVec3("mieBeta", parameters.mieBeta);
    shader.setVec3("absorptionBeta", parameters.absorptionBeta);

    shader.setFloat("rayleighHeight", parameters.rayleighHeight);
    shader.setFloat("mieHeight", parameters.mieHeight);
    shader.setFloat("absorptionHeight", parameters.absorptionHeight);
    shader.setFloat("absorptionFalloff", parameters.absorptionFalloff);
}

void SetScatteringUniforms(const Shader& shader, const SkyAtmosphereParams& parameters, const SunLight& sunLight) {
    shader.setBool("useTransmittanceLUT", parameters.useTransmittanceLUT);
    shader.setBool("useSkyViewLUT", parameters.useSkyViewLUT);
    shader.setInt("transmittanceLUT", static_cast<int>(ShaderBindings::SkyPass::kTransmittanceLUT));
    shader.setInt("skyViewLUT", static_cast<int>(ShaderBindings::SkyPass::kSkyViewLUT));
    shader.setInt("shadowMap", static_cast<int>(ShaderBindings::SkyPass::kTerrainShadow));
    shader.setInt("cloudShadowMap", static_cast<int>(ShaderBindings::SkyPass::kCloudShadowCSM));

    shader.setFloat("lightIntensity", sunLight.intensity);
    shader.setVec3("lightColor", sunLight.baseColor);
    shader.setVec3("lightDirection", glm::normalize(sunLight.direction));

    shader.setBool("enableMoon", sunLight.enableMoon);
    shader.setFloat("moonIntensity", sunLight.moonIntensity);
    shader.setVec3("moonColor", sunLight.moonBaseColor);
    shader.setVec3("moonDirection", glm::normalize(sunLight.moonDirection));

    shader.setFloat("cameraHeight", parameters.cameraHeight);
    shader.setFloat("mieG", parameters.mieG);

    shader.setFloat("exposure", parameters.exposure);
    shader.setFloat("gamma", parameters.gamma);

    shader.setInt("primarySteps", parameters.primarySteps);
    shader.setInt("lightSteps", parameters.lightSteps);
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

void SkyAtmosphere::EnsureDummyShadowResources() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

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
    EnsureDummyShadowResources();

    luts.clear();
    luts.reserve(2);
    luts.emplace_back("transmittance_lut.png", 256, 64);
    luts.emplace_back("sky_view_lut.png", 192, 108);
    for (LUT& lut : luts) lut.Allocate();

    shader_sky_atmosphere.use();
    SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
    SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);

    RenderTransmittanceLUT();
    SaveTransmittanceLUT("transmittance_lut.png");
    RenderSkyViewLUT();
    SaveSkyViewLUT("sky_view_lut.png");
    parametersDirty = false;
}

void SkyAtmosphere::RefreshLUTsIfDirty(const SunLight& sunLight) {
    if (!parametersDirty) return;
    EnsureDummyShadowResources();
    shader_sky_atmosphere.use();
    SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
    SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);
    RenderTransmittanceLUT();
    RenderSkyViewLUT();
    shader_sky_atmosphere.setInt("MODE", 0);
    parametersDirty = false;
}

void SkyAtmosphere::ImportLUTs(
    rg::RenderGraph& graph,
    rg::RGTextureHandle& outTransmittanceLUT,
    rg::RGTextureHandle& outSkyViewLUT
) {
    EnsureDummyShadowResources();
    LUT* transLut = GetLUT("transmittance_lut.png");
    LUT* skyLut = GetLUT("sky_view_lut.png");
    if (!transLut || !skyLut) return;
    transLut->Allocate();
    skyLut->Allocate();

    if (!outTransmittanceLUT.IsValid()) {
        outTransmittanceLUT = graph.ImportTexture("TransmittanceLUT", transLut->GetTextureHandle(), MakeLUTDesc(*transLut));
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
    rg::RGTextureHandle& outSkyViewLUT
) {
    ImportLUTs(graph, outTransmittanceLUT, outSkyViewLUT);
    LUT* transLut = GetLUT("transmittance_lut.png");
    LUT* skyLut = GetLUT("sky_view_lut.png");
    if (!transLut || !skyLut) return;

    if (parametersDirty || forceRefresh) {
        graph.ExportTexture(outTransmittanceLUT);
        graph.ExportTexture(outSkyViewLUT);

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

                shader_sky_atmosphere.use();
                SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
                SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);
                shader_sky_atmosphere.setBool("useVolumeShadow", false);
                shader_sky_atmosphere.setBool("useCloudShadow", false);
                cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
                cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
                shader_sky_atmosphere.setInt("MODE", 1);
                shader_sky_atmosphere.setInt("transmittanceLUTSteps", parameters.transmittanceLUTSteps);
                cmd.Draw(3);

                sunLight.UpdateColorFromTransmittanceLUT(
                    *transLut,
                    observerAltitude,
                    parameters.planetRadius,
                    parameters.atmosphereRadius
                );
            }
        );

        const rg::RGTextureHandle transHandle = outTransmittanceLUT;
        graph.AddPass(
            "SkyAtmosphere/SkyViewLUT",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(transHandle);
                builder.SetColorTarget(outSkyViewLUT, rhi::LoadOp::DontCare);
            },
            [this, &sunLight, transHandle](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                shader_sky_atmosphere.use();
                SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
                SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);
                shader_sky_atmosphere.setBool("useVolumeShadow", false);
                shader_sky_atmosphere.setBool("useCloudShadow", false);
                cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, ctx.GetTexture(transHandle));
                cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
                cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
                shader_sky_atmosphere.setInt("MODE", 2);
                cmd.Draw(3);
                shader_sky_atmosphere.setInt("MODE", 0);
                this->parametersDirty = false;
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
    rg::RGTextureHandle skyViewLUT,
    rg::RGTextureHandle terrainShadow,
    const glm::mat4& terrainShadowVP,
    rg::RGTextureHandle cloudShadow,
    bool hasCloudShadow,
    const glm::mat4* cloudShadowVPs,
    float cloudDepthRange,
    float cloudStrength
) {
    EnsureDummyShadowResources();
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

            shader_sky_atmosphere.use();
            SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
            SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);

            shader_sky_atmosphere.setMat4("invProjection", invProj);
            shader_sky_atmosphere.setMat4("invView", invView);
            shader_sky_atmosphere.setVec3("cameraPos", camPos);

            shader_sky_atmosphere.setInt("MODE", 3);
            shader_sky_atmosphere.setInt("aerialPerspectiveSliceCount", static_cast<int>(size));
            shader_sky_atmosphere.setFloat("aerialPerspectiveMaxDistance", parameters.aerialPerspectiveMaxDistance);
            shader_sky_atmosphere.setInt("aerialPerspectiveSteps", parameters.aerialPerspectiveSteps);

            if (transmittanceLUT.IsValid()) {
                cmd.BindTexture(ShaderBindings::SkyPass::kTransmittanceLUT, ctx.GetTexture(transmittanceLUT));
            }
            if (skyViewLUT.IsValid()) {
                cmd.BindTexture(ShaderBindings::SkyPass::kSkyViewLUT, ctx.GetTexture(skyViewLUT));
            }

            shader_sky_atmosphere.setBool("useVolumeShadow", shadowRhi.IsValid() || useCloud);
            shader_sky_atmosphere.setMat4("shadowViewProjection", terrainShadowVP);
            shader_sky_atmosphere.setInt("shadowMap", static_cast<int>(ShaderBindings::SkyPass::kTerrainShadow));
            cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, shadowRhi.IsValid() ? shadowRhi : m_dummyShadowDepth);

            shader_sky_atmosphere.setBool("useCloudShadow", useCloud);
            shader_sky_atmosphere.setMat4("cloudShadowViewProjections[0]", csmVP0);
            shader_sky_atmosphere.setMat4("cloudShadowViewProjections[1]", csmVP1);
            shader_sky_atmosphere.setFloat("cloudShadowDepthRange", cloudDepthRange);
            shader_sky_atmosphere.setFloat("cloudShadowStrength", cloudStrength);
            shader_sky_atmosphere.setInt("cloudShadowMap", static_cast<int>(ShaderBindings::SkyPass::kCloudShadowCSM));
            cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, cloudRhi.IsValid() ? cloudRhi : m_dummyCloudShadowArray);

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

                cmd.BeginRendering(renderInfo);
                shader_sky_atmosphere.setInt("sliceId", static_cast<int>(slice));
                cmd.Draw(3);
                cmd.EndRendering();
            }

            shader_sky_atmosphere.setInt("MODE", 0);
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
    float cloudStrength
) {
    EnsureDummyShadowResources();
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "SkyAtmosphere/Sky");

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    shader_sky_atmosphere.use();
    SetAtmosphereUniforms(shader_sky_atmosphere, parameters);
    SetScatteringUniforms(shader_sky_atmosphere, parameters, sunLight);
    shader_sky_atmosphere.setBool("outputLinear", outputLinear);
    shader_sky_atmosphere.setMat4("invProjection", glm::inverse(camera.GetProjection()));
    shader_sky_atmosphere.setMat4("invView", glm::inverse(camera.GetView()));
    shader_sky_atmosphere.setVec3("cameraPos", camera.GetPosition());
    shader_sky_atmosphere.setInt("MODE", 0);

    if (const LUT* transmittanceLUT = GetLUT("transmittance_lut.png")) transmittanceLUT->Bind(ShaderBindings::SkyPass::kTransmittanceLUT);
    if (const LUT* skyViewLUT = GetLUT("sky_view_lut.png")) skyViewLUT->Bind(ShaderBindings::SkyPass::kSkyViewLUT);

    const bool useCloud = useSceneShadow && hasCloudShadow && cloudShadow.IsValid() && cloudStrength > 0.0f;
    shader_sky_atmosphere.setBool("useVolumeShadow", (terrainShadow.IsValid() || useCloud) && useSceneShadow);
    shader_sky_atmosphere.setMat4("shadowViewProjection", terrainShadowVP);
    shader_sky_atmosphere.setInt("shadowMap", static_cast<int>(ShaderBindings::SkyPass::kTerrainShadow));
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, terrainShadow.IsValid() ? terrainShadow : m_dummyShadowDepth);

    shader_sky_atmosphere.setBool("useCloudShadow", useCloud);
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[0]", cloudShadowVPs ? cloudShadowVPs[0] : glm::mat4(1.0f));
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[1]", cloudShadowVPs ? cloudShadowVPs[1] : glm::mat4(1.0f));
    shader_sky_atmosphere.setFloat("cloudShadowDepthRange", cloudDepthRange);
    shader_sky_atmosphere.setFloat("cloudShadowStrength", cloudStrength);
    shader_sky_atmosphere.setInt("cloudShadowMap", static_cast<int>(ShaderBindings::SkyPass::kCloudShadowCSM));
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, (useCloud && cloudShadow.IsValid()) ? cloudShadow : m_dummyCloudShadowArray);

    cmd.Draw(3);
}

void SkyAtmosphere::Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, bool outputLinear, bool useSceneShadow) {
    A3_PROFILE_PASS(profiler, "Atmosphere");
    RecordSkyDraw(camera, sunLight, outputLinear, useSceneShadow, {}, glm::mat4(1.0f), {}, false, nullptr, 1.0f, 0.0f);
}

void SkyAtmosphere::RenderTransmittanceLUT() {
    LUT* lut = GetLUT("transmittance_lut.png");
    if (!lut) return;
    RenderLUT(*lut, shader_sky_atmosphere, [&](Shader& shader) {
        shader.setInt("MODE", 1);
        shader.setInt("transmittanceLUTSteps", parameters.transmittanceLUTSteps);
    });
}

void SkyAtmosphere::RenderSkyViewLUT() {
    LUT* lut = GetLUT("sky_view_lut.png");
    if (!lut) return;
    RenderLUT(*lut, shader_sky_atmosphere, [&](Shader& shader) {
        if (const LUT* transmittanceLUT = GetLUT("transmittance_lut.png")) {
            transmittanceLUT->Bind(ShaderBindings::SkyPass::kTransmittanceLUT);
        }
        shader.setInt("MODE", 2);
    });
}

bool SkyAtmosphere::SaveTransmittanceLUT(const std::string& outputPath) const {
    const LUT* lut = GetLUT("transmittance_lut.png");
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
        if (m_dummyShadowDepth) device.DestroyTexture(m_dummyShadowDepth);
        if (m_dummyCloudShadowArray) device.DestroyTexture(m_dummyCloudShadowArray);
    }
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

bool SkyAtmosphere::RenderLUT(LUT& lut, Shader& shader, const std::function<void(Shader&)>& configure) {
    EnsureDummyShadowResources();
    lut.Allocate();
    if (!lut.IsValid()) return false;

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, lut.GetName().c_str());

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = lut.GetTextureHandle();
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(lut.GetWidth()), static_cast<uint32_t>(lut.GetHeight()) };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    shader.use();
    shader.setBool("useVolumeShadow", false);
    shader.setBool("useCloudShadow", false);
    shader.setInt("shadowMap", static_cast<int>(ShaderBindings::SkyPass::kTerrainShadow));
    shader.setInt("cloudShadowMap", static_cast<int>(ShaderBindings::SkyPass::kCloudShadowCSM));
    cmd.BindTexture(ShaderBindings::SkyPass::kTerrainShadow, m_dummyShadowDepth);
    cmd.BindTexture(ShaderBindings::SkyPass::kCloudShadowCSM, m_dummyCloudShadowArray);
    configure(shader);
    cmd.Draw(3);
    cmd.EndRendering();

    return true;
}
