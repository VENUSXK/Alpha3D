#include "renderer/IBL.h"

#include <algorithm>
#include <cstddef>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "renderer/Camera.h"
#include "renderer/ltc_matrix.hpp"
#include "renderer/Model.h"
#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/Scene.h"
#include "utils/RenderProfiler.h"

namespace {

struct alignas(16) ConvolutionUBO {
    glm::mat4 projection{ 1.0f };
};
static_assert(sizeof(ConvolutionUBO) == 64, "ConvolutionUBO std140 check");

struct alignas(16) PrefilterPushData {
    glm::mat4 view{ 1.0f };
    float roughness = 0.0f;
    float _pad0 = 0.0f;
    float _pad1 = 0.0f;
    float _pad2 = 0.0f;
};
static_assert(sizeof(PrefilterPushData) == 80 && sizeof(PrefilterPushData) <= 128, "PrefilterPushData size check");

} // namespace

void IBL::EnsureShadersAndBuffers() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_irradianceShader) {
        m_irradianceShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("pbr/irradiance_convolution", "IBL_IrradianceConvolution")
        );
    }
    if (!m_prefilterShader) {
        m_prefilterShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("pbr/prefilter_convolution", "IBL_PrefilterConvolution")
        );
    }
    if (!m_brdfIntegrateShader) {
        m_brdfIntegrateShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("pbr/brdf_integrate", "IBL_BRDFIntegrate")
        );
    }
    if (!m_convUbo) {
        rhi::BufferDesc desc{};
        desc.size = sizeof(ConvolutionUBO);
        desc.usage = rhi::BufferUsage::Uniform;
        desc.memoryUsage = rhi::MemoryUsage::HostVisible;
        desc.debugName = "IBL_ConvolutionUBO";
        m_convUbo = device.CreateBuffer(desc);
    }
}

void IBL::EnsureQuadBuffer() {
    if (m_quadVbo || !rhi::HasDevice()) return;

    static constexpr float quadVertices[] = {
        -1.0f,  1.0f, 0.0f, 0.0f, 1.0f,
        -1.0f, -1.0f, 0.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 0.0f, 1.0f, 1.0f,
         1.0f, -1.0f, 0.0f, 1.0f, 0.0f,
    };

    rhi::BufferDesc bufDesc{};
    bufDesc.size = sizeof(quadVertices);
    bufDesc.usage = rhi::BufferUsage::Vertex;
    bufDesc.memoryUsage = rhi::MemoryUsage::DeviceLocal;
    bufDesc.initialData = quadVertices;
    bufDesc.debugName = "IBL_QuadVBO";
    m_quadVbo = rhi::GetDevice().CreateBuffer(bufDesc);
}

void IBL::DrawFullscreenQuad() {
    EnsureQuadBuffer();
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();

    rhi::VertexInputDesc layout{};
    layout.bindings.push_back({ 0, 5 * sizeof(float) });
    layout.attributes.push_back({ 0, 0, rhi::VertexFormat::Float3, 0 });
    layout.attributes.push_back({ 1, 0, rhi::VertexFormat::Float2, 3 * sizeof(float) });

    cmd.SetVertexInput(layout);
    cmd.BindVertexBuffer(0, m_quadVbo, 0);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleStrip);
    cmd.Draw(4);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});
}

