#include "components/VolumetricCloud.h"

#include <algorithm>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>

#include "components/PointLight.h"
#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "core/Editor.h"
#include "core/Time.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "renderer/ShaderBindings.h"
#include "renderer/Texture.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/GameObject.h"
#include "scene/Scene.h"

namespace {

struct alignas(16) CloudShadowCSMParamsGPU {
    glm::mat4 viewProjections[2]{ glm::mat4(1.0f), glm::mat4(1.0f) };
    float depthRange = 1.0f;
    float strength = 0.0f;
    int32_t enabled = 0;
    int32_t _pad = 0;
};
static_assert(sizeof(CloudShadowCSMParamsGPU) == 144, "CloudShadowCSMParamsGPU std140 check");

struct alignas(16) CloudShadowPassUBO {
    glm::mat4 model{ 1.0f };
    glm::mat4 inverseModel{ 1.0f };
    glm::vec4 stratusProfile{ 0.0f };
    glm::vec4 stratocumulusProfile{ 0.0f };
    glm::vec4 cumulusProfile{ 0.0f };
    glm::vec3 windDirection{ 0.0f, 0.0f, 1.0f };
    float densityScale = 0.45f;
    float extinction = 0.1f;
    float cloudOpacity = 1.0f;
    float cloudTopOffset = 0.0f;
    float anvilBias = 0.0f;
    float cloudCoverageBlend = 0.5f;
    float coverageBlendAmplitude = 0.2f;
    float coverageBlendSpeed = 1.0f;
    float lowFreqNoiseScale = 2000.0f;
    float cloudMapScale = 10000.0f;
    float windSpeed = 40.0f;
    float noiseSpeed = 20.0f;
    float time = 0.0f;
    int32_t animateCoverageBlend = 0;
    int32_t useLowFreqNoise = 1;
    int32_t useHeightProfile = 1;
    int32_t useBaseReduction = 1;
};
static_assert(sizeof(CloudShadowPassUBO) == 256, "CloudShadowPassUBO std140 check");

struct alignas(16) CloudShadowPushData {
    glm::mat4 invCloudShadowViewProjection{ 1.0f };
};
static_assert(sizeof(CloudShadowPushData) == 64 && sizeof(CloudShadowPushData) <= 128, "CloudShadowPushData check");

struct alignas(16) GodRaysSpotGPU {
    glm::mat4 shadowViewProjection{ 1.0f };
    glm::vec4 positionAndRange{ 0.0f };
    glm::vec4 rightAndIntensity{ 0.0f };
    glm::vec4 upAndBeamStrength{ 0.0f };
    glm::vec4 directionAndPad{ 0.0f };
    glm::vec4 barnTanAndPad{ 0.0f };
    glm::vec4 sizeAndPad{ 0.0f };
    glm::vec4 colorAndPad{ 0.0f };
};
static_assert(sizeof(GodRaysSpotGPU) == 176, "GodRaysSpotGPU std140 check");

struct alignas(16) GodRaysPassUBO {
    glm::mat4 invProjection{ 1.0f };
    glm::mat4 invView{ 1.0f };
    glm::mat4 terrainShadowViewProjection{ 1.0f };
    CloudShadowCSMParamsGPU cloudShadow{};
    GodRaysSpotGPU spots[3]{};
    glm::vec3 cameraPos{ 0.0f };
    float lightIntensity = 1.0f;
    glm::vec3 lightDirection{ 0.0f, 1.0f, 0.0f };
    float godRayDensity = 0.0f;
    glm::vec3 lightColor{ 1.0f };
    float godRayAnisotropy = 0.89f;
    float godRayMaxDistance = 15000.0f;
    float godRayHeightFalloff = 1200.0f;
    float cloudBottomY = 1600.0f;
    int32_t frameIndex = 0;
    int32_t enableSunGodRays = 0;
    int32_t hasSceneDepth = 0;
    int32_t useTerrainVolumeShadow = 0;
    int32_t spotLightCount = 0;
    int32_t useSpotShadows = 0;
    int32_t _pad0 = 0;
    int32_t _pad1 = 0;
    int32_t _pad2 = 0;
};
static_assert(sizeof(GodRaysPassUBO) == 960, "GodRaysPassUBO std140 check");

struct alignas(16) VolumetricCloudUBO {
    glm::mat4 model{ 1.0f };
    glm::mat4 inverseModel{ 1.0f };
    glm::mat4 view{ 1.0f };
    glm::mat4 projection{ 1.0f };
    glm::mat4 invProjection{ 1.0f };
    glm::mat4 invView{ 1.0f };
    glm::vec4 viewportRect{ 0.0f };
    glm::vec4 stratusProfile{ 0.0f };
    glm::vec4 stratocumulusProfile{ 0.0f };
    glm::vec4 cumulusProfile{ 0.0f };
    glm::vec3 cameraPos{ 0.0f };
    float exposure = 1.0f;
    glm::vec3 lightDirection{ 0.0f, 1.0f, 0.0f };
    float gamma = 2.2f;
    glm::vec3 lightColor{ 1.0f };
    float lightIntensity = 1.0f;
    glm::vec3 windDirection{ 0.0f, 0.0f, 1.0f };
    float groundIntersectionAngle = 0.0f;
    glm::vec3 skyIblScale{ 0.0f };
    float densityScale = 0.45f;
    float extinction = 0.1f;
    float cloudOpacity = 1.0f;
    float cloudTopOffset = 0.0f;
    float anvilBias = 0.0f;
    float cloudCoverageBlend = 0.5f;
    float coverageBlendAmplitude = 0.2f;
    float coverageBlendSpeed = 1.0f;
    float lowFreqNoiseScale = 2000.0f;
    float highFreqNoiseScale = 2000.0f;
    float erosionStrength = 0.2f;
    float cloudMapScale = 10000.0f;
    float windSpeed = 40.0f;
    float noiseSpeed = 20.0f;
    float time = 0.0f;
    float rayJitterStrength = 1.0f;
    float transmittanceCutoff = 0.01f;
    float phaseG = 0.7f;
    float silverIntensity = 2.0f;
    float silverSpread = 0.7f;
    float multiScatterAttenuation = 0.5f;
    float multiScatterExtinction = 0.5f;
    float multiScatterEccentricity = 0.5f;
    float heightExponentTop = 1.5f;
    float lightingDensityLodScale = 1.0f;
    float aerialPerspectiveMaxDistance = 40000.0f;
    float aerialPerspectiveDistanceScale = 6.0f;
    float skyIblSlice0 = 0.0f;
    float skyIblSlice1 = 0.0f;
    float skyIblBlend = 0.0f;
    int32_t primarySteps = 48;
    int32_t lightSteps = 6;
    int32_t frameIndex = 0;
    int32_t multiScatterOctaves = 3;
    int32_t aerialPerspectiveSliceCount = 32;
    int32_t outputLinear = 1;
    int32_t animateCoverageBlend = 0;
    int32_t useLowFreqNoise = 1;
    int32_t useHighFreqNoise = 1;
    int32_t useHeightProfile = 1;
    int32_t useBaseReduction = 1;
    int32_t useVerticalProbability = 0;
    int32_t useAerialPerspective = 0;
    int32_t useSkyIBL = 0;
    int32_t hasSceneDepth = 0;
};
static_assert(sizeof(VolumetricCloudUBO) == 704, "VolumetricCloudUBO std140 check");

struct alignas(16) CloudCompositePushData {
    glm::vec2 halfSize{ 1.0f, 1.0f };
    glm::vec2 halfTexelSize{ 1.0f, 1.0f };
};
static_assert(sizeof(CloudCompositePushData) == 16 && sizeof(CloudCompositePushData) <= 128, "CloudCompositePushData check");

} // namespace

