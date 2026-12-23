#include "scene/Scene.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <glm/gtc/quaternion.hpp>

#include "components/SkyAtmosphere.h"
#include "components/Terrain.h"
#include "components/VolumetricCloud.h"
#include "core/Editor.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "renderer/Model.h"
#include "renderer/PostProcess.h"
#include "renderer/SceneUniforms.h"
#include "renderer/ShaderBindings.h"
#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/GameObject.h"
#include "utils/RenderProfiler.h"

Scene::Scene() = default;

Scene::~Scene() = default;

void Scene::Clear() {
    game_objects.clear();
    testObject = nullptr;
    testModel.reset();
    selected_id = 0;
    next_id = 1;
}

void Scene::Load(Window& window) {
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_shadowShader) {
        m_shadowShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("shadow/shadow", "Scene_Shadow")
        );
    }
    if (!m_pbrShader) {
        m_pbrShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("pbr/pbr_ibl_test", "Scene_PBR_Main")
        );
    }
    if (!m_depthPrepassShader) {
        m_depthPrepassShader = device.CreateShaderProgram(
            rhi::ShaderProgramDesc::FromSlang("gtao/depth_prepass", "Scene_DepthPrepass")
        );
    }

    auto ensureUbo = [&](rhi::BufferHandle& handle, std::size_t size, const char* debugName) {
        if (!handle) {
            rhi::BufferDesc desc{};
            desc.size = size;
            desc.usage = rhi::BufferUsage::Uniform;
            desc.memoryUsage = rhi::MemoryUsage::HostVisible;
            desc.debugName = debugName;
            handle = device.CreateBuffer(desc);
        }
    };
    ensureUbo(m_shadowPassUbo, sizeof(ShadowPassUBO), "Scene_ShadowPassUBO");
    ensureUbo(m_sceneFrameUbo, sizeof(SceneFrameUBO), "Scene_FrameUBO");
    ensureUbo(m_customMaterialUbo, sizeof(MeshMaterialUBO), "Scene_CustomMaterialUBO");
    ensureUbo(m_depthPrepassUbo, 2 * sizeof(glm::mat4), "Scene_DepthPrepassUBO");

    if (!atmosphere) atmosphere = std::make_unique<SkyAtmosphere>();
    if (!volumetric_cloud) volumetric_cloud = std::make_unique<VolumetricCloud>();
    if (!terrain) terrain = std::make_unique<Terrain>();

    atmosphere->Load(window, sunLight);
    volumetric_cloud->Load(window, *this);
    terrain->Load(*this);

    // Import the Blender layout as one object with the chosen scene transform.
    testModel = std::make_unique<Model>("assets/models/models.glb");
    testObject = &AddGameObject("models", testModel.get(), m_pbrShader);
    testObject->SetPosition(glm::vec3(0.0f, 0.0f, 0.0f));
    testObject->SetRotation(glm::vec3(0.0f, -204.0f, 0.0f));
    testObject->SetScale(10.0f);

    // Initialize rectangular Barn-Door flood lights relative to models.glb (follow testObject's rotation matrix each frame)
    pointLights.clear();
    auto addFloodLight = [&](const std::string& lightName, const glm::vec3& nodeT, const glm::quat& nodeR, float nodeS, const glm::vec3& lightColor) {
        const glm::mat3 nodeRot = glm::mat3_cast(nodeR);
        const glm::vec3 localRight = glm::normalize(nodeRot * glm::vec3(1.0f, 0.0f, 0.0f));
        const glm::vec3 localUp = glm::normalize(nodeRot * glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::vec3 localDir = glm::normalize(nodeRot * glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::vec3 tubeCenter(-0.00148602f, 0.0f, 0.0f);
        const glm::vec3 localPos = nodeT + nodeRot * (tubeCenter * nodeS);

        PointLight light;
        light.name = lightName;
        light.enabled = true;
        light.localPosition = localPos;
        light.localRight = localRight;
        light.localUp = localUp;
        light.localDirection = localDir;
        light.width = 1.926f;
        light.height = 0.338f;
        light.barnAngleX = 42.0f;
        light.barnAngleY = 30.0f;
        light.barnSoftness = 0.25f;
        light.color = lightColor;
        light.intensity = 200.0f;
        light.range = 250.0f;
        light.beamStrength = 1.0f;
        pointLights.push_back(light);
    };
    addFloodLight("flood light (single)",   glm::vec3( 1.818319f, 3.137967f, -3.473170f), glm::quat(0.935126f,  0.022691f, -0.353438f,  0.010327f), 2.000268f, glm::vec3(1.0f, 0.68f, 0.35f));
    addFloodLight("flood light (double 1)", glm::vec3(-4.907795f, 2.936426f, -3.348058f), glm::quat(0.919394f, -0.027153f,  0.392292f,  0.009187f), 2.0f,      glm::vec3(1.0f, 1.0f, 1.0f));
    addFloodLight("flood light (double 2)", glm::vec3(-4.311410f, 2.936426f, -3.881279f), glm::quat(0.946713f,  0.024908f,  0.320907f, -0.011524f), 2.0f,      glm::vec3(0.45f, 0.78f, 1.0f));

    // Dedicated PCF compare sampler for dual raw + hardware-PCF binding of SpotShadow Tex2DArray
    if (!m_spotCompareSampler) {
        rhi::SamplerDesc sampDesc{};
        sampDesc.minFilter = rhi::FilterMode::Linear;
        sampDesc.magFilter = rhi::FilterMode::Linear;
        sampDesc.addressU = rhi::AddressMode::ClampToEdge;
        sampDesc.addressV = rhi::AddressMode::ClampToEdge;
        sampDesc.compareEnable = true;
        sampDesc.compareOp = rhi::CompareOp::LessEqual;
        sampDesc.debugName = "Scene_SpotCompareSampler";
        m_spotCompareSampler = device.CreateSampler(sampDesc);
    }

    // Type-safe dummy fallback textures for disabled features
    if (!m_dummySpotShadowDepth) {
        rhi::TextureDesc dummySpotDesc{};
        dummySpotDesc.type = rhi::TextureType::Tex2DArray;
        dummySpotDesc.format = rhi::Format::D32F;
        dummySpotDesc.width = 1;
        dummySpotDesc.height = 1;
        dummySpotDesc.depthOrLayers = 1;
        dummySpotDesc.mipLevels = 1;
        dummySpotDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
        dummySpotDesc.debugName = "Scene_DummySpotShadowDepth";
        m_dummySpotShadowDepth = device.CreateTexture(dummySpotDesc);
    }
    if (!m_dummyAerial3D) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex3D;
        desc.format = rhi::Format::RGBA16F;
        desc.width = 1;
        desc.height = 1;
        desc.depthOrLayers = 1;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled;
        desc.debugName = "Scene_DummyAerial3D";
        m_dummyAerial3D = device.CreateTexture(desc);
    }
    if (!m_dummyGTAO2D) {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RG16F;
        desc.width = 1;
        desc.height = 1;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::Sampled;
        desc.debugName = "Scene_DummyGTAO2D";
        m_dummyGTAO2D = device.CreateTexture(desc);
    }
}