void IBL::BakeBRDFLUT() {
    EnsureShadersAndBuffers();
    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::RHICommandList& cmd = device.GetImmediateCommandList();

    if (!brdfLUTTexture) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RG16F;
        desc.width = 512;
        desc.height = 512;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_BRDF_LUT";
        brdfLUTTexture = device.CreateTexture(desc);
    }

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = brdfLUTTexture;
    colorAtt.loadOp = rhi::LoadOp::Clear;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo renderInfo{};
    renderInfo.renderArea = { 0, 0, 512, 512 };
    renderInfo.colorAttachments = { colorAtt };

    cmd.BeginRendering(renderInfo);
    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.BindShader(m_brdfIntegrateShader);
    DrawFullscreenQuad();
    cmd.EndRendering();

    cmd.Barrier({
        brdfLUTTexture,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
}

void IBL::Render(Scene& scene, Camera& camera, RenderProfiler& profiler) {
    EnsureShadersAndBuffers();
    constexpr uint32_t captureSize = 1024;
    constexpr uint32_t prefilterResolution = 1024;
    constexpr uint32_t maxMipLevels = 5;

    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "IBL/BakeEnvironment");

    const glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    const glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3( 1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 1, 0), glm::vec3(0, 0, 1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0,-1, 0), glm::vec3(0, 0,-1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 0, 1), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 0,-1), glm::vec3(0,-1, 0)),
    };

    if (envCubemap) device.DestroyTexture(envCubemap);
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCube;
        desc.format = rhi::Format::RGB16F;
        desc.width = captureSize;
        desc.height = captureSize;
        desc.mipLevels = 0;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc | rhi::TextureUsage::TransferDst;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.mipmapMode = rhi::MipmapMode::None;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_EnvCubemap";
        envCubemap = device.CreateTexture(desc);
    }

    rhi::TextureDesc depthDesc{};
    depthDesc.type = rhi::TextureType::Tex2D;
    depthDesc.format = rhi::Format::D24_UNORM;
    depthDesc.width = captureSize;
    depthDesc.height = captureSize;
    depthDesc.mipLevels = 1;
    depthDesc.usage = rhi::TextureUsage::DepthStencilAttachment;
    depthDesc.debugName = "IBL_CaptureDepth";
    rhi::TextureHandle captureDepth = device.CreateTexture(depthDesc);

    Camera captureCamera = camera;
    captureCamera.SetPosition(glm::vec3(0.0f));
    captureCamera.SetProjection(captureProjection);

    scene.GetAtmosphere().RefreshLUTsIfDirty(scene.GetSunLight());

    for (uint32_t face = 0; face < 6; ++face) {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = envCubemap;
        colorAtt.mipLevel = 0;
        colorAtt.layerOrSlice = face;
        colorAtt.bindLayer = true;
        colorAtt.loadOp = rhi::LoadOp::Clear;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingAttachmentDesc depthAtt{};
        depthAtt.texture = captureDepth;
        depthAtt.loadOp = rhi::LoadOp::Clear;
        depthAtt.storeOp = rhi::StoreOp::DontCare;
        depthAtt.clearDepth = 1.0f;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, captureSize, captureSize };
        renderInfo.colorAttachments = { colorAtt };
        renderInfo.hasDepthAttachment = true;
        renderInfo.depthAttachment = depthAtt;

        captureCamera.SetDirection(captureViews[face]);
        cmd.BeginRendering(renderInfo);
        scene.RenderSkyLight(captureCamera, profiler, true);
        cmd.EndRendering();
    }

    device.DestroyTexture(captureDepth);

    cmd.GenerateMipmaps(envCubemap);
    {
        rhi::SamplerDesc mipSampler{};
        mipSampler.minFilter = rhi::FilterMode::Linear;
        mipSampler.magFilter = rhi::FilterMode::Linear;
        mipSampler.mipmapMode = rhi::MipmapMode::Linear;
        mipSampler.addressU = rhi::AddressMode::ClampToEdge;
        mipSampler.addressV = rhi::AddressMode::ClampToEdge;
        mipSampler.addressW = rhi::AddressMode::ClampToEdge;
        device.UpdateTextureSampler(envCubemap, mipSampler);
    }

    const ConvolutionUBO convUbo{ captureProjection };
    device.UpdateBuffer(m_convUbo, 0, sizeof(convUbo), &convUbo);

    // Stage 2: Irradiance Cubemap
    if (irradianceMap) device.DestroyTexture(irradianceMap);
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCube;
        desc.format = rhi::Format::RGB16F;
        desc.width = 32;
        desc.height = 32;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_IrradianceCubemap";
        irradianceMap = device.CreateTexture(desc);
    }

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });

    cmd.BindShader(m_irradianceShader);
    cmd.BindUniformBuffer(1, m_convUbo, 0, sizeof(ConvolutionUBO));
    cmd.BindTexture(0, envCubemap);

    for (uint32_t face = 0; face < 6; ++face) {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = irradianceMap;
        colorAtt.mipLevel = 0;
        colorAtt.layerOrSlice = face;
        colorAtt.bindLayer = true;
        colorAtt.loadOp = rhi::LoadOp::Clear;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, 32, 32 };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.PushConstants(rhi::ShaderStage::Vertex, &captureViews[face], sizeof(glm::mat4));
        cubeModel.DrawGeometry();
        cmd.EndRendering();
    }

    // Stage 3: Prefilter Cubemap
    if (prefilterMap) device.DestroyTexture(prefilterMap);
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCube;
        desc.format = rhi::Format::RGB16F;
        desc.width = prefilterResolution;
        desc.height = prefilterResolution;
        desc.mipLevels = maxMipLevels;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_PrefilterCubemap";
        prefilterMap = device.CreateTexture(desc);
    }

    cmd.BindShader(m_prefilterShader);
    cmd.BindUniformBuffer(1, m_convUbo, 0, sizeof(ConvolutionUBO));
    cmd.BindTexture(0, envCubemap);

    for (uint32_t mip = 0; mip < maxMipLevels; ++mip) {
        const uint32_t mipSize = prefilterResolution >> mip;
        const float roughness = static_cast<float>(mip) / static_cast<float>(maxMipLevels - 1);
        for (uint32_t face = 0; face < 6; ++face) {
            rhi::RenderingAttachmentDesc colorAtt{};
            colorAtt.texture = prefilterMap;
            colorAtt.mipLevel = mip;
            colorAtt.layerOrSlice = face;
            colorAtt.bindLayer = true;
            colorAtt.loadOp = rhi::LoadOp::Clear;
            colorAtt.storeOp = rhi::StoreOp::Store;

            rhi::RenderingInfo renderInfo{};
            renderInfo.renderArea = { 0, 0, mipSize, mipSize };
            renderInfo.colorAttachments = { colorAtt };

            PrefilterPushData push{};
            push.view = captureViews[face];
            push.roughness = roughness;

            cmd.BeginRendering(renderInfo);
            cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
            cubeModel.DrawGeometry();
            cmd.EndRendering();
        }
    }

    cmd.Barrier({
        irradianceMap,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
    cmd.Barrier({
        prefilterMap,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });

    // Stage 4: BRDF LUT
    BakeBRDFLUT();

    dirty = false;
}

void IBL::FillSkyIBLParams(const SunLight& sunLight, SkyIBLParamsGPU& outParams) const {
    const float invRefIntensity = 1.0f / glm::max(bakedSkyReferenceIntensity, 0.001f);

    const float skySlice = LatitudeToSlice(sunLight.latitude);
    const float skySlice0 = glm::floor(skySlice);
    const float skySlice1 = glm::min(skySlice0 + 1.0f, static_cast<float>(SKY_IBL_SLICES - 1));
    const float skySliceBlend = skySlice - skySlice0;
    const glm::mat4 skyIblRotation = glm::rotate(glm::mat4(1.0f), glm::radians(sunLight.longitude), glm::vec3(0.0f, 1.0f, 0.0f));
    const float sunHorizonFade = glm::smoothstep(-6.0f, -2.0f, sunLight.latitude);
    const glm::vec3 skyIblScale = sunLight.baseColor * (sunLight.intensity * invRefIntensity * sunHorizonFade);

    const float moonSlice = LatitudeToSlice(sunLight.moonLatitude);
    const float moonSlice0 = glm::floor(moonSlice);
    const float moonSlice1 = glm::min(moonSlice0 + 1.0f, static_cast<float>(SKY_IBL_SLICES - 1));
    const float moonSliceBlend = moonSlice - moonSlice0;
    const glm::mat4 moonIblRotation = glm::rotate(glm::mat4(1.0f), glm::radians(sunLight.moonLongitude), glm::vec3(0.0f, 1.0f, 0.0f));
    const float moonHorizonFade = sunLight.enableMoon ? glm::smoothstep(-6.0f, -2.0f, sunLight.moonLatitude) : 0.0f;
    const glm::vec3 moonIblScale = sunLight.moonBaseColor * (sunLight.moonIntensity * invRefIntensity * moonHorizonFade);

    outParams = SkyIBLParamsGPU{};
    outParams.skyRotation = skyIblRotation;
    outParams.moonRotation = moonIblRotation;
    outParams.skyScale = skyIblScale;
    outParams.skySlice0 = skySlice0;
    outParams.skySlice1 = skySlice1;
    outParams.skyBlend = skySliceBlend;
    outParams.moonSlice0 = moonSlice0;
    outParams.moonSlice1 = moonSlice1;
    outParams.moonScale = moonIblScale;
    outParams.moonBlend = moonSliceBlend;
}

void IBL::BindMainPassTextures(rhi::RHICommandList& cmd) const {
    cmd.BindTexture(ShaderBindings::MainPass::kSkyIrradianceArray, skyIrradianceArray);
    cmd.BindTexture(ShaderBindings::MainPass::kSkyPrefilterArray, skyPrefilterArray);
    cmd.BindTexture(ShaderBindings::MainPass::kBrdfLUT, brdfLUTTexture);
    cmd.BindTexture(ShaderBindings::MainPass::kLTC1, ltc1Texture);
    cmd.BindTexture(ShaderBindings::MainPass::kLTC2, ltc2Texture);
}

float IBL::SliceToLatitude(int sliceIndex) {
    const float u = static_cast<float>(std::clamp(sliceIndex, 0, SKY_IBL_SLICES - 1)) / static_cast<float>(SKY_IBL_SLICES - 1);
    return SKY_IBL_MIN_LATITUDE + (SKY_IBL_MAX_LATITUDE - SKY_IBL_MIN_LATITUDE) * (u * u);
}

float IBL::LatitudeToSlice(float latitude) {
    const float norm = glm::clamp(
        (latitude - SKY_IBL_MIN_LATITUDE) / (SKY_IBL_MAX_LATITUDE - SKY_IBL_MIN_LATITUDE),
        0.0f, 1.0f
    );
    return glm::sqrt(norm) * static_cast<float>(SKY_IBL_SLICES - 1);
}

void IBL::BindSkyIrradianceArray(unsigned int slot) const {
    if (!rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindTexture(slot, skyIrradianceArray);
}

void IBL::EnsurePersistentResources() {
    if (!rhi::HasDevice()) return;
    EnsureShadersAndBuffers();
    rhi::RHIDevice& device = rhi::GetDevice();

    constexpr uint32_t irradianceSize = 32;
    constexpr uint32_t prefilterSize = 128;
    constexpr uint32_t maxMipLevels = 5;

    if (!skyIrradianceArray) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCubeArray;
        desc.format = rhi::Format::RGB16F;
        desc.width = irradianceSize;
        desc.height = irradianceSize;
        desc.depthOrLayers = 6 * SKY_IBL_SLICES;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_SkyIrradianceArray";
        skyIrradianceArray = device.CreateTexture(desc);
    }

    if (!skyPrefilterArray) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCubeArray;
        desc.format = rhi::Format::RGB16F;
        desc.width = prefilterSize;
        desc.height = prefilterSize;
        desc.depthOrLayers = 6 * SKY_IBL_SLICES;
        desc.mipLevels = maxMipLevels;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_SkyPrefilterArray";
        skyPrefilterArray = device.CreateTexture(desc);
    }

    if (!brdfLUTTexture) {
        BakeBRDFLUT();
    }

    if (!ltc1Texture) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RGBA32F;
        desc.width = 64;
        desc.height = 64;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_LTC1";
        ltc1Texture = device.CreateTexture(desc);
        device.UploadTextureData(ltc1Texture, 0, 0, 0, 0, 64, 64, 1, rhi::PixelDataFormat::RGBA32_FLOAT, LTC1);
    }

    if (!ltc2Texture) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RGBA32F;
        desc.width = 64;
        desc.height = 64;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.debugName = "IBL_LTC2";
        ltc2Texture = device.CreateTexture(desc);
        device.UploadTextureData(ltc2Texture, 0, 0, 0, 0, 64, 64, 1, rhi::PixelDataFormat::RGBA32_FLOAT, LTC2);
    }
}

