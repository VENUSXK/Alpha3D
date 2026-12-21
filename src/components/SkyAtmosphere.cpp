#include "components/SkyAtmosphere.h"

#include "components/SunLight.h"
#include "core/Editor.h"
#include "core/Log.h"
#include "renderer/Camera.h"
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
    shader.setInt("transmittanceLUT", 0);
    shader.setInt("skyViewLUT", 1);
    shader.setInt("shadowMap", 2);
    shader.setInt("cloudShadowMap", 3);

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

void SkyAtmosphere::DestroyAerialPerspectiveVolume() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (rhi::TextureViewHandle& v : m_aerialPerspectiveSliceViews) {
            if (v) device.DestroyTextureView(v);
        }
        if (m_aerialPerspectiveTexture) {
            device.DestroyTexture(m_aerialPerspectiveTexture);
        }
    }
    m_aerialPerspectiveSliceViews.clear();
    m_aerialPerspectiveTexture = {};
    allocatedAerialPerspectiveSize = 0;
}

void SkyAtmosphere::AllocateAerialPerspectiveVolume() {
    const int size = glm::max(parameters.aerialPerspectiveSize, 1);
    if (m_aerialPerspectiveTexture && allocatedAerialPerspectiveSize == size) return;

    DestroyAerialPerspectiveVolume();

    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex3D;
    desc.format = rhi::Format::RGBA16F;
    desc.width = static_cast<uint32_t>(size);
    desc.height = static_cast<uint32_t>(size);
    desc.depthOrLayers = static_cast<uint32_t>(size);
    desc.mipLevels = 1;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
    desc.debugName = "SkyAtmosphere_AerialPerspective3D";
    m_aerialPerspectiveTexture = device.CreateTexture(desc);

    m_aerialPerspectiveSliceViews.resize(static_cast<std::size_t>(size));
    for (int slice = 0; slice < size; ++slice) {
        rhi::TextureViewDesc viewDesc{};
        viewDesc.texture = m_aerialPerspectiveTexture;
        viewDesc.viewType = rhi::TextureType::Tex2D;
        viewDesc.baseMip = 0;
        viewDesc.mipCount = 1;
        viewDesc.baseLayer = static_cast<uint32_t>(slice);
        viewDesc.layerCount = 1;
        m_aerialPerspectiveSliceViews[static_cast<std::size_t>(slice)] = device.CreateTextureView(viewDesc);
    }

    allocatedAerialPerspectiveSize = size;
}

void SkyAtmosphere::RenderAerialPerspectiveVolume(Camera& camera, const SunLight& sunLight) {
    EnsureDummyShadowResources();
    AllocateAerialPerspectiveVolume();

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "SkyAtmosphere/AerialPerspective3D");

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

    shader_sky_atmosphere.setMat4("invProjection", glm::inverse(camera.GetProjection()));
    shader_sky_atmosphere.setMat4("invView", glm::inverse(camera.GetView()));
    shader_sky_atmosphere.setVec3("cameraPos", camera.GetPosition());

    shader_sky_atmosphere.setInt("MODE", 3);
    shader_sky_atmosphere.setInt("aerialPerspectiveSliceCount", allocatedAerialPerspectiveSize);
    shader_sky_atmosphere.setFloat("aerialPerspectiveMaxDistance", parameters.aerialPerspectiveMaxDistance);
    shader_sky_atmosphere.setInt("aerialPerspectiveSteps", parameters.aerialPerspectiveSteps);
    if (const LUT* lut = GetLUT("transmittance_lut.png")) lut->Bind(0);
    if (const LUT* skyLut = GetLUT("sky_view_lut.png")) skyLut->Bind(1);

    const rhi::TextureHandle shadowTex = shadowTextureHandle;
    const rhi::TextureHandle cloudShadowTex = cloudShadowTextureHandle;
    const bool hasCloudShadow = cloudShadowTex.IsValid() && cloudShadowStrength > 0.0f;

    shader_sky_atmosphere.setBool("useVolumeShadow", shadowTex.IsValid() || hasCloudShadow);
    shader_sky_atmosphere.setMat4("shadowViewProjection", shadowViewProjection);
    shader_sky_atmosphere.setInt("shadowMap", 2);
    cmd.BindTexture(2, shadowTex.IsValid() ? shadowTex : m_dummyShadowDepth);

    shader_sky_atmosphere.setBool("useCloudShadow", hasCloudShadow);
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[0]", cloudShadowViewProjections[0]);
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[1]", cloudShadowViewProjections[1]);
    shader_sky_atmosphere.setFloat("cloudShadowDepthRange", cloudShadowDepthRange);
    shader_sky_atmosphere.setFloat("cloudShadowStrength", cloudShadowStrength);
    shader_sky_atmosphere.setInt("cloudShadowMap", 3);
    cmd.BindTexture(3, cloudShadowTex.IsValid() ? cloudShadowTex : m_dummyCloudShadowArray);

    for (int slice = 0; slice < allocatedAerialPerspectiveSize; ++slice) {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.view = m_aerialPerspectiveSliceViews[static_cast<std::size_t>(slice)];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = {
            0, 0,
            static_cast<uint32_t>(allocatedAerialPerspectiveSize),
            static_cast<uint32_t>(allocatedAerialPerspectiveSize)
        };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        shader_sky_atmosphere.setInt("sliceId", slice);
        cmd.Draw(3);
        cmd.EndRendering();
    }

    cmd.Barrier({
        m_aerialPerspectiveTexture,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });

    shader_sky_atmosphere.setInt("MODE", 0);
}