VolumetricCloud::~VolumetricCloud() {
    Unload();
}

void VolumetricCloud::EnsureShadersAndBuffers() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_cloudShader) {
        m_cloudShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("volumetric_cloud/volumetric_cloud", "VolumetricCloud_Main")
        );
    }
    if (!m_cloudCompositeShader) {
        m_cloudCompositeShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("volumetric_cloud/cloud_composite", "VolumetricCloud_Composite")
        );
    }
    if (!m_cloudShadowShader) {
        m_cloudShadowShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("volumetric_cloud/cloud_shadow", "VolumetricCloud_ShadowCSM")
        );
    }
    if (!m_godRaysShader) {
        m_godRaysShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("volumetric_cloud/cloud_god_rays", "VolumetricCloud_GodRays")
        );
    }
    if (!m_godRaysCompositeShader) {
        m_godRaysCompositeShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("volumetric_cloud/cloud_god_rays_composite", "VolumetricCloud_GodRaysComposite")
        );
    }

    auto ensureUbo = [&](rhi::BufferHandle& handle, std::size_t bytes, const char* name) {
        if (!handle) {
            rhi::BufferDesc desc{};
            desc.size = bytes;
            desc.usage = rhi::BufferUsage::Uniform;
            desc.memoryUsage = rhi::MemoryUsage::HostVisible;
            desc.debugName = name;
            handle = device.CreateBuffer(desc);
        }
    };
    ensureUbo(m_cloudUbo, sizeof(VolumetricCloudUBO), "VolumetricCloud_MainUBO");
    ensureUbo(m_cloudShadowUbo, sizeof(CloudShadowPassUBO), "VolumetricCloud_ShadowUBO");
    ensureUbo(m_godRaysUbo, sizeof(GodRaysPassUBO), "VolumetricCloud_GodRaysUBO");

    if (!m_dummyDepth2D) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::D24_UNORM;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::DepthStencilAttachment;
        desc.debugName = "VolumetricCloud_DummyDepth2D";
        m_dummyDepth2D = device.CreateTexture(desc);
    }
    if (!m_dummyTerrainShadow2D) {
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
        desc.debugName = "VolumetricCloud_DummyTerrainShadow2D";
        m_dummyTerrainShadow2D = device.CreateTexture(desc);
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
        desc.debugName = "VolumetricCloud_DummyCloudCSM";
        m_dummyCloudShadowArray = device.CreateTexture(desc);
    }
    if (!m_dummySpotShadowArray) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2DArray;
        desc.format = rhi::Format::D32F;
        desc.width = 1;
        desc.height = 1;
        desc.depthOrLayers = 3;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::DepthStencilAttachment;
        desc.debugName = "VolumetricCloud_DummySpotShadow";
        m_dummySpotShadowArray = device.CreateTexture(desc);
    }
    if (!m_dummySkyCubeArray) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::TexCubeArray;
        desc.format = rhi::Format::RGB16F;
        desc.width = 1;
        desc.height = 1;
        desc.depthOrLayers = 6;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled;
        desc.debugName = "VolumetricCloud_DummySkyCubeArray";
        m_dummySkyCubeArray = device.CreateTexture(desc);
    }
}

void VolumetricCloud::updateVolumeTransform(const glm::vec3& scale,
                                            const glm::vec3& translation) {
    cloudVolume->GetTransform().SetScale(scale);
    cloudVolume->GetTransform().SetPosition(translation);
}

void VolumetricCloud::Load(Window&, Scene& scene) {
    EnsureShadersAndBuffers();

    cloudVolume = &scene.AddGameObject("cloudVolume", &cubeModel);
    scene.SetSelected(cloudVolume->GetID());

    cloudVolume->Translate(parameters.cloudMapVolumeTranslation);
    cloudVolume->Scale(parameters.cloudMapVolumeScale);

    loaded = true;
    loaded &= Texture::Load3DRHI(
        m_lowFreqNoiseTex, 128,
        "assets/textures/nubis2017_lowFrexqTex_128x128/nubis2017.%03d.tga",
        "Cloud_LowFreqNoise3D"
    );
    loaded &= Texture::Load3DRHI(
        m_highFreqNoiseTex, 32,
        "assets/textures/nubis2017_highFrexqTex_32x32/nubis-2017-high-freq.%03d.tga",
        "Cloud_HighFreqNoise3D"
    );
    loaded &= Texture::Load2DRHI(m_heightTex, "assets/textures/cloud_height.tga", rhi::AddressMode::Repeat, "Cloud_HeightLUT");
    loaded &= Texture::Load2DRHI(m_cloudMapTex, "assets/textures/cloud_map.png", rhi::AddressMode::MirroredRepeat, "Cloud_WeatherMap");
}