void IBL::AddSkyAtmosphereTablePass(
    rg::RenderGraph& graph,
    SkyAtmosphere& atmosphere,
    const SunLight& referenceSun,
    Camera& camera,
    rg::RGTextureHandle rgTransmittanceLUT,
    rg::RGTextureHandle rgMultiScatteringLUT,
    rg::RGTextureHandle rgSkyViewLUT,
    rg::RGTextureHandle& outSkyIrradianceArray,
    rg::RGTextureHandle& outSkyPrefilterArray
) {
    EnsurePersistentResources();

    rg::RGTextureDesc irrDesc{};
    irrDesc.type = rhi::TextureType::TexCubeArray;
    irrDesc.format = rhi::Format::RGB16F;
    irrDesc.width = 32;
    irrDesc.height = 32;
    irrDesc.depthOrLayers = 6 * SKY_IBL_SLICES;
    irrDesc.mipLevels = 1;
    outSkyIrradianceArray = graph.ImportTexture("SkyIrradianceArray", skyIrradianceArray, irrDesc);

    rg::RGTextureDesc prefDesc{};
    prefDesc.type = rhi::TextureType::TexCubeArray;
    prefDesc.format = rhi::Format::RGB16F;
    prefDesc.width = 128;
    prefDesc.height = 128;
    prefDesc.depthOrLayers = 6 * SKY_IBL_SLICES;
    prefDesc.mipLevels = 5;
    outSkyPrefilterArray = graph.ImportTexture("SkyPrefilterArray", skyPrefilterArray, prefDesc);

    rg::RGTextureDesc brdfDesc{};
    brdfDesc.type = rhi::TextureType::Tex2D;
    brdfDesc.format = rhi::Format::RG16F;
    brdfDesc.width = 512;
    brdfDesc.height = 512;
    graph.ImportTexture("IBL_BrdfLUT", brdfLUTTexture, brdfDesc);

    rg::RGTextureDesc ltcDesc{};
    ltcDesc.type = rhi::TextureType::Tex2D;
    ltcDesc.format = rhi::Format::RGBA32F;
    ltcDesc.width = 64;
    ltcDesc.height = 64;
    graph.ImportTexture("IBL_LTC1", ltc1Texture, ltcDesc);
    graph.ImportTexture("IBL_LTC2", ltc2Texture, ltcDesc);

    if (!skyTableDirty) return;

    graph.ExportTexture(outSkyIrradianceArray);
    graph.ExportTexture(outSkyPrefilterArray);

    const rg::RGTextureHandle irrHandle = outSkyIrradianceArray;
    const rg::RGTextureHandle prefHandle = outSkyPrefilterArray;

    graph.AddPass(
        "One-time/Sky Atmosphere IBL Table",
        [&](rg::RenderGraphBuilder& builder) {
            if (rgTransmittanceLUT.IsValid()) builder.Write(rgTransmittanceLUT);
            if (rgMultiScatteringLUT.IsValid()) builder.Write(rgMultiScatteringLUT);
            if (rgSkyViewLUT.IsValid()) builder.Write(rgSkyViewLUT);
            builder.Write(irrHandle);
            builder.Write(prefHandle);
        },
        [this, &atmosphere, &referenceSun, &camera](const rg::RenderGraphContext&) {
            BakeSkyAtmosphereTableImpl(atmosphere, referenceSun, camera);
        }
    );
}