void Scene::BuildRenderGraph(
    rg::RenderGraph& graph,
    Camera& camera,
    PostProcess& postProcess,
    uint32_t targetWidth,
    uint32_t targetHeight,
    bool allowTAA,
    const glm::mat4& unjitteredProjection,
    rg::RGTextureHandle explicitOutputTarget
) {
    if (targetWidth == 0 || targetHeight == 0 || !terrain || !atmosphere || !volumetric_cloud) return;

    std::vector<glm::vec3> shadowCorners;
    shadowCorners.reserve(16);
    for (GameObject* object : { terrain->GetGameObject(), testObject }) {
        if (!object || !object->GetModel()) continue;
        const auto& corners = object->GetCorners();
        shadowCorners.insert(shadowCorners.end(), corners.begin(), corners.end());
    }
    if (shadowCorners.empty()) return;

    glm::vec3 shadowCenter(0.0f);
    for (const glm::vec3& corner : shadowCorners) shadowCenter += corner;
    shadowCenter /= static_cast<float>(shadowCorners.size());

    float shadowRadius = 1.0f;
    for (const glm::vec3& corner : shadowCorners) {
        shadowRadius = glm::max(shadowRadius, glm::length(corner - shadowCenter));
    }

    const float shadowMargin = glm::max(shadowRadius * 0.01f, 1.0f);
    const glm::vec3 sunDirection = glm::normalize(sunLight.GetActiveDirection());
    const glm::vec3 shadowUp = glm::abs(sunDirection.y) > 0.99f
        ? glm::vec3(0.0f, 0.0f, 1.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 shadowView = glm::lookAt(
        shadowCenter + sunDirection * (shadowRadius + shadowMargin + 1.0f),
        shadowCenter,
        shadowUp
    );

    glm::vec3 minPosition(std::numeric_limits<float>::max());
    glm::vec3 maxPosition(-std::numeric_limits<float>::max());
    for (const glm::vec3& corner : shadowCorners) {
        const glm::vec3 lightPosition = glm::vec3(shadowView * glm::vec4(corner, 1.0f));
        minPosition = glm::min(minPosition, lightPosition);
        maxPosition = glm::max(maxPosition, lightPosition);
    }

    const float nearPlane = glm::max(0.1f, -maxPosition.z - shadowMargin);
    const float farPlane = -minPosition.z + shadowMargin;
    const glm::mat4 shadowProjection = glm::ortho(
        minPosition.x - shadowMargin, maxPosition.x + shadowMargin,
        minPosition.y - shadowMargin, maxPosition.y + shadowMargin,
        nearPlane, farPlane
    );
    const glm::mat4 shadowViewProjection = shadowProjection * shadowView;

    // 4-Cascade CSM:
    // - Cascades 0..2 fit camera sub-frusta with world-anchored texel snapping & full-scene upstream Z bounds
    //   so distant mountains never clip behind the near plane (preventing circular shadow holes around the camera).
    // - Cascade 3 locks directly to the full world-space terrain bounds (view-independent far-field mountain shadows).
    constexpr std::array<float, SURFACE_SHADOW_CASCADES> cascadeSplits = { 35.0f, 160.0f, 700.0f, 10000.0f };
    std::array<glm::mat4, SURFACE_SHADOW_CASCADES> surfaceShadowMatrices{};
    std::array<float, SURFACE_SHADOW_CASCADES> surfaceShadowTexelSizes{};
    std::array<float, SURFACE_SHADOW_CASCADES> surfaceShadowDepthRanges{};

    const float lightEyeDist = glm::length(shadowCenter) + shadowRadius + shadowMargin + 200.0f;
    const glm::mat4 csmLightView = glm::lookAt(sunDirection * lightEyeDist, glm::vec3(0.0f), shadowUp);
    glm::vec3 sceneMinLS(std::numeric_limits<float>::max());
    glm::vec3 sceneMaxLS(-std::numeric_limits<float>::max());
    for (const glm::vec3& corner : shadowCorners) {
        const glm::vec3 lp = glm::vec3(csmLightView * glm::vec4(corner, 1.0f));
        sceneMinLS = glm::min(sceneMinLS, lp);
        sceneMaxLS = glm::max(sceneMaxLS, lp);
    }

    const glm::mat4 camProj = camera.GetProjection();
    const float aspect = (glm::abs(camProj[0][0]) > 1e-6f) ? (camProj[1][1] / camProj[0][0]) : 1.0f;
    const glm::mat4 camView = camera.GetView();
    const float fovRad = glm::radians(camera.GetFov());

    float prevSplit = 0.1f;
    for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
        if (c == SURFACE_SHADOW_CASCADES - 1) {
            // World-space full-terrain cascade: completely independent of camera position & orientation
            const float sceneWidthLS  = (sceneMaxLS.x - sceneMinLS.x) + shadowMargin * 2.0f;
            const float sceneHeightLS = (sceneMaxLS.y - sceneMinLS.y) + shadowMargin * 2.0f;
            const float sceneExtentLS = glm::max(sceneWidthLS, sceneHeightLS);
            const float halfExtent    = sceneExtentLS * 0.5f;
            const float texelWorldSize = sceneExtentLS / static_cast<float>(surfaceShadowSize);

            glm::vec2 sceneCenterXY(
                0.5f * (sceneMinLS.x + sceneMaxLS.x),
                0.5f * (sceneMinLS.y + sceneMaxLS.y)
            );
            sceneCenterXY.x = glm::floor(sceneCenterXY.x / texelWorldSize) * texelWorldSize;
            sceneCenterXY.y = glm::floor(sceneCenterXY.y / texelWorldSize) * texelWorldSize;

            const float cascadeNear = glm::max(0.1f, -sceneMaxLS.z - shadowMargin);
            const float cascadeFar  = -sceneMinLS.z + shadowMargin;
            surfaceShadowTexelSizes[c] = texelWorldSize;
            surfaceShadowDepthRanges[c] = cascadeFar - cascadeNear;
            const glm::mat4 lightProj = glm::ortho(
                sceneCenterXY.x - halfExtent, sceneCenterXY.x + halfExtent,
                sceneCenterXY.y - halfExtent, sceneCenterXY.y + halfExtent,
                cascadeNear, cascadeFar
            );
            surfaceShadowMatrices[c] = lightProj * csmLightView;
            continue;
        }

        const float splitFar = cascadeSplits[c];
        const glm::mat4 subProj = glm::perspective(fovRad, aspect, prevSplit, splitFar);
        const glm::mat4 invSubVP = glm::inverse(subProj * camView);

        glm::vec3 frustumCorners[8];
        glm::vec3 frustumCenter(0.0f);
        int idx = 0;
        for (int x = 0; x < 2; ++x) {
            for (int y = 0; y < 2; ++y) {
                for (int z = 0; z < 2; ++z) {
                    const glm::vec4 pt = invSubVP * glm::vec4(2.0f * x - 1.0f, 2.0f * y - 1.0f, static_cast<float>(z), 1.0f);
                    frustumCorners[idx] = glm::vec3(pt) / pt.w;
                    frustumCenter += frustumCorners[idx];
                    ++idx;
                }
            }
        }
        frustumCenter /= 8.0f;

        float cascadeRadius = 0.0f;
        for (int i = 0; i < 8; ++i) {
            cascadeRadius = glm::max(cascadeRadius, glm::length(frustumCorners[i] - frustumCenter));
        }
        cascadeRadius = glm::ceil(cascadeRadius * 16.0f) / 16.0f;

        const float texelWorldSize = (cascadeRadius * 2.0f) / static_cast<float>(surfaceShadowSize);
        surfaceShadowTexelSizes[c] = texelWorldSize;

        // Project into world-anchored csmLightView and snap X/Y to exact world-space texel grid
        glm::vec3 centerLS = glm::vec3(csmLightView * glm::vec4(frustumCenter, 1.0f));
        centerLS.x = glm::floor(centerLS.x / texelWorldSize) * texelWorldSize;
        centerLS.y = glm::floor(centerLS.y / texelWorldSize) * texelWorldSize;

        // Extend Z near/far to cover the entire upstream mountain range + cascade receivers
        const float cascadeNear = glm::max(0.1f, glm::min(-sceneMaxLS.z, -(centerLS.z + cascadeRadius)) - shadowMargin);
        const float cascadeFar  = glm::max(-sceneMinLS.z, -(centerLS.z - cascadeRadius)) + shadowMargin;
        surfaceShadowDepthRanges[c] = cascadeFar - cascadeNear;
        const glm::mat4 lightProj = glm::ortho(
            centerLS.x - cascadeRadius, centerLS.x + cascadeRadius,
            centerLS.y - cascadeRadius, centerLS.y + cascadeRadius,
            cascadeNear, cascadeFar
        );
        surfaceShadowMatrices[c] = lightProj * csmLightView;
        prevSplit = splitFar;
    }

    // Update flood lights from parent object's live transform/rotation matrix
    const glm::mat4 floodParentModel = testObject ? testObject->GetTransform().GetModelMatrix() : glm::mat4(1.0f);
    const glm::mat3 floodParentRot = glm::mat3(floodParentModel);
    for (PointLight& pl : pointLights) {
        pl.position = glm::vec3(floodParentModel * glm::vec4(pl.localPosition, 1.0f));
        pl.right = glm::normalize(floodParentRot * pl.localRight);
        pl.up = glm::normalize(floodParentRot * pl.localUp);
        pl.direction = glm::normalize(floodParentRot * pl.localDirection);
    }

    // =========================================================================
    // Pass Group 1: Transient Shadow Maps (SunTerrain + SunCSM[4] + SpotShadow[3])
    // =========================================================================
    rg::RGTextureDesc terrainShadowDesc{};
    terrainShadowDesc.type = rhi::TextureType::Tex2D;
    terrainShadowDesc.format = rhi::Format::D32F;
    terrainShadowDesc.width = static_cast<uint32_t>(shadowSize);
    terrainShadowDesc.height = static_cast<uint32_t>(shadowSize);
    terrainShadowDesc.mipLevels = 1;
    terrainShadowDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    terrainShadowDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    terrainShadowDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    terrainShadowDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    terrainShadowDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    terrainShadowDesc.defaultSampler.compareEnable = true;
    terrainShadowDesc.defaultSampler.compareOp = rhi::CompareOp::LessEqual;
    const rg::RGTextureHandle rgTerrainShadow = graph.CreateTexture("SunTerrainShadow", terrainShadowDesc);

    auto recordShadowDraws = [this](rhi::RHICommandList& cmd, const glm::mat4& vp, const glm::vec4& emitter, bool depthClamp = false) {
        cmd.SetDepthState({ true, true, rhi::CompareOp::Less, depthClamp });
        cmd.SetBlendState({ false });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, true, 2.0f, 4.0f });
        cmd.SetScissor(false);

        const ShadowPassUBO passUbo{ vp, emitter };
        rhi::GetDevice().UpdateBuffer(m_shadowPassUbo, 0, sizeof(passUbo), &passUbo);
        cmd.BindShader(m_shadowShader);
        cmd.BindUniformBuffer(1, m_shadowPassUbo, 0, sizeof(passUbo));

        for (const auto& object : game_objects) {
            if (object->GetName() == "cloudVolume") continue;
            object->DrawShadow(cmd);
        }
        cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    };

    graph.AddPass(
        "Shadow/SunTerrain",
        [&](rg::RenderGraphBuilder& builder) {
            builder.SetDepthTarget(rgTerrainShadow, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [=](const rg::RenderGraphContext& ctx) {
            recordShadowDraws(ctx.GetCommandList(), shadowViewProjection, glm::vec4(0.0f), true);
        }
    );

    rg::RGTextureDesc csmDesc{};
    csmDesc.type = rhi::TextureType::Tex2DArray;
    csmDesc.format = rhi::Format::D32F;
    csmDesc.width = static_cast<uint32_t>(surfaceShadowSize);
    csmDesc.height = static_cast<uint32_t>(surfaceShadowSize);
    csmDesc.depthOrLayers = SURFACE_SHADOW_CASCADES;
    csmDesc.mipLevels = 1;
    csmDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    csmDesc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
    csmDesc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
    csmDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    csmDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    csmDesc.defaultSampler.compareEnable = false;
    const rg::RGTextureHandle rgSurfaceCSM = graph.CreateTexture("SunCSM", csmDesc);

    for (uint32_t cascade = 0; cascade < SURFACE_SHADOW_CASCADES; ++cascade) {
        const glm::mat4 cascadeVP = surfaceShadowMatrices[cascade];
        const std::string passName = "Shadow/SunCSM" + std::to_string(cascade);
        graph.AddPass(
            passName.c_str(),
            [&](rg::RenderGraphBuilder& builder) {
                builder.SetDepthTarget(rgSurfaceCSM, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store, 0, cascade, true);
            },
            [=](const rg::RenderGraphContext& ctx) {
                recordShadowDraws(ctx.GetCommandList(), cascadeVP, glm::vec4(0.0f), true);
            }
        );
    }

    rg::RGTextureDesc spotDesc{};
    spotDesc.type = rhi::TextureType::Tex2DArray;
    spotDesc.format = rhi::Format::D32F;
    spotDesc.width = static_cast<uint32_t>(spotShadowSize);
    spotDesc.height = static_cast<uint32_t>(spotShadowSize);
    spotDesc.depthOrLayers = MAX_SPOT_LIGHTS;
    spotDesc.mipLevels = 1;
    spotDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    spotDesc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
    spotDesc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
    spotDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    spotDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    spotDesc.defaultSampler.compareEnable = false;
    rhi::TextureDesc spotTexDesc{};
    spotTexDesc.type = rhi::TextureType::Tex2DArray;
    spotTexDesc.format = rhi::Format::D32F;
    spotTexDesc.width = static_cast<uint32_t>(spotShadowSize);
    spotTexDesc.height = static_cast<uint32_t>(spotShadowSize);
    spotTexDesc.depthOrLayers = MAX_SPOT_LIGHTS;
    spotTexDesc.mipLevels = 1;
    spotTexDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    spotTexDesc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
    spotTexDesc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
    spotTexDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    spotTexDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    spotTexDesc.defaultSampler.compareEnable = false;
    spotTexDesc.debugName = "Scene_PersistentSpotShadowArray";
    if (!m_spotShadowArray) {
        m_spotShadowArray = rhi::GetDevice().CreateTexture(spotTexDesc);
        m_spotShadowCacheValid = false;
    }

    const rg::RGTextureHandle rgSpotShadow = graph.ImportTexture("SpotShadow", m_spotShadowArray, spotDesc);

    std::array<glm::mat4, MAX_SPOT_LIGHTS> spotShadowMatrices = { glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    std::array<glm::vec4, MAX_SPOT_LIGHTS> spotShadowEmitters = { glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f) };
    std::array<glm::vec4, MAX_SPOT_LIGHTS> spotShadowParams{};
    std::array<int, MAX_SPOT_LIGHTS> lightToSlot = { -1, -1, -1 };
    int activeSpotCount = 0;
    int penumbraLayer = -1;
    const float emitterRadius = 0.5f * glm::length(floodParentRot[0]);

    // Compute dusk-to-dawn flood light activation factor (off in daytime, smooth ramp on from +6 deg to -3 deg sun elevation)
    const float rawNightFactor = (penumbraLight >= 0) ? 1.0f : GetNightLightFactor();
    const float nightFactor = (rawNightFactor <= 0.001f) ? 0.0f : rawNightFactor;
    std::vector<PointLight> effectivePointLights = pointLights;
    for (PointLight& pl : effectivePointLights) {
        pl.intensity *= nightFactor;
        pl.beamStrength *= nightFactor;
    }

    for (int i = 0; i < static_cast<int>(effectivePointLights.size()) && i < MAX_SPOT_LIGHTS; ++i) {
        const PointLight& pl = effectivePointLights[i];
        if (pl.enabled && pl.intensity > 0.001f && activeSpotCount < MAX_SPOT_LIGHTS) {
            if (penumbraLight == i) penumbraLayer = activeSpotCount;

            const glm::vec3 spotDir = glm::normalize(pl.direction);
            const glm::vec3 spotUp = glm::normalize(pl.up);
            const float angleX = glm::clamp(pl.barnAngleX, 1.0f, 85.0f);
            const float angleY = glm::clamp(pl.barnAngleY, 1.0f, 85.0f);
            const float tanX = glm::tan(glm::radians(angleX));
            const float tanY = glm::tan(glm::radians(angleY));
            const float spotAspect = glm::clamp(tanX / glm::max(tanY, 0.01f), 0.25f, 4.0f);
            const float spotNear = 0.5f;
            const float spotFar = glm::max(pl.range, 2.0f);
            const glm::mat4 spotProj = glm::perspective(glm::radians(angleY * 2.0f), spotAspect, spotNear, spotFar);
            const glm::mat4 spotView = glm::lookAt(pl.position, pl.position + spotDir, spotUp);

            spotShadowMatrices[activeSpotCount] = spotProj * spotView;
            spotShadowEmitters[activeSpotCount] = glm::vec4(pl.position, emitterRadius);
            spotShadowParams[activeSpotCount] = glm::vec4(spotNear, spotFar, pl.width, pl.height);
            lightToSlot[i] = activeSpotCount;
            ++activeSpotCount;
        }
    }

    // Hash visible scene object transforms so moving any prop/terrain automatically invalidates cached SpotShadow
    uint64_t geomHash = 14695981039346656037ULL;
    for (const auto& object : game_objects) {
        if (!object->IsVisible() || !object->GetModel() || object->GetName() == "cloudVolume") continue;
        const glm::mat4 m = object->GetTransform().GetModelMatrix();
        const auto* bytes = reinterpret_cast<const uint8_t*>(&m);
        for (std::size_t b = 0; b < sizeof(glm::mat4); ++b) {
            geomHash ^= static_cast<uint64_t>(bytes[b]);
            geomHash *= 1099511628211ULL;
        }
    }

    bool spotDirty = !m_spotShadowCacheValid ||
        (activeSpotCount != m_cachedActiveSpotCount) ||
        (geomHash != m_cachedSceneGeometryHash);
    if (!spotDirty && activeSpotCount > 0) {
        if (std::memcmp(spotShadowMatrices.data(), m_cachedSpotMatrices.data(), sizeof(glm::mat4) * activeSpotCount) != 0 ||
            std::memcmp(spotShadowEmitters.data(), m_cachedSpotEmitters.data(), sizeof(glm::vec4) * activeSpotCount) != 0) {
            spotDirty = true;
        }
    }

    if (spotDirty && activeSpotCount > 0) {
        graph.ExportTexture(rgSpotShadow);
    }

    for (int i = 0; i < static_cast<int>(pointLights.size()) && i < MAX_SPOT_LIGHTS; ++i) {
        const std::string passName = "Shadow/Spot" + std::to_string(i);
        if (lightToSlot[i] >= 0) {
            if (spotDirty) {
                const uint32_t slot = static_cast<uint32_t>(lightToSlot[i]);
                const glm::mat4 spotVP = spotShadowMatrices[slot];
                const glm::vec4 spotEmitter = spotShadowEmitters[slot];
                graph.AddPass(
                    passName.c_str(),
                    [&](rg::RenderGraphBuilder& builder) {
                        builder.SetDepthTarget(rgSpotShadow, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store, 0, slot, true);
                    },
                    [=](const rg::RenderGraphContext& ctx) {
                        recordShadowDraws(ctx.GetCommandList(), spotVP, spotEmitter);
                    }
                );
            }
        } else {
            rg::RGTextureDesc culledDesc = terrainShadowDesc;
            culledDesc.width = static_cast<uint32_t>(spotShadowSize);
            culledDesc.height = static_cast<uint32_t>(spotShadowSize);
            culledDesc.defaultSampler.compareEnable = false;
            const std::string culledTexName = "SpotShadow_Culled" + std::to_string(i);
            const rg::RGTextureHandle rgCulledSpot = graph.CreateTexture(culledTexName.c_str(), culledDesc);
            graph.AddPass(
                passName.c_str(),
                [&](rg::RenderGraphBuilder& builder) {
                    builder.SetDepthTarget(rgCulledSpot, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
                },
                [](const rg::RenderGraphContext&) {}
            );
        }
    }

    if (spotDirty) {
        m_spotShadowCacheValid = true;
        m_cachedActiveSpotCount = activeSpotCount;
        m_cachedSceneGeometryHash = geomHash;
        m_cachedSpotMatrices = spotShadowMatrices;
        m_cachedSpotEmitters = spotShadowEmitters;
    }

    // =========================================================================
    // Pass Group 2: Persistent Imports & One-time / On-dirty Sky IBL Table
    // =========================================================================
    rg::RGTextureHandle rgTransLUT{};
    rg::RGTextureHandle rgMultiScatterLUT{};
    rg::RGTextureHandle rgSkyViewLUT{};
    atmosphere->ImportLUTs(graph, rgTransLUT, rgMultiScatterLUT, rgSkyViewLUT);

    const bool iblWasDirty = ibl.IsSkyTableDirty();
    rg::RGTextureHandle rgSkyIrradiance{};
    rg::RGTextureHandle rgSkyPrefilter{};
    ibl.AddSkyAtmosphereTablePass(
        graph,
        *atmosphere,
        sunLight,
        camera,
        rgTransLUT,
        rgMultiScatterLUT,
        rgSkyViewLUT,
        rgSkyIrradiance,
        rgSkyPrefilter
    );

    volumetric_cloud->ImportPersistentResources(graph);

    // =========================================================================
    // Pass Group 3: Volumetric Cloud Shadow CSM (auto-culled when disabled)
    // =========================================================================
    bool hasCloudShadow = false;
    const rg::RGTextureHandle rgCloudCSM = volumetric_cloud->AddShadowMapPasses(graph, camera, sunLight, hasCloudShadow);
    const std::array<glm::mat4, 2> cloudShadowVPs = {
        volumetric_cloud->GetCloudShadowViewProjections()[0],
        volumetric_cloud->GetCloudShadowViewProjections()[1]
    };
    const float cloudDepthRange = volumetric_cloud->GetCloudShadowDepthRange();
    const float cloudShadowStrength = hasCloudShadow ? volumetric_cloud->parameters.cloudShadowStrength : 0.0f;

    ++frameIndex;
    const int currentFrameIndex = frameIndex;

    // =========================================================================
    // Pass Group 4: Depth Pre-Pass + Half-Res GTAO & Contact Shadows
    // =========================================================================
    rg::RGTextureDesc sceneDepthDesc{};
    sceneDepthDesc.type = rhi::TextureType::Tex2D;
    sceneDepthDesc.format = rhi::Format::D24_UNORM;
    sceneDepthDesc.width = targetWidth;
    sceneDepthDesc.height = targetHeight;
    sceneDepthDesc.mipLevels = 1;
    sceneDepthDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    sceneDepthDesc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
    sceneDepthDesc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
    sceneDepthDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    sceneDepthDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle rgScenePreDepth = graph.CreateTexture("ScenePreDepth", sceneDepthDesc);
    const bool skipFloodGlassInPrepass = (activeSpotCount > 0);
    graph.AddPass(
        "Scene/DepthPrePass",
        [&](rg::RenderGraphBuilder& builder) {
            builder.SetDepthTarget(rgScenePreDepth, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [this, &camera, skipFloodGlassInPrepass](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetColorWriteMask({ false, false, false, false });
            cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetScissor(false);

            struct alignas(16) DepthPrepassViewUBO {
                glm::mat4 view;
                glm::mat4 projection;
            } viewUbo{ camera.GetView(), camera.GetProjection() };

            rhi::GetDevice().UpdateBuffer(m_depthPrepassUbo, 0, sizeof(viewUbo), &viewUbo);
            cmd.BindShader(m_depthPrepassShader);
            cmd.BindUniformBuffer(1, m_depthPrepassUbo, 0, sizeof(viewUbo));
            for (const auto& object : game_objects) {
                if (!object->IsVisible() || !object->GetModel() || object->GetName() == "cloudVolume") continue;
                const glm::mat4 modelMat = object->GetTransform().GetModelMatrix();
                cmd.PushConstants(rhi::ShaderStage::Vertex, &modelMat, sizeof(modelMat));
                object->GetModel()->DrawGeometry(skipFloodGlassInPrepass);
            }
            cmd.SetColorWriteMask({ true, true, true, true });
        }
    );

    const glm::vec3 viewSunDir = glm::normalize(glm::mat3(camera.GetView()) * sunDirection);
    const rg::RGTextureHandle rgGTAO = gtao.AddPasses(
        graph,
        rgScenePreDepth,
        camera.GetProjection(),
        viewSunDir,
        targetWidth,
        targetHeight,
        currentFrameIndex
    );
    const bool wantGTAO = (gtao.enabled || gtao.enableContactShadows) && rgGTAO.IsValid();

    // =========================================================================
    // Pass Group 5: Offscreen Sky LUT Refresh & 32^3 Aerial Perspective Volume
    // =========================================================================
    const float observerHeight = atmosphere->parameters.cameraHeight + camera.GetPosition().y;
    atmosphere->AddLUTPasses(graph, sunLight, observerHeight, /*forceRefresh=*/iblWasDirty, rgTransLUT, rgMultiScatterLUT, rgSkyViewLUT);

    const rg::RGTextureHandle rgAerialPerspective = atmosphere->AddAerialPerspectivePass(
        graph,
        camera,
        sunLight,
        rgTransLUT,
        rgMultiScatterLUT,
        rgSkyViewLUT,
        rgTerrainShadow,
        shadowViewProjection,
        rgCloudCSM,
        hasCloudShadow,
        cloudShadowVPs.data(),
        cloudDepthRange,
        cloudShadowStrength
    );
    const bool wantAerialPerspective = atmosphere->parameters.useAerialPerspective && rgAerialPerspective.IsValid();

    // =========================================================================
    // Pass Group 6: Main HDR Scene Pass (Sky -> Terrain -> PBR Objects -> Cloud)
    // =========================================================================
    rg::RGTextureDesc sceneColorDesc{};
    sceneColorDesc.type = rhi::TextureType::Tex2D;
    sceneColorDesc.format = rhi::Format::RGBA16F;
    sceneColorDesc.width = targetWidth;
    sceneColorDesc.height = targetHeight;
    sceneColorDesc.mipLevels = 1;
    sceneColorDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    sceneColorDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    sceneColorDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    sceneColorDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    sceneColorDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;

    const rg::RGTextureHandle rgSceneColorHDR = graph.CreateTexture("SceneColorHDR", sceneColorDesc);
    const rg::RGTextureHandle rgSceneDepth = graph.CreateTexture("SceneDepth", sceneDepthDesc);

    const std::vector<PointLight> capturedPointLights = effectivePointLights;

    graph.AddPass(
        "Scene/MainHDR",
        [&](rg::RenderGraphBuilder& builder) {
            if (rgTransLUT.IsValid()) builder.Read(rgTransLUT);
            if (rgMultiScatterLUT.IsValid()) builder.Read(rgMultiScatterLUT);
            if (rgSkyViewLUT.IsValid()) builder.Read(rgSkyViewLUT);
            if (rgSkyIrradiance.IsValid()) builder.Read(rgSkyIrradiance);
            if (rgSkyPrefilter.IsValid()) builder.Read(rgSkyPrefilter);
            builder.Read(rgSurfaceCSM);
            if (activeSpotCount > 0) builder.Read(rgSpotShadow);
            if (wantGTAO) builder.Read(rgGTAO);
            if (wantAerialPerspective) builder.Read(rgAerialPerspective);

            builder.SetColorTarget(rgSceneColorHDR, rhi::LoadOp::Clear, { 0.0f, 0.0f, 0.0f, 1.0f });
            builder.SetDepthTarget(rgSceneDepth, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [=, &camera](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();

            const rhi::TextureHandle surfaceCSMRhi = ctx.GetTexture(rgSurfaceCSM);
            const rhi::TextureHandle spotShadowRhi = (activeSpotCount > 0) ? ctx.GetTexture(rgSpotShadow) : rhi::TextureHandle{};
            const rhi::TextureHandle gtaoRhi = wantGTAO ? ctx.GetTexture(rgGTAO) : rhi::TextureHandle{};
            const rhi::TextureHandle aerialRhi = wantAerialPerspective ? ctx.GetTexture(rgAerialPerspective) : rhi::TextureHandle{};

            if (const LUT* transmittanceLUT = atmosphere->GetTransmittanceLUT()) {
                const float obsH = atmosphere->parameters.cameraHeight + camera.GetPosition().y;
                sunLight.UpdateColorFromTransmittanceLUT(
                    *transmittanceLUT,
                    obsH,
                    atmosphere->parameters.planetRadius,
                    atmosphere->parameters.atmosphereRadius
                );
            }

            cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetColorWriteMask({ true, true, true, true });

            // Populate single shared SceneFrameUBO for both Terrain and PBR GameObjects
            SceneFrameUBO frameUbo{};
            frameUbo.view = camera.GetView();
            frameUbo.projection = camera.GetProjection();
            frameUbo.environmentRotation = glm::mat4(1.0f);
            frameUbo.viewPos = camera.GetPosition();
            frameUbo.groundIntersectionAngle = sunLight.groundIntersectionAngle;
            frameUbo.sunDirection = sunDirection;
            frameUbo.outputLinear = 1;
            frameUbo.lightIntensity = sunLight.GetActiveRadiance();
            frameUbo.useDirectionalLight = 1;

            ibl.FillSkyIBLParams(sunLight, frameUbo.skyIBL);

            frameUbo.surfaceShadow.useSurfaceShadow = 1;
            frameUbo.surfaceShadow.usePCSS = sunLight.usePCSS ? 1 : 0;
            frameUbo.surfaceShadow.pcssLightSize = sunLight.shadowLightSize;
            frameUbo.surfaceShadow.frameIndex = currentFrameIndex;
            for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
                frameUbo.surfaceShadow.viewProjections[c] = surfaceShadowMatrices[c];
                frameUbo.surfaceShadow.splits[c] = cascadeSplits[c];
                frameUbo.surfaceShadow.texelSizes[c] = surfaceShadowTexelSizes[c];
                frameUbo.surfaceShadow.depthRanges[c] = surfaceShadowDepthRanges[c];
            }

            volumetric_cloud->FillAnalyticShadowParams(sunLight, frameUbo.analyticCloud);

            int activePointLights = 0;
            for (const PointLight& pl : capturedPointLights) {
                if (!pl.enabled || pl.intensity <= 0.001f || activePointLights >= MAX_SPOT_LIGHTS) continue;
                glm::vec3 corners[4];
                pl.GetCorners(corners);
                const float tanX = glm::tan(glm::radians(glm::clamp(pl.barnAngleX, 1.0f, 85.0f)));
                const float tanY = glm::tan(glm::radians(glm::clamp(pl.barnAngleY, 1.0f, 85.0f)));

                SpotLightGPU& dst = frameUbo.pointLights.lights[activePointLights];
                dst.shadowViewProjection = spotShadowMatrices[activePointLights];
                dst.positionAndRange = glm::vec4(pl.position, pl.range);
                dst.rightAndIntensity = glm::vec4(glm::normalize(pl.right), pl.intensity);
                dst.upAndPad = glm::vec4(glm::normalize(pl.up), 0.0f);
                dst.directionAndPad = glm::vec4(glm::normalize(pl.direction), 0.0f);
                dst.barnTanAndPad = glm::vec4(tanX, tanY, glm::clamp(pl.barnSoftness, 0.01f, 0.95f), 0.0f);
                dst.colorAndPad = glm::vec4(pl.color, 0.0f);
                dst.shadowParams = spotShadowParams[activePointLights];
                for (int k = 0; k < 4; ++k) {
                    dst.corners[k] = glm::vec4(corners[k], 0.0f);
                }
                ++activePointLights;
            }
            frameUbo.pointLights.pointLightCount = activePointLights;
            frameUbo.pointLights.useSpotShadows = (activePointLights > 0 && spotShadowRhi.IsValid()) ? 1 : 0;
            frameUbo.pointLights.penumbraLayer = penumbraLayer;
            frameUbo.pointLights.frameIndex = currentFrameIndex;

            frameUbo.gtao.viewportSize = glm::vec2(static_cast<float>(targetWidth), static_cast<float>(targetHeight));
            frameUbo.gtao.useGTAO = (gtao.enabled && gtaoRhi.IsValid()) ? 1 : 0;
            frameUbo.gtao.useContactShadows = (gtao.enableContactShadows && gtaoRhi.IsValid() && sunDirection.y > 0.02f) ? 1 : 0;
            frameUbo.gtao.multiBounce = gtao.multiBounce ? 1 : 0;
            frameUbo.gtao.debugView = (gtao.debugView && gtao.enabled && gtaoRhi.IsValid()) ? 1 : 0;

            const bool applyAP = wantAerialPerspective && aerialRhi.IsValid();
            frameUbo.aerial.viewportSize = glm::vec2(static_cast<float>(targetWidth), static_cast<float>(targetHeight));
            frameUbo.aerial.maxDistance = atmosphere->parameters.aerialPerspectiveMaxDistance;
            frameUbo.aerial.distanceScale = atmosphere->parameters.objectAerialPerspectiveDistanceScale;
            frameUbo.aerial.sliceCount = glm::max(atmosphere->parameters.aerialPerspectiveSize, 1);
            frameUbo.aerial.enabled = applyAP ? 1 : 0;

            rhi::GetDevice().UpdateBuffer(m_sceneFrameUbo, 0, sizeof(frameUbo), &frameUbo);
            cmd.BindUniformBuffer(1, m_sceneFrameUbo, 0, sizeof(frameUbo));

            // Bind all scene-level textures once for both Terrain and PBR GameObjects
            ibl.BindMainPassTextures(cmd);
            volumetric_cloud->BindAnalyticShadowTextures(cmd);

            const rhi::TextureHandle boundSpotRhi = spotShadowRhi.IsValid() ? spotShadowRhi : m_dummySpotShadowDepth;
            cmd.BindTexture(ShaderBindings::MainPass::kSpotShadowRaw, boundSpotRhi);
            cmd.BindTexture(ShaderBindings::MainPass::kSpotShadowCompare, boundSpotRhi, m_spotCompareSampler);
            cmd.BindTexture(ShaderBindings::MainPass::kSurfaceShadowCSM, surfaceCSMRhi);
            cmd.BindTexture(ShaderBindings::MainPass::kGTAO, gtaoRhi.IsValid() ? gtaoRhi : m_dummyGTAO2D);
            cmd.BindTexture(ShaderBindings::MainPass::kAerialPerspective, applyAP ? aerialRhi : m_dummyAerial3D);

            RenderProfiler* passProfiler = ctx.GetProfiler();
            {
                rhi::ScopedDebugLabel subLabel(cmd, "Scene/MainHDR/Terrain");
                std::unique_ptr<RenderProfileScope> subScope;
                if (passProfiler) subScope = std::make_unique<RenderProfileScope>(*passProfiler, "Terrain");
                terrain->Render(cmd);
            }
            {
                rhi::ScopedDebugLabel subLabel(cmd, "Scene/MainHDR/PBR Objects");
                std::unique_ptr<RenderProfileScope> subScope;
                if (passProfiler) subScope = std::make_unique<RenderProfileScope>(*passProfiler, "PBR Objects");
                for (const auto& object : game_objects) {
                    if (object.get() == terrain->GetGameObject()) continue;
                    if (object->GetName() == "cloudVolume") continue;
                    object->DrawPBR(cmd, m_customMaterialUbo);
                }
            }
            cmd.UnbindTexture(ShaderBindings::MainPass::kSpotShadowCompare);

            // Draw sky AFTER opaque geometry at far plane (z = 1.0) using O(1) SkyViewLUT lookup;
            // hardware Early-Z skips all pixels covered by terrain & meshes!
            if (penumbraLayer < 0 && !(gtao.debugView && gtao.enabled && gtaoRhi.IsValid())) {
                std::unique_ptr<RenderProfileScope> subScope;
                if (passProfiler) subScope = std::make_unique<RenderProfileScope>(*passProfiler, "SkyAtmosphere");
                atmosphere->RecordSkyDraw(
                    camera,
                    sunLight,
                    /*outputLinear=*/true,
                    /*useSceneShadow=*/false,
                    {},
                    glm::mat4(1.0f),
                    {},
                    false,
                    nullptr,
                    1.0f,
                    0.0f,
                    /*isIBLBake=*/false,
                    /*depthTestAtFarPlane=*/true
                );
            }
        }
    );

    // =========================================================================
    // Pass Group 6.5: Half-Res Volumetric Clouds + Depth-Guided Bilateral Upsample
    // =========================================================================
    if (penumbraLayer < 0 && !(gtao.debugView && gtao.enabled)) {
        volumetric_cloud->AddCloudPasses(
            graph,
            camera,
            sunLight,
            *atmosphere,
            ibl,
            rgSceneColorHDR,
            rgSceneDepth,
            rgAerialPerspective,
            wantAerialPerspective,
            targetWidth,
            targetHeight
        );
    }

    // =========================================================================
    // Pass Group 7: Volumetric God Rays (Half-Res Offscreen + HDR Composite)
    // =========================================================================
    if (penumbraLayer < 0) {
        volumetric_cloud->AddGodRayPasses(
            graph,
            camera,
            sunLight,
            rgSceneColorHDR,
            rgSceneDepth,
            rgCloudCSM,
            hasCloudShadow,
            rgTerrainShadow,
            shadowViewProjection,
            effectivePointLights,
            (activeSpotCount > 0 ? rgSpotShadow : rg::RGTextureHandle{}),
            spotShadowMatrices.data(),
            targetWidth,
            targetHeight
        );
    }

    // =========================================================================
    // Pass Group 8: Post-Processing (TAA + 5-Mip Bloom + ACES/Reinhard Tonemap)
    // =========================================================================
    postProcess.AddPasses(
        graph,
        rgSceneColorHDR,
        rgSceneDepth,
        unjitteredProjection,
        camera.GetView(),
        camera.GetPosition(),
        targetWidth,
        targetHeight,
        allowTAA,
        explicitOutputTarget
    );
}

void Scene::RenderSkyLight(Camera& camera, RenderProfiler& profiler, bool outputLinear) {
    A3_PROFILE_PASS(profiler, "SkyLight");
    atmosphere->RecordSkyDraw(camera, sunLight, outputLinear, false, {}, glm::mat4(1.0f), {}, false, nullptr, 1.0f, 0.0f);
    if (const LUT* transmittanceLUT = atmosphere->GetTransmittanceLUT()) {
        const SkyAtmosphereParams& atmosphereParameters = atmosphere->parameters;
        const float observerHeight = atmosphereParameters.cameraHeight + camera.GetPosition().y;
        sunLight.UpdateColorFromTransmittanceLUT(
            *transmittanceLUT,
            observerHeight,
            atmosphereParameters.planetRadius,
            atmosphereParameters.atmosphereRadius
        );
    }
    volumetric_cloud->RecordCloudDraw(camera, sunLight, *atmosphere, ibl, {}, false, outputLinear);
}

void Scene::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_spotCompareSampler)   device.DestroySampler(m_spotCompareSampler);
        if (m_spotShadowArray)      device.DestroyTexture(m_spotShadowArray);
        if (m_dummySpotShadowDepth) device.DestroyTexture(m_dummySpotShadowDepth);
        if (m_dummyAerial3D)        device.DestroyTexture(m_dummyAerial3D);
        if (m_dummyGTAO2D)          device.DestroyTexture(m_dummyGTAO2D);

        if (m_shadowShader)         device.DestroyShader(m_shadowShader);
        if (m_pbrShader)            device.DestroyShader(m_pbrShader);
        if (m_depthPrepassShader)   device.DestroyShader(m_depthPrepassShader);

        if (m_shadowPassUbo)        device.DestroyBuffer(m_shadowPassUbo);
        if (m_sceneFrameUbo)        device.DestroyBuffer(m_sceneFrameUbo);
        if (m_customMaterialUbo)    device.DestroyBuffer(m_customMaterialUbo);
        if (m_depthPrepassUbo)      device.DestroyBuffer(m_depthPrepassUbo);
    }
    m_spotCompareSampler = {};
    m_spotShadowArray = {};
    m_spotShadowCacheValid = false;
    m_dummySpotShadowDepth = {};
    m_dummyAerial3D = {};
    m_dummyGTAO2D = {};
    m_shadowShader = {};
    m_pbrShader = {};
    m_depthPrepassShader = {};
    m_shadowPassUbo = {};
    m_sceneFrameUbo = {};
    m_customMaterialUbo = {};
    m_depthPrepassUbo = {};

    gtao.Unload();
    ibl.Unload();
    if (volumetric_cloud) volumetric_cloud->Unload();
    if (atmosphere) atmosphere->Unload();
    Clear();
    if (terrain) terrain->Unload();
}

GameObject& Scene::AddGameObject(std::string name, Model* model, rhi::ShaderHandle shader) {
    game_objects.push_back(std::make_unique<GameObject>(next_id++, std::move(name), model, shader));
    return *game_objects.back();
}

GameObject* Scene::GetSelected() {
    for (auto& gameObject : game_objects) if (gameObject->GetID() == selected_id) return gameObject.get();
    return nullptr;
}

void Scene::RenderFeaturesEditor(Editor& editor, PostProcess& postProcess) {
    // Ordered strictly by rendering pipeline / feature implementation order
    if (editor.BeginSunLight(sunLight)) atmosphere->MarkSunDirty();
    if (editor.BeginSkyAtmosphere(*atmosphere)) {
        sunLight.MarkColorDirty();
        ibl.MarkSkyTableDirty();
    }
    editor.BeginVolumetricCloud(*volumetric_cloud);
    editor.BeginPointLights(pointLights, penumbraLight, &autoNightLights, GetNightLightFactor());
    editor.BeginGTAO(gtao);
    editor.BeginPostProcess(postProcess);
}

void Scene::RenderSceneEditor(Editor& editor) {
    editor.BeginScene(*this);
}

void Scene::RenderEditor(Editor& editor) {
    if (editor.BeginSunLight(sunLight)) atmosphere->MarkSunDirty();
    editor.BeginPointLights(pointLights, penumbraLight, &autoNightLights, GetNightLightFactor());
    if (editor.BeginSkyAtmosphere(*atmosphere)) {
        sunLight.MarkColorDirty();
        ibl.MarkSkyTableDirty();
    }
    editor.BeginVolumetricCloud(*volumetric_cloud);
    editor.BeginGTAO(gtao);
    editor.BeginHierarchy(*this);
    if (terrain) editor.BeginTerrain(*terrain);
    if (GameObject* selected = GetSelected()) editor.BeginDetails(*selected);
}

float Scene::GetNightLightFactor() const {
    if (!autoNightLights) return 1.0f;
    // Off during daytime (sun elevation >= +6 deg), smoothly turns on across dusk (+6 deg -> -3 deg)
    return glm::smoothstep(6.0f, -3.0f, sunLight.latitude);
}

SkyAtmosphere& Scene::GetAtmosphere() { return *atmosphere; }

const SkyAtmosphere& Scene::GetAtmosphere() const { return *atmosphere; }

VolumetricCloud& Scene::GetVolumetricCloud() { return *volumetric_cloud; }

const VolumetricCloud& Scene::GetVolumetricCloud() const { return *volumetric_cloud; }