void VolumetricCloud::ImportPersistentResources(rg::RenderGraph& graph) {
    m_rgLowFreqNoise = {};
    m_rgCloudMap = {};
    m_rgHeightLUT = {};
    if (!loaded) return;

    rg::RGTextureDesc noise128{};
    noise128.type = rhi::TextureType::Tex3D;
    noise128.format = rhi::Format::RGBA8_UNORM;
    noise128.width = 128;
    noise128.height = 128;
    noise128.depthOrLayers = 128;
    m_rgLowFreqNoise = graph.ImportTexture("Cloud_LowFreqNoise3D", m_lowFreqNoiseTex, noise128);

    rg::RGTextureDesc noise32 = noise128;
    noise32.width = 32;
    noise32.height = 32;
    noise32.depthOrLayers = 32;
    graph.ImportTexture("Cloud_HighFreqNoise3D", m_highFreqNoiseTex, noise32);

    rg::RGTextureDesc map2d{};
    map2d.type = rhi::TextureType::Tex2D;
    map2d.format = rhi::Format::RGBA8_UNORM;
    map2d.width = 512;
    map2d.height = 512;
    m_rgCloudMap = graph.ImportTexture("Cloud_WeatherMap", m_cloudMapTex, map2d);
    m_rgHeightLUT = graph.ImportTexture("Cloud_HeightLUT", m_heightTex, map2d);
}

rg::RGTextureHandle VolumetricCloud::AddShadowMapPasses(
    rg::RenderGraph& graph,
    Camera& camera,
    const SunLight& sunLight,
    bool& outCloudShadowActive
) {
    outCloudShadowActive = false;
    if (!loaded || !cloudVolume) return {};
    EnsureShadersAndBuffers();

    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);

    outCloudShadowActive = parameters.castCloudShadow && sunDir.y > 0.03f;

    const glm::vec3 shadowCenter(camera.GetPosition().x, parameters.cloudMapVolumeTranslation.y, camera.GetPosition().z);
    const glm::vec3 shadowUp = glm::abs(sunDir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const float cascadeExtents[2] = { 3500.0f, 16000.0f };
    const float lightDistance = 20000.0f;
    const float nearPlane = 100.0f;
    const float farPlane = 45000.0f;

    const glm::mat4 shadowView = glm::lookAt(shadowCenter + sunDir * lightDistance, shadowCenter, shadowUp);
    cloudShadowDepthRange = farPlane - nearPlane;
    for (int cascade = 0; cascade < 2; ++cascade) {
        const float extent = cascadeExtents[cascade];
        const glm::mat4 shadowProj = glm::ortho(-extent, extent, -extent, extent, nearPlane, farPlane);
        cloudShadowViewProjections[cascade] = shadowProj * shadowView;
    }

    rg::RGTextureDesc shadowDesc{};
    shadowDesc.type = rhi::TextureType::Tex2DArray;
    shadowDesc.format = rhi::Format::RGB16F;
    shadowDesc.width = static_cast<uint32_t>(cloudShadowSize);
    shadowDesc.height = static_cast<uint32_t>(cloudShadowSize);
    shadowDesc.depthOrLayers = 2;
    shadowDesc.mipLevels = 1;
    shadowDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    shadowDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    shadowDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    shadowDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    shadowDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle cloudShadowCSM = graph.CreateTexture("CloudCSM", shadowDesc);

    for (uint32_t cascade = 0; cascade < 2; ++cascade) {
        const glm::mat4 invCascadeVP = glm::inverse(cloudShadowViewProjections[cascade]);
        const std::string passName = "VolumetricCloud/ShadowCSM" + std::to_string(cascade);

        graph.AddPass(
            passName.c_str(),
            [&](rg::RenderGraphBuilder& builder) {
                if (m_rgLowFreqNoise.IsValid()) builder.Read(m_rgLowFreqNoise);
                if (m_rgCloudMap.IsValid()) builder.Read(m_rgCloudMap);
                if (m_rgHeightLUT.IsValid()) builder.Read(m_rgHeightLUT);
                builder.SetColorTarget(cloudShadowCSM, rhi::LoadOp::DontCare, {}, 0, cascade, true);
            },
            [this, cascade, invCascadeVP](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                if (cascade == 0) {
                    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
                    CloudShadowPassUBO ubo{};
                    ubo.model = model;
                    ubo.inverseModel = glm::inverse(model);
                    ubo.stratusProfile = parameters.stratusProfile;
                    ubo.stratocumulusProfile = parameters.stratocumulusProfile;
                    ubo.cumulusProfile = parameters.cumulusProfile;
                    ubo.windDirection = parameters.windDirection;
                    ubo.densityScale = parameters.densityScale;
                    ubo.extinction = parameters.extinction;
                    ubo.cloudOpacity = parameters.cloudOpacity;
                    ubo.cloudTopOffset = parameters.cloudTopOffset;
                    ubo.anvilBias = parameters.anvilBias;
                    ubo.cloudCoverageBlend = parameters.cloudCoverageBlend;
                    ubo.coverageBlendAmplitude = parameters.coverageBlendAmplitude;
                    ubo.coverageBlendSpeed = parameters.coverageBlendSpeed;
                    ubo.lowFreqNoiseScale = parameters.lowFreqNoiseScale;
                    ubo.cloudMapScale = parameters.cloudMapScale;
                    ubo.windSpeed = parameters.windSpeed;
                    ubo.noiseSpeed = parameters.noiseSpeed;
                    ubo.time = Time::Now();
                    ubo.animateCoverageBlend = parameters.animateCoverageBlend ? 1 : 0;
                    ubo.useLowFreqNoise = parameters.useLowFreqNoise ? 1 : 0;
                    ubo.useHeightProfile = parameters.useHeightProfile ? 1 : 0;
                    ubo.useBaseReduction = parameters.useBaseReduction ? 1 : 0;
                    rhi::GetDevice().UpdateBuffer(m_cloudShadowUbo, 0, sizeof(ubo), &ubo);
                }

                const CloudShadowPushData push{ invCascadeVP };
                cmd.BindShader(m_cloudShadowShader);
                cmd.BindUniformBuffer(1, m_cloudShadowUbo, 0, sizeof(CloudShadowPassUBO));
                cmd.PushConstants(rhi::ShaderStage::Fragment, &push, sizeof(push));

                cmd.BindTexture(ShaderBindings::CloudPass::kLowFreqNoise3D, m_lowFreqNoiseTex);
                cmd.BindTexture(ShaderBindings::CloudPass::kWeatherMap2D, m_cloudMapTex);
                cmd.BindTexture(ShaderBindings::CloudPass::kHeightLUT2D, m_heightTex);

                cmd.Draw(3);
            }
        );
    }

    return cloudShadowCSM;
}