void IBL::RenderSkyAtmosphereTable(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera, RenderProfiler& profiler) {
    A3_PROFILE_PASS(profiler, "One-time/Sky Atmosphere IBL Table");
    BakeSkyAtmosphereTableImpl(atmosphere, referenceSun, camera);
}

void IBL::BakeSkyAtmosphereTableImpl(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera) {
    EnsurePersistentResources();

    constexpr uint32_t skyCaptureSize = 128;
    constexpr uint32_t irradianceSize = 32;
    constexpr uint32_t prefilterSize = 128;
    constexpr uint32_t maxMipLevels = 5;

    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "IBL/SkyAtmosphereTable");

    rhi::TextureDesc tempCubeDesc{};
    tempCubeDesc.type = rhi::TextureType::TexCube;
    tempCubeDesc.format = rhi::Format::RGB16F;
    tempCubeDesc.width = skyCaptureSize;
    tempCubeDesc.height = skyCaptureSize;
    tempCubeDesc.mipLevels = 0;
    tempCubeDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc | rhi::TextureUsage::TransferDst;
    tempCubeDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    tempCubeDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    tempCubeDesc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
    tempCubeDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    tempCubeDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    tempCubeDesc.defaultSampler.addressW = rhi::AddressMode::ClampToEdge;
    tempCubeDesc.debugName = "IBL_TempSkyCubemap";
    rhi::TextureHandle tempSkyCubemap = device.CreateTexture(tempCubeDesc);

    const glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    const glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3( 1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 1, 0), glm::vec3(0, 0, 1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0,-1, 0), glm::vec3(0, 0,-1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 0, 1), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, 0,-1), glm::vec3(0,-1, 0)),
    };

    const ConvolutionUBO convUbo{ captureProjection };
    device.UpdateBuffer(m_convUbo, 0, sizeof(convUbo), &convUbo);

    Camera captureCamera = camera;
    captureCamera.SetPosition(glm::vec3(0.0f));
    captureCamera.SetProjection(captureProjection);

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);

    SunLight tempSun;
    tempSun.enableMoon = false;
    tempSun.longitude = 0.0f;
    bakedSkyReferenceIntensity = glm::max(tempSun.intensity, 0.001f);
    tempSun.baseColor = referenceSun.baseColor;
    tempSun.intensity = referenceSun.intensity;

    for (int slice = 0; slice < SKY_IBL_SLICES; ++slice) {
        tempSun.latitude = SliceToLatitude(slice);
        tempSun.UpdateDirection();
        atmosphere.MarkSunDirty();
        atmosphere.RefreshLUTsIfDirty(tempSun);

        // 1) Render pure sky-atmosphere into temp cubemap
        for (uint32_t face = 0; face < 6; ++face) {
            rhi::RenderingAttachmentDesc colorAtt{};
            colorAtt.texture = tempSkyCubemap;
            colorAtt.mipLevel = 0;
            colorAtt.layerOrSlice = face;
            colorAtt.bindLayer = true;
            colorAtt.loadOp = rhi::LoadOp::Clear;
            colorAtt.storeOp = rhi::StoreOp::Store;

            rhi::RenderingInfo renderInfo{};
            renderInfo.renderArea = { 0, 0, skyCaptureSize, skyCaptureSize };
            renderInfo.colorAttachments = { colorAtt };

            captureCamera.SetDirection(captureViews[face]);
            cmd.BeginRendering(renderInfo);
            atmosphere.RecordSkyDraw(captureCamera, tempSun, true, false, {}, glm::mat4(1.0f), {}, false, nullptr, 1.0f, 0.0f, /*isIBLBake=*/true);
            cmd.EndRendering();
        }

        cmd.GenerateMipmaps(tempSkyCubemap);

        // 2) Convolve into skyIrradianceArray layer (slice * 6 + face)
        cmd.BindShader(m_irradianceShader);
        cmd.BindUniformBuffer(1, m_convUbo, 0, sizeof(ConvolutionUBO));
        cmd.BindTexture(0, tempSkyCubemap);

        for (uint32_t face = 0; face < 6; ++face) {
            rhi::RenderingAttachmentDesc colorAtt{};
            colorAtt.texture = skyIrradianceArray;
            colorAtt.mipLevel = 0;
            colorAtt.layerOrSlice = static_cast<uint32_t>(slice * 6) + face;
            colorAtt.bindLayer = true;
            colorAtt.loadOp = rhi::LoadOp::Clear;
            colorAtt.storeOp = rhi::StoreOp::Store;

            rhi::RenderingInfo renderInfo{};
            renderInfo.renderArea = { 0, 0, irradianceSize, irradianceSize };
            renderInfo.colorAttachments = { colorAtt };

            cmd.BeginRendering(renderInfo);
            cmd.PushConstants(rhi::ShaderStage::Vertex, &captureViews[face], sizeof(glm::mat4));
            cubeModel.DrawGeometry();
            cmd.EndRendering();
        }

        // 3) Convolve specular prefilter into skyPrefilterArray
        cmd.BindShader(m_prefilterShader);
        cmd.BindUniformBuffer(1, m_convUbo, 0, sizeof(ConvolutionUBO));
        cmd.BindTexture(0, tempSkyCubemap);

        for (uint32_t mip = 0; mip < maxMipLevels; ++mip) {
            const uint32_t mipSize = prefilterSize >> mip;
            const float roughness = static_cast<float>(mip) / static_cast<float>(maxMipLevels - 1);
            for (uint32_t face = 0; face < 6; ++face) {
                rhi::RenderingAttachmentDesc colorAtt{};
                colorAtt.texture = skyPrefilterArray;
                colorAtt.mipLevel = mip;
                colorAtt.layerOrSlice = static_cast<uint32_t>(slice * 6) + face;
                colorAtt.bindLayer = true;
                colorAtt.loadOp = rhi::LoadOp::Clear;
                colorAtt.storeOp = rhi::StoreOp::Store;

                rhi::RenderingInfo renderInfo{};
                renderInfo.renderArea = { 0, 0, mipSize, mipSize };
                renderInfo.colorAttachments = { colorAtt };

                PrefilterPushData push{};
                push.view = captureViews[face];
                push.roughness = roughness;

                cmd.BeginRendering(renderInfo);
                cmd.PushConstants(rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment, &push, sizeof(push));
                cubeModel.DrawGeometry();
                cmd.EndRendering();
            }
        }
    }

    device.DestroyTexture(tempSkyCubemap);

    cmd.Barrier({
        skyIrradianceArray,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });
    cmd.Barrier({
        skyPrefilterArray,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });

    atmosphere.MarkSunDirty();
    skyTableDirty = false;
}