void SkyAtmosphere::BindAerialPerspectiveVolume(unsigned int slot) const {
    if (!rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindTexture(slot, m_aerialPerspectiveTexture);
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

void SkyAtmosphere::Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, bool outputLinear, bool useSceneShadow) {
    A3_PROFILE_PASS(profiler, "Atmosphere");
    EnsureDummyShadowResources();

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "SkyAtmosphere/Sky");

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    shader_sky_atmosphere.use();
    shader_sky_atmosphere.setBool("outputLinear", outputLinear);
    shader_sky_atmosphere.setMat4("invProjection", glm::inverse(camera.GetProjection()));
    shader_sky_atmosphere.setMat4("invView", glm::inverse(camera.GetView()));
    shader_sky_atmosphere.setVec3("cameraPos", camera.GetPosition());
    shader_sky_atmosphere.setInt("MODE", 0);

    if (const LUT* transmittanceLUT = GetLUT("transmittance_lut.png")) transmittanceLUT->Bind(0);
    if (const LUT* skyViewLUT = GetLUT("sky_view_lut.png")) skyViewLUT->Bind(1);

    const rhi::TextureHandle shadowTex = shadowTextureHandle;
    const rhi::TextureHandle cloudShadowTex = cloudShadowTextureHandle;
    const bool hasCloudShadow = useSceneShadow && cloudShadowTex.IsValid() && cloudShadowStrength > 0.0f;

    shader_sky_atmosphere.setBool("useVolumeShadow", (shadowTex.IsValid() || hasCloudShadow) && useSceneShadow);
    shader_sky_atmosphere.setMat4("shadowViewProjection", shadowViewProjection);
    shader_sky_atmosphere.setInt("shadowMap", 2);
    cmd.BindTexture(2, shadowTex.IsValid() ? shadowTex : m_dummyShadowDepth);

    shader_sky_atmosphere.setBool("useCloudShadow", hasCloudShadow);
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[0]", cloudShadowViewProjections[0]);
    shader_sky_atmosphere.setMat4("cloudShadowViewProjections[1]", cloudShadowViewProjections[1]);
    shader_sky_atmosphere.setFloat("cloudShadowDepthRange", cloudShadowDepthRange);
    shader_sky_atmosphere.setFloat("cloudShadowStrength", cloudShadowStrength);
    shader_sky_atmosphere.setInt("cloudShadowMap", 3);
    cmd.BindTexture(3, cloudShadowTex.IsValid() ? cloudShadowTex : m_dummyCloudShadowArray);

    cmd.Draw(3);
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
        if (const LUT* transmittanceLUT = GetLUT("transmittance_lut.png")) transmittanceLUT->Bind(0);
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
    DestroyAerialPerspectiveVolume();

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
    shader.setInt("shadowMap", 2);
    shader.setInt("cloudShadowMap", 3);
    cmd.BindTexture(2, m_dummyShadowDepth);
    cmd.BindTexture(3, m_dummyCloudShadowArray);
    configure(shader);
    cmd.Draw(3);
    cmd.EndRendering();

    cmd.Barrier({
        lut.GetTextureHandle(),
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
    return true;
}