void VolumetricCloud::AddGodRayPasses(
    rg::RenderGraph& graph,
    Camera& camera,
    const SunLight& sunLight,
    rg::RGTextureHandle sceneColorHdr,
    rg::RGTextureHandle sceneDepth,
    rg::RGTextureHandle cloudShadow,
    bool cloudShadowActive,
    rg::RGTextureHandle terrainShadow,
    const glm::mat4& terrainShadowViewProjection,
    const std::vector<PointLight>& spotLights,
    rg::RGTextureHandle spotShadow,
    const glm::mat4* spotShadowMatrices,
    uint32_t fullWidth,
    uint32_t fullHeight
) {
    if (!loaded || !sceneColorHdr.IsValid() || fullWidth == 0 || fullHeight == 0) return;
    EnsureShadersAndBuffers();

    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const bool enableSunRays = sunDir.y > 0.03f && cloudShadowActive && cloudShadow.IsValid() && parameters.godRayDensity > 0.0f;

    int activeBeamCount = 0;
    for (const PointLight& pl : spotLights) {
        if (pl.enabled && pl.intensity > 0.0f && pl.beamStrength > 0.0f && activeBeamCount < 3) {
            ++activeBeamCount;
        }
    }

    const uint32_t halfW = std::max(fullWidth / 2u, 1u);
    const uint32_t halfH = std::max(fullHeight / 2u, 1u);

    rg::RGTextureDesc godRayDesc{};
    godRayDesc.type = rhi::TextureType::Tex2D;
    godRayDesc.format = rhi::Format::RGBA16F;
    godRayDesc.width = halfW;
    godRayDesc.height = halfH;
    godRayDesc.mipLevels = 1;
    godRayDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    godRayDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    godRayDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    godRayDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    godRayDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle godRaysHalf = graph.CreateTexture("GodRaysHalf", godRayDesc);

    const glm::mat4 invProj = glm::inverse(camera.GetProjection());
    const glm::mat4 invView = glm::inverse(camera.GetView());
    const glm::vec3 camPos = camera.GetPosition();
    const SunLight* sunLightPtr = &sunLight;
    const std::vector<PointLight> capturedSpots = spotLights;
    glm::mat4 capturedSpotMats[3] = { glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    if (spotShadowMatrices) {
        for (int i = 0; i < 3; ++i) capturedSpotMats[i] = spotShadowMatrices[i];
    }
    const bool hasSpotMats = (spotShadowMatrices != nullptr);

    int activeSpotCount = 0;
    for (const PointLight& pl : spotLights) {
        if (pl.enabled && pl.intensity > 0.0f && activeSpotCount < 3) ++activeSpotCount;
    }
    const bool useSpotShadowTex = activeSpotCount > 0 && spotShadow.IsValid() && hasSpotMats;

    // 1) Half-res 3D volumetric god ray integration (auto-culled when GodRaysComposite is omitted!)
    graph.AddPass(
        "VolumetricCloud/GodRaysHalf",
        [&](rg::RenderGraphBuilder& builder) {
            if (sceneDepth.IsValid()) builder.Read(sceneDepth);
            if (enableSunRays && cloudShadow.IsValid()) builder.Read(cloudShadow);
            if (enableSunRays && terrainShadow.IsValid()) builder.Read(terrainShadow);
            if (useSpotShadowTex) builder.Read(spotShadow);
            builder.SetColorTarget(godRaysHalf, rhi::LoadOp::DontCare);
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

            const rhi::TextureHandle depthRhi = sceneDepth.IsValid() ? ctx.GetTexture(sceneDepth) : rhi::TextureHandle{};
            const rhi::TextureHandle cloudRhi = (enableSunRays && cloudShadow.IsValid()) ? ctx.GetTexture(cloudShadow) : rhi::TextureHandle{};
            const rhi::TextureHandle terrainRhi = (enableSunRays && terrainShadow.IsValid()) ? ctx.GetTexture(terrainShadow) : rhi::TextureHandle{};
            const rhi::TextureHandle spotRhi = useSpotShadowTex ? ctx.GetTexture(spotShadow) : rhi::TextureHandle{};

            GodRaysPassUBO ubo{};
            ubo.invProjection = invProj;
            ubo.invView = invView;
            ubo.terrainShadowViewProjection = terrainShadowViewProjection;
            ubo.cloudShadow.viewProjections[0] = cloudShadowViewProjections[0];
            ubo.cloudShadow.viewProjections[1] = cloudShadowViewProjections[1];
            ubo.cloudShadow.depthRange = cloudShadowDepthRange;
            ubo.cloudShadow.strength = parameters.cloudShadowStrength;
            ubo.cloudShadow.enabled = enableSunRays ? 1 : 0;

            int spotIdx = 0;
            for (const PointLight& pl : capturedSpots) {
                if (!pl.enabled || pl.intensity <= 0.0f || spotIdx >= 3) continue;
                const float tanX = glm::tan(glm::radians(glm::clamp(pl.barnAngleX, 1.0f, 85.0f)));
                const float tanY = glm::tan(glm::radians(glm::clamp(pl.barnAngleY, 1.0f, 85.0f)));
                GodRaysSpotGPU& dst = ubo.spots[spotIdx];
                dst.shadowViewProjection = hasSpotMats ? capturedSpotMats[spotIdx] : glm::mat4(1.0f);
                dst.positionAndRange = glm::vec4(pl.position, pl.range);
                dst.rightAndIntensity = glm::vec4(glm::normalize(pl.right), pl.intensity * 250.0f);
                dst.upAndBeamStrength = glm::vec4(glm::normalize(pl.up), pl.beamStrength);
                dst.directionAndPad = glm::vec4(glm::normalize(pl.direction), 0.0f);
                dst.barnTanAndPad = glm::vec4(tanX, tanY, glm::clamp(pl.barnSoftness, 0.01f, 0.95f), 0.0f);
                dst.sizeAndPad = glm::vec4(pl.width, pl.height, 0.0f, 0.0f);
                dst.colorAndPad = glm::vec4(pl.color, 0.0f);
                ++spotIdx;
            }

            ubo.cameraPos = camPos;
            ubo.lightIntensity = sunLightPtr->GetActiveIntensity();
            ubo.lightDirection = sunDir;
            ubo.godRayDensity = parameters.godRayDensity;
            ubo.lightColor = sunLightPtr->GetActiveColor();
            ubo.godRayAnisotropy = parameters.godRayAnisotropy;
            ubo.godRayMaxDistance = parameters.godRayMaxDistance;
            ubo.godRayHeightFalloff = parameters.godRayHeightFalloff;
            ubo.cloudBottomY = parameters.cloudMapVolumeTranslation.y - parameters.cloudMapVolumeScale.y * 0.5f;
            ubo.frameIndex = godRayFrameIndex++;
            ubo.enableSunGodRays = enableSunRays ? 1 : 0;
            ubo.hasSceneDepth = depthRhi.IsValid() ? 1 : 0;
            ubo.useTerrainVolumeShadow = (enableSunRays && terrainRhi.IsValid()) ? 1 : 0;
            ubo.spotLightCount = spotIdx;
            ubo.useSpotShadows = (spotIdx > 0 && spotRhi.IsValid() && hasSpotMats) ? 1 : 0;

            rhi::GetDevice().UpdateBuffer(m_godRaysUbo, 0, sizeof(ubo), &ubo);
            cmd.BindShader(m_godRaysShader);
            cmd.BindUniformBuffer(1, m_godRaysUbo, 0, sizeof(ubo));

            cmd.BindTexture(ShaderBindings::GodRaysPass::kSceneDepth, depthRhi.IsValid() ? depthRhi : m_dummyDepth2D);
            cmd.BindTexture(ShaderBindings::GodRaysPass::kCloudShadowCSM, cloudRhi.IsValid() ? cloudRhi : m_dummyCloudShadowArray);
            cmd.BindTexture(ShaderBindings::GodRaysPass::kTerrainShadow, terrainRhi.IsValid() ? terrainRhi : m_dummyTerrainShadow2D);
            cmd.BindTexture(ShaderBindings::GodRaysPass::kSpotShadowArray, spotRhi.IsValid() ? spotRhi : m_dummySpotShadowArray);

            cmd.Draw(3);
        }
    );

    // 2) Composite onto SceneColorHDR only when GodRays is enabled and at least one ray source is active
    if (parameters.enableGodRays && (enableSunRays || activeBeamCount > 0)) {
        graph.AddPass(
            "VolumetricCloud/GodRaysComposite",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(godRaysHalf);
                builder.SetColorTarget(sceneColorHdr, rhi::LoadOp::Load);
            },
            [this, godRaysHalf](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::SrcAlpha, rhi::BlendFactor::One, rhi::BlendFactor::SrcAlpha });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                cmd.BindShader(m_godRaysCompositeShader);
                cmd.BindTexture(ShaderBindings::GodRaysPass::kCompositeHalfInput, ctx.GetTexture(godRaysHalf));
                cmd.Draw(3);
            }
        );
    }
}