void IBL::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (envCubemap)            device.DestroyTexture(envCubemap);
        if (irradianceMap)         device.DestroyTexture(irradianceMap);
        if (prefilterMap)          device.DestroyTexture(prefilterMap);
        if (brdfLUTTexture)        device.DestroyTexture(brdfLUTTexture);
        if (skyIrradianceArray)    device.DestroyTexture(skyIrradianceArray);
        if (skyPrefilterArray)     device.DestroyTexture(skyPrefilterArray);
        if (ltc1Texture)           device.DestroyTexture(ltc1Texture);
        if (ltc2Texture)           device.DestroyTexture(ltc2Texture);
        if (m_irradianceShader)    device.DestroyShader(m_irradianceShader);
        if (m_prefilterShader)     device.DestroyShader(m_prefilterShader);
        if (m_brdfIntegrateShader) device.DestroyShader(m_brdfIntegrateShader);
        if (m_convUbo)             device.DestroyBuffer(m_convUbo);
        if (m_quadVbo)             device.DestroyBuffer(m_quadVbo);
    }
    envCubemap = {};
    irradianceMap = {};
    prefilterMap = {};
    brdfLUTTexture = {};
    skyIrradianceArray = {};
    skyPrefilterArray = {};
    ltc1Texture = {};
    ltc2Texture = {};
    m_irradianceShader = {};
    m_prefilterShader = {};
    m_brdfIntegrateShader = {};
    m_convUbo = {};
    m_quadVbo = {};
}

IBL::~IBL() {
    Unload();
}