void VolumetricCloud::AddCloudPasses(
    rg::RenderGraph& graph,
    Camera& camera,
    const SunLight& sunLight,
    const SkyAtmosphere& atmosphere,
    const IBL& ibl,
    rg::RGTextureHandle sceneColorHdr,
    rg::RGTextureHandle sceneDepth,
    rg::RGTextureHandle aerialPerspective,
    bool useAerialPerspective,
    uint32_t fullWidth,
    uint32_t fullHeight
) {
    if (!loaded || !cloudVolume || !sceneColorHdr.IsValid() || fullWidth == 0 || fullHeight == 0) return;
    EnsureShadersAndBuffers();

    const uint32_t halfW = std::max(fullWidth / 2u, 1u);
    const uint32_t halfH = std::max(fullHeight / 2u, 1u);

    rg::RGTextureDesc cloudHalfDesc{};
    cloudHalfDesc.type = rhi::TextureType::Tex2D;
    cloudHalfDesc.format = rhi::Format::RGBA16F;
    cloudHalfDesc.width = halfW;
    cloudHalfDesc.height = halfH;
    cloudHalfDesc.mipLevels = 1;
    cloudHalfDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    cloudHalfDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    cloudHalfDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    cloudHalfDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    cloudHalfDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle rgCloudHalf = graph.CreateTexture("VolumetricCloudHalf", cloudHalfDesc);
    const bool wantAerial = useAerialPerspective && atmosphere.parameters.useAerialPerspective && aerialPerspective.IsValid();

    graph.AddPass(
        "VolumetricCloud/RayMarchHalf",
        [&](rg::RenderGraphBuilder& builder) {
            if (sceneDepth.IsValid()) builder.Read(sceneDepth);
            if (wantAerial) builder.Read(aerialPerspective);
            builder.SetColorTarget(rgCloudHalf, rhi::LoadOp::Clear, { 0.0f, 0.0f, 0.0f, 0.0f });
        },
        [this, &camera, &sunLight, &atmosphere, &ibl, sceneDepth, aerialPerspective, wantAerial](const rg::RenderGraphContext& ctx) {
            const rhi::TextureHandle depthRhi = sceneDepth.IsValid() ? ctx.GetTexture(sceneDepth) : rhi::TextureHandle{};
            const rhi::TextureHandle aerialRhi = wantAerial ? ctx.GetTexture(aerialPerspective) : rhi::TextureHandle{};
            RecordCloudDraw(camera, sunLight, atmosphere, ibl, aerialRhi, wantAerial, true, depthRhi, /*disableBlending=*/true);
        }
    );

    if (parameters.cloudOpacity > 0.001f) {
        const CloudCompositePushData push{
            glm::vec2(static_cast<float>(halfW), static_cast<float>(halfH)),
            glm::vec2(1.0f / static_cast<float>(halfW), 1.0f / static_cast<float>(halfH))
        };

        graph.AddPass(
            "VolumetricCloud/CloudComposite",
            [&](rg::RenderGraphBuilder& builder) {
                builder.Read(rgCloudHalf);
                if (sceneDepth.IsValid()) builder.Read(sceneDepth);
                builder.SetColorTarget(sceneColorHdr, rhi::LoadOp::Load);
            },
            [this, rgCloudHalf, sceneDepth, push](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                cmd.SetColorWriteMask({ true, true, true, true });
                cmd.SetScissor(false);
                cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
                cmd.BindVertexBuffer(0, {});

                const rhi::TextureHandle depthRhi = sceneDepth.IsValid() ? ctx.GetTexture(sceneDepth) : m_dummyDepth2D;
                cmd.BindShader(m_cloudCompositeShader);
                cmd.PushConstants(rhi::ShaderStage::Fragment, &push, sizeof(push));
                cmd.BindTexture(ShaderBindings::CloudPass::kCompositeCloudHalf, ctx.GetTexture(rgCloudHalf));
                cmd.BindTexture(ShaderBindings::CloudPass::kCompositeSceneDepth, depthRhi.IsValid() ? depthRhi : m_dummyDepth2D);
                cmd.Draw(3);
            }
        );
    }
}

void VolumetricCloud::RecordCloudDraw(
    Camera& camera,
    const SunLight& sunLight,
    const SkyAtmosphere& atmosphere,
    const IBL& ibl,
    rhi::TextureHandle aerialPerspectiveTex,
    bool useAerialPerspective,
    bool outputLinear,
    rhi::TextureHandle sceneDepthTex,
    bool disableBlending
) {
    if (!loaded || !cloudVolume) return;
    EnsureShadersAndBuffers();

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "VolumetricCloud/Cube");

    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    const glm::mat4 inverseModel = glm::inverse(model);
    const rhi::ViewportState vp = cmd.GetViewport();

    const bool moonDominant = sunLight.IsMoonDominant();
    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 activeTint = moonDominant ? sunLight.moonBaseColor : sunLight.baseColor;
    const glm::vec3 lightDirection = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);

    const float cloudAltitude = glm::max(atmosphere.parameters.cameraHeight + parameters.cloudMapVolumeTranslation.y, 0.0f);
    const float cloudGroundIntersectionAngle = SunLight::ComputeGroundIntersectionAngle(cloudAltitude, atmosphere.parameters.planetRadius);
    if (const LUT* transmittanceLUT = atmosphere.GetTransmittanceLUT()) {
        if (lightDirection != cachedSunDirection ||
            activeTint != cachedSunBaseColor ||
            cloudAltitude != cachedCloudAltitude ||
            atmosphere.parameters.planetRadius != cachedPlanetRadius ||
            atmosphere.parameters.atmosphereRadius != cachedAtmosphereRadius) {
            cachedCloudSunColor = sunLight.SampleColorForDirection(
                *transmittanceLUT,
                lightDirection,
                activeTint,
                cloudAltitude,
                atmosphere.parameters.planetRadius,
                atmosphere.parameters.atmosphereRadius
            );
            cachedSunDirection = lightDirection;
            cachedSunBaseColor = activeTint;
            cachedCloudAltitude = cloudAltitude;
            cachedPlanetRadius = atmosphere.parameters.planetRadius;
            cachedAtmosphereRadius = atmosphere.parameters.atmosphereRadius;
        }
    } else {
        cachedCloudSunColor = sunLight.GetActiveColor();
    }

    const bool applyAerialPerspective = useAerialPerspective && atmosphere.parameters.useAerialPerspective && aerialPerspectiveTex.IsValid();
    const bool hasSkyIBL = ibl.skyIrradianceArray.IsValid();
    const float activeLat = sunLight.GetActiveLatitude();
    const float skySlice = IBL::LatitudeToSlice(activeLat);
    const float skySlice0 = glm::floor(skySlice);
    const float skySlice1 = glm::min(skySlice0 + 1.0f, static_cast<float>(IBL::SKY_IBL_SLICES - 1));
    const float skySliceBlend = skySlice - skySlice0;
    const float activeHorizonFade = glm::smoothstep(-6.0f, -2.0f, activeLat);
    const glm::vec3 cloudSkyIblScale = activeTint * (sunLight.GetActiveIntensity() * 0.1f * activeHorizonFade);

    VolumetricCloudUBO ubo{};
    ubo.model = model;
    ubo.inverseModel = inverseModel;
    ubo.view = camera.GetView();
    ubo.projection = camera.GetProjection();
    ubo.invProjection = glm::inverse(camera.GetProjection());
    ubo.invView = glm::inverse(camera.GetView());
    ubo.viewportRect = glm::vec4(vp.x, vp.y, vp.width, vp.height);
    ubo.stratusProfile = parameters.stratusProfile;
    ubo.stratocumulusProfile = parameters.stratocumulusProfile;
    ubo.cumulusProfile = parameters.cumulusProfile;
    ubo.cameraPos = camera.GetPosition();
    ubo.exposure = atmosphere.parameters.exposure;
    ubo.lightDirection = lightDirection;
    ubo.gamma = atmosphere.parameters.gamma;
    ubo.lightColor = cachedCloudSunColor;
    ubo.lightIntensity = sunLight.GetActiveIntensity() * parameters.sunLightMultiplier;
    ubo.windDirection = parameters.windDirection;
    ubo.groundIntersectionAngle = cloudGroundIntersectionAngle;
    ubo.skyIblScale = cloudSkyIblScale;
    ubo.densityScale = parameters.densityScale;
    ubo.extinction = parameters.extinction;
    ubo.cloudOpacity = parameters.cloudOpacity;
    ubo.cloudTopOffset = parameters.cloudTopOffset;
    ubo.anvilBias = parameters.anvilBias;
    ubo.cloudCoverageBlend = parameters.cloudCoverageBlend;
    ubo.coverageBlendAmplitude = parameters.coverageBlendAmplitude;
    ubo.coverageBlendSpeed = parameters.coverageBlendSpeed;
    ubo.lowFreqNoiseScale = parameters.lowFreqNoiseScale;
    ubo.highFreqNoiseScale = parameters.highFreqNoiseScale;
    ubo.erosionStrength = parameters.erosionStrength;
    ubo.cloudMapScale = parameters.cloudMapScale;
    ubo.windSpeed = parameters.windSpeed;
    ubo.noiseSpeed = parameters.noiseSpeed;
    ubo.time = Time::Now();
    ubo.rayJitterStrength = parameters.rayJitterStrength;
    ubo.transmittanceCutoff = parameters.transmittanceCutoff;
    ubo.phaseG = parameters.phaseG;
    ubo.silverIntensity = parameters.silverIntensity;
    ubo.silverSpread = parameters.silverSpread;
    ubo.multiScatterAttenuation = parameters.multiScatterAttenuation;
    ubo.multiScatterExtinction = parameters.multiScatterExtinction;
    ubo.multiScatterEccentricity = parameters.multiScatterEccentricity;
    ubo.heightExponentTop = parameters.heightExponentTop;
    ubo.lightingDensityLodScale = parameters.lightingDensityLodScale;
    ubo.aerialPerspectiveMaxDistance = atmosphere.parameters.aerialPerspectiveMaxDistance;
    ubo.aerialPerspectiveDistanceScale = parameters.aerialPerspectiveDistanceScale;
    ubo.skyIblSlice0 = skySlice0;
    ubo.skyIblSlice1 = skySlice1;
    ubo.skyIblBlend = skySliceBlend;
    ubo.primarySteps = parameters.primarySteps;
    ubo.lightSteps = parameters.lightSteps;
    ubo.frameIndex = cloudFrameIndex++;
    ubo.multiScatterOctaves = parameters.multiScatterOctaves;
    ubo.aerialPerspectiveSliceCount = glm::max(atmosphere.parameters.aerialPerspectiveSize, 1);
    ubo.outputLinear = outputLinear ? 1 : 0;
    ubo.animateCoverageBlend = parameters.animateCoverageBlend ? 1 : 0;
    ubo.useLowFreqNoise = parameters.useLowFreqNoise ? 1 : 0;
    ubo.useHighFreqNoise = parameters.useHighFreqNoise ? 1 : 0;
    ubo.useHeightProfile = parameters.useHeightProfile ? 1 : 0;
    ubo.useBaseReduction = parameters.useBaseReduction ? 1 : 0;
    ubo.useVerticalProbability = parameters.useVerticalProbability ? 1 : 0;
    ubo.useAerialPerspective = applyAerialPerspective ? 1 : 0;
    ubo.useSkyIBL = hasSkyIBL ? 1 : 0;
    ubo.hasSceneDepth = sceneDepthTex.IsValid() ? 1 : 0;

    rhi::GetDevice().UpdateBuffer(m_cloudUbo, 0, sizeof(ubo), &ubo);
    cmd.BindShader(m_cloudShader);
    cmd.BindUniformBuffer(1, m_cloudUbo, 0, sizeof(ubo));

    cmd.BindTexture(ShaderBindings::CloudPass::kLowFreqNoise3D, m_lowFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kHighFreqNoise3D, m_highFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kWeatherMap2D, m_cloudMapTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kHeightLUT2D, m_heightTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kAerialPerspective3D, applyAerialPerspective ? aerialPerspectiveTex : m_highFreqNoiseTex);
    if (hasSkyIBL) {
        ibl.BindSkyIrradianceArray(ShaderBindings::CloudPass::kSkyIrradianceArray);
    } else {
        cmd.BindTexture(ShaderBindings::CloudPass::kSkyIrradianceArray, m_dummySkyCubeArray);
    }
    cmd.BindTexture(ShaderBindings::CloudPass::kSceneDepth, sceneDepthTex.IsValid() ? sceneDepthTex : m_dummyDepth2D);

    const glm::vec3 localCameraPos = glm::vec3(
        inverseModel * glm::vec4(camera.GetPosition(), 1.0f)
    );
    constexpr float epsilon = 0.0001f;
    const bool cameraInsideVolume =
        localCameraPos.x >= -0.5f - epsilon && localCameraPos.x <= 0.5f + epsilon &&
        localCameraPos.y >= -0.5f - epsilon && localCameraPos.y <= 0.5f + epsilon &&
        localCameraPos.z >= -0.5f - epsilon && localCameraPos.z <= 0.5f + epsilon;

    cmd.SetDepthState({ !disableBlending, false, rhi::CompareOp::LessEqual, /*depthClampEnable=*/true });
    cmd.SetRasterState({ cameraInsideVolume ? rhi::CullMode::Front : rhi::CullMode::Back, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    if (disableBlending) {
        cmd.SetBlendState({ false });
    } else {
        cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha });
    }

    cubeModel.DrawGeometry();
}

void VolumetricCloud::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_cloudShader) device.DestroyShader(m_cloudShader);
        if (m_cloudCompositeShader) device.DestroyShader(m_cloudCompositeShader);
        if (m_cloudShadowShader) device.DestroyShader(m_cloudShadowShader);
        if (m_godRaysShader) device.DestroyShader(m_godRaysShader);
        if (m_godRaysCompositeShader) device.DestroyShader(m_godRaysCompositeShader);

        if (m_cloudUbo) device.DestroyBuffer(m_cloudUbo);
        if (m_cloudShadowUbo) device.DestroyBuffer(m_cloudShadowUbo);
        if (m_godRaysUbo) device.DestroyBuffer(m_godRaysUbo);

        if (m_dummyDepth2D) device.DestroyTexture(m_dummyDepth2D);
        if (m_dummyTerrainShadow2D) device.DestroyTexture(m_dummyTerrainShadow2D);
        if (m_dummyCloudShadowArray) device.DestroyTexture(m_dummyCloudShadowArray);
        if (m_dummySpotShadowArray) device.DestroyTexture(m_dummySpotShadowArray);
        if (m_dummySkyCubeArray) device.DestroyTexture(m_dummySkyCubeArray);

        if (m_lowFreqNoiseTex) device.DestroyTexture(m_lowFreqNoiseTex);
        if (m_highFreqNoiseTex) device.DestroyTexture(m_highFreqNoiseTex);
        if (m_cloudMapTex) device.DestroyTexture(m_cloudMapTex);
        if (m_heightTex) device.DestroyTexture(m_heightTex);
    }

    m_cloudShader = {};
    m_cloudCompositeShader = {};
    m_cloudShadowShader = {};
    m_godRaysShader = {};
    m_godRaysCompositeShader = {};
    m_cloudUbo = {};
    m_cloudShadowUbo = {};
    m_godRaysUbo = {};
    m_dummyDepth2D = {};
    m_dummyTerrainShadow2D = {};
    m_dummyCloudShadowArray = {};
    m_dummySpotShadowArray = {};
    m_dummySkyCubeArray = {};

    m_lowFreqNoiseTex = {};
    m_highFreqNoiseTex = {};
    m_cloudMapTex = {};
    m_heightTex = {};
    m_rgLowFreqNoise = {};
    m_rgCloudMap = {};
    m_rgHeightLUT = {};
    cloudVolume = nullptr;
    loaded = false;
}

void VolumetricCloud::FillAnalyticShadowParams(const SunLight& sunLight, AnalyticCloudShadowParamsGPU& outParams) const {
    outParams = AnalyticCloudShadowParamsGPU{};
    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const bool active = loaded && cloudVolume != nullptr && parameters.castCloudShadow && parameters.cloudShadowStrength > 0.0f && sunDir.y > 0.03f;

    outParams.enabled = active ? 1 : 0;
    outParams.shadowStrength = parameters.cloudShadowStrength;
    outParams.groundShadowScale = parameters.cloudGroundShadowScale;
    outParams.groundShadowThreshold = parameters.cloudGroundShadowThreshold;
    outParams.groundShadowMin = parameters.cloudGroundShadowMin;
    if (!active) return;

    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    outParams.volumeInverseModel = glm::inverse(model);
    outParams.stratusProfile = parameters.stratusProfile;
    outParams.stratocumulusProfile = parameters.stratocumulusProfile;
    outParams.cumulusProfile = parameters.cumulusProfile;
    outParams.sunDir = sunDir;
    outParams.windDirection = parameters.windDirection;
    outParams.volumeCenterY = parameters.cloudMapVolumeTranslation.y;
    outParams.volumeHeight = parameters.cloudMapVolumeScale.y;
    outParams.effectiveExtinction = parameters.extinction * parameters.densityScale * glm::clamp(parameters.cloudOpacity, 0.0f, 1.0f);
    outParams.topOffset = parameters.cloudTopOffset;
    outParams.anvilBias = parameters.anvilBias;
    outParams.coverageBlend = parameters.cloudCoverageBlend;
    outParams.coverageBlendAmplitude = parameters.coverageBlendAmplitude;
    outParams.coverageBlendSpeed = parameters.coverageBlendSpeed;
    outParams.lowFreqNoiseScale = parameters.lowFreqNoiseScale;
    outParams.cloudMapScale = parameters.cloudMapScale;
    outParams.windSpeed = parameters.windSpeed;
    outParams.noiseSpeed = parameters.noiseSpeed;
    outParams.time = Time::Now();
    outParams.animateCoverageBlend = parameters.animateCoverageBlend ? 1 : 0;
    outParams.useLowFreqNoise = parameters.useLowFreqNoise ? 1 : 0;
    outParams.useHeightProfile = parameters.useHeightProfile ? 1 : 0;
    outParams.useBaseReduction = parameters.useBaseReduction ? 1 : 0;
}

void VolumetricCloud::BindAnalyticShadowTextures(rhi::RHICommandList& cmd) const {
    if (!loaded) return;
    cmd.BindTexture(ShaderBindings::MainPass::kCloudLowFreqNoise, m_lowFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::MainPass::kCloudWeatherMap, m_cloudMapTex);
    cmd.BindTexture(ShaderBindings::MainPass::kCloudHeightLUT, m_heightTex);
}

void VolumetricCloud::RenderEditor(Editor& editor) {
    editor.BeginVolumetricCloud(*this);
}
