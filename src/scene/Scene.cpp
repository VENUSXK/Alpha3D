#include "scene/Scene.h"

#include <algorithm>
#include <array>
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
#include "renderer/Shader.h"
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
    if (!atmosphere) atmosphere = std::make_unique<SkyAtmosphere>();
    if (!volumetric_cloud) volumetric_cloud = std::make_unique<VolumetricCloud>();
    if (!terrain) terrain = std::make_unique<Terrain>();

    atmosphere->Load(window, sunLight);
    volumetric_cloud->Load(window, *this);
    terrain->Load(*this);

    // Import the Blender layout as one object with the chosen scene transform.
    testModel = std::make_unique<Model>("assets/models/models.glb");
    testObject = &AddGameObject("models", testModel.get(), &testShader);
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
        // Center of the tube triangles masked by flood_lights_emissive_1k in models.glb.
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
        light.intensity = 30.0f;
        light.range = 250.0f;
        light.beamStrength = 1.0f;
        pointLights.push_back(light);
    };
    addFloodLight("Flood Light (Single)",   glm::vec3( 1.818319f, 3.137967f, -3.473170f), glm::quat(0.935126f,  0.022691f, -0.353438f,  0.010327f), 2.000268f, glm::vec3(1.0f, 0.68f, 0.35f));
    addFloodLight("Flood Light (Double 1)", glm::vec3(-4.907795f, 2.936426f, -3.348058f), glm::quat(0.919394f, -0.027153f,  0.392292f,  0.009187f), 2.0f,      glm::vec3(1.0f, 1.0f, 1.0f));
    addFloodLight("Flood Light (Double 2)", glm::vec3(-4.311410f, 2.936426f, -3.881279f), glm::quat(0.946713f,  0.024908f,  0.320907f, -0.011524f), 2.0f,      glm::vec3(0.45f, 0.78f, 1.0f));

    // Dedicated PCF compare sampler for dual raw + hardware-PCF binding of SpotShadow Tex2DArray
    rhi::SamplerDesc sampDesc{};
    sampDesc.minFilter = rhi::FilterMode::Linear;
    sampDesc.magFilter = rhi::FilterMode::Linear;
    sampDesc.addressU = rhi::AddressMode::ClampToEdge;
    sampDesc.addressV = rhi::AddressMode::ClampToEdge;
    sampDesc.compareEnable = true;
    sampDesc.compareOp = rhi::CompareOp::LessEqual;
    sampDesc.debugName = "Scene_SpotCompareSampler";
    m_spotCompareSampler = rhi::GetDevice().CreateSampler(sampDesc);

    // 1x1x1 D32F fallback so disabling all SpotLights never binds texture 0 to a shadow compare sampler
    rhi::TextureDesc dummySpotDesc{};
    dummySpotDesc.type = rhi::TextureType::Tex2DArray;
    dummySpotDesc.format = rhi::Format::D32F;
    dummySpotDesc.width = 1;
    dummySpotDesc.height = 1;
    dummySpotDesc.depthOrLayers = 1;
    dummySpotDesc.mipLevels = 1;
    dummySpotDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    dummySpotDesc.debugName = "Scene_DummySpotShadowDepth";
    m_dummySpotShadowDepth = rhi::GetDevice().CreateTexture(dummySpotDesc);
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

    // 4-Cascade CSM fitted to camera sub-frusta with texel snapping to prevent shimmering
    constexpr std::array<float, SURFACE_SHADOW_CASCADES> cascadeSplits = { 30.0f, 120.0f, 500.0f, 2500.0f };
    std::array<glm::mat4, SURFACE_SHADOW_CASCADES> surfaceShadowMatrices{};
    std::array<float, SURFACE_SHADOW_CASCADES> surfaceShadowTexelSizes{};
    std::array<float, SURFACE_SHADOW_CASCADES> surfaceShadowDepthRanges{};

    const glm::mat4 camProj = camera.GetProjection();
    const float aspect = (glm::abs(camProj[0][0]) > 1e-6f) ? (camProj[1][1] / camProj[0][0]) : 1.0f;
    const glm::mat4 camView = camera.GetView();
    const float fovRad = glm::radians(camera.GetFov());

    float prevSplit = 0.1f;
    for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
        const float splitFar = cascadeSplits[c];
        const glm::mat4 subProj = glm::perspective(fovRad, aspect, prevSplit, splitFar);
        const glm::mat4 invSubVP = glm::inverse(subProj * camView);

        glm::vec3 frustumCorners[8];
        glm::vec3 frustumCenter(0.0f);
        int idx = 0;
        for (int x = 0; x < 2; ++x) {
            for (int y = 0; y < 2; ++y) {
                for (int z = 0; z < 2; ++z) {
                    const glm::vec4 pt = invSubVP * glm::vec4(2.0f * x - 1.0f, 2.0f * y - 1.0f, 2.0f * z - 1.0f, 1.0f);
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

        const float zBackPull = 2000.0f;
        const glm::mat4 lightView = glm::lookAt(frustumCenter + sunDirection * (cascadeRadius + zBackPull), frustumCenter, shadowUp);
        glm::vec4 centerLS = lightView * glm::vec4(frustumCenter, 1.0f);
        centerLS.x = glm::floor(centerLS.x / texelWorldSize) * texelWorldSize;
        centerLS.y = glm::floor(centerLS.y / texelWorldSize) * texelWorldSize;

        const float cascadeNear = 0.1f;
        const float cascadeFar = zBackPull + cascadeRadius * 2.0f + 500.0f;
        surfaceShadowDepthRanges[c] = cascadeFar - cascadeNear;
        const glm::mat4 lightProj = glm::ortho(
            centerLS.x - cascadeRadius, centerLS.x + cascadeRadius,
            centerLS.y - cascadeRadius, centerLS.y + cascadeRadius,
            cascadeNear, cascadeFar
        );
        surfaceShadowMatrices[c] = lightProj * lightView;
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

    graph.AddPass(
        "Shadow/SunTerrain",
        [&](rg::RenderGraphBuilder& builder) {
            builder.SetDepthTarget(rgTerrainShadow, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [this, shadowViewProjection](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, true, 2.0f, 4.0f });
            cmd.SetScissor(false);

            shadowShader.use();
            shadowShader.setVec4("spotEmitter", glm::vec4(0.0f));
            shadowShader.setMat4("shadowViewProjection", shadowViewProjection);
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(shadowShader);
            }
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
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
            [this, cascadeVP](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
                cmd.SetBlendState({ false });
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, true, 2.0f, 4.0f });
                cmd.SetScissor(false);

                shadowShader.use();
                shadowShader.setVec4("spotEmitter", glm::vec4(0.0f));
                shadowShader.setMat4("shadowViewProjection", cascadeVP);
                for (const auto& object : game_objects) {
                    if (object->GetName() == "cloudVolume") continue;
                    object->Draw(shadowShader);
                }
                cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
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
    const rg::RGTextureHandle rgSpotShadow = graph.CreateTexture("SpotShadow", spotDesc);

    std::array<glm::mat4, MAX_SPOT_LIGHTS> spotShadowMatrices = { glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    std::array<glm::vec4, MAX_SPOT_LIGHTS> spotShadowParams{};
    int activeSpotCount = 0;
    int penumbraLayer = -1;
    const float emitterRadius = 0.5f * glm::length(floodParentRot[0]);

    for (int i = 0; i < static_cast<int>(pointLights.size()) && i < MAX_SPOT_LIGHTS; ++i) {
        const PointLight& pl = pointLights[i];
        const std::string passName = "Shadow/Spot" + std::to_string(i);

        if (pl.enabled && pl.intensity > 0.0f && activeSpotCount < MAX_SPOT_LIGHTS) {
            const uint32_t slot = static_cast<uint32_t>(activeSpotCount);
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

            const glm::mat4 spotVP = spotProj * spotView;
            const glm::vec4 spotEmitter(pl.position, emitterRadius);
            spotShadowMatrices[activeSpotCount] = spotVP;
            spotShadowParams[activeSpotCount] = glm::vec4(spotNear, spotFar, pl.width, pl.height);
            ++activeSpotCount;

            graph.AddPass(
                passName.c_str(),
                [&](rg::RenderGraphBuilder& builder) {
                    builder.SetDepthTarget(rgSpotShadow, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store, 0, slot, true);
                },
                [this, spotVP, spotEmitter](const rg::RenderGraphContext& ctx) {
                    rhi::RHICommandList& cmd = ctx.GetCommandList();
                    cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
                    cmd.SetBlendState({ false });
                    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, true, 2.0f, 4.0f });
                    cmd.SetScissor(false);

                    shadowShader.use();
                    shadowShader.setMat4("shadowViewProjection", spotVP);
                    shadowShader.setVec4("spotEmitter", spotEmitter);
                    for (const auto& object : game_objects) {
                        if (object->GetName() == "cloudVolume") continue;
                        object->Draw(shadowShader);
                    }
                    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
                }
            );
        } else {
            // Register disabled spotlight shadow pass against an unreferenced target so Dead-Pass Culling culls it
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

    // =========================================================================
    // Pass Group 2: Persistent Imports & One-time / On-dirty Sky IBL Table
    // =========================================================================
    rg::RGTextureHandle rgTransLUT{};
    rg::RGTextureHandle rgSkyViewLUT{};
    atmosphere->ImportLUTs(graph, rgTransLUT, rgSkyViewLUT);

    const bool iblWasDirty = ibl.IsSkyTableDirty();
    rg::RGTextureHandle rgSkyIrradiance{};
    rg::RGTextureHandle rgSkyPrefilter{};
    ibl.AddSkyAtmosphereTablePass(
        graph,
        *atmosphere,
        sunLight,
        camera,
        rgTransLUT,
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
    // (Separated onto transient ScenePreDepth so disabling GTAO + ContactShadows
    //  culls DepthPrePass + all 3 GTAO passes and frees ScenePreDepth!)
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
    graph.AddPass(
        "Scene/DepthPrePass",
        [&](rg::RenderGraphBuilder& builder) {
            builder.SetDepthTarget(rgScenePreDepth, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [this, &camera](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            cmd.SetColorWriteMask({ false, false, false, false });
            cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetScissor(false);

            depthPrepassShader.use();
            depthPrepassShader.setMat4("view", camera.GetView());
            depthPrepassShader.setMat4("projection", camera.GetProjection());
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(depthPrepassShader);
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
    atmosphere->AddLUTPasses(graph, sunLight, observerHeight, /*forceRefresh=*/iblWasDirty, rgTransLUT, rgSkyViewLUT);

    const rg::RGTextureHandle rgAerialPerspective = atmosphere->AddAerialPerspectivePass(
        graph,
        camera,
        sunLight,
        rgTransLUT,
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

    const std::vector<PointLight> capturedPointLights = pointLights;

    graph.AddPass(
        "Scene/MainHDR",
        [&](rg::RenderGraphBuilder& builder) {
            if (rgTransLUT.IsValid()) builder.Read(rgTransLUT);
            if (rgSkyViewLUT.IsValid()) builder.Read(rgSkyViewLUT);
            if (rgSkyIrradiance.IsValid()) builder.Read(rgSkyIrradiance);
            if (rgSkyPrefilter.IsValid()) builder.Read(rgSkyPrefilter);
            builder.Read(rgTerrainShadow);
            builder.Read(rgSurfaceCSM);
            if (activeSpotCount > 0) builder.Read(rgSpotShadow);
            if (hasCloudShadow && rgCloudCSM.IsValid()) builder.Read(rgCloudCSM);
            if (wantGTAO) builder.Read(rgGTAO);
            if (wantAerialPerspective) builder.Read(rgAerialPerspective);

            builder.SetColorTarget(rgSceneColorHDR, rhi::LoadOp::Clear, { 0.0f, 0.0f, 0.0f, 1.0f });
            builder.SetDepthTarget(rgSceneDepth, rhi::LoadOp::Clear, 1.0f, rhi::StoreOp::Store);
        },
        [=, &camera](const rg::RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();

            const rhi::TextureHandle terrainShadowRhi = ctx.GetTexture(rgTerrainShadow);
            const rhi::TextureHandle surfaceCSMRhi = ctx.GetTexture(rgSurfaceCSM);
            const rhi::TextureHandle spotShadowRhi = (activeSpotCount > 0) ? ctx.GetTexture(rgSpotShadow) : rhi::TextureHandle{};
            const rhi::TextureHandle cloudCSMRhi = (hasCloudShadow && rgCloudCSM.IsValid()) ? ctx.GetTexture(rgCloudCSM) : rhi::TextureHandle{};
            const rhi::TextureHandle gtaoRhi = wantGTAO ? ctx.GetTexture(rgGTAO) : rhi::TextureHandle{};
            const rhi::TextureHandle aerialRhi = wantAerialPerspective ? ctx.GetTexture(rgAerialPerspective) : rhi::TextureHandle{};

            atmosphere->RecordSkyDraw(
                camera,
                sunLight,
                true,
                true,
                terrainShadowRhi,
                shadowViewProjection,
                cloudCSMRhi,
                hasCloudShadow,
                cloudShadowVPs.data(),
                cloudDepthRange,
                cloudShadowStrength
            );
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

            for (Shader* shader : { &terrain->terrainShader, &testShader }) {
                shader->use();
                shader->setInt("frameIndex", currentFrameIndex);
                shader->setBool("useGTAO", gtao.enabled && gtaoRhi.IsValid());
                shader->setBool("useContactShadows", gtao.enableContactShadows && gtaoRhi.IsValid() && sunDirection.y > 0.02f);
                shader->setBool("gtaoMultiBounce", gtao.multiBounce);
                shader->setBool("gtaoDebugView", gtao.debugView && gtao.enabled && gtaoRhi.IsValid());
                shader->setVec2("gtaoViewportSize", glm::vec2(static_cast<float>(targetWidth), static_cast<float>(targetHeight)));
                shader->setInt("gtaoTexture", static_cast<int>(ShaderBindings::MainPass::kGTAO));
                shader->setBool("useSurfaceShadow", true);
                shader->setBool("usePCSS", sunLight.usePCSS);
                shader->setFloat("pcssLightSize", sunLight.shadowLightSize);
                shader->setInt("surfaceShadowMap", static_cast<int>(ShaderBindings::MainPass::kSurfaceShadowCSM));
                for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
                    const std::string idxStr = std::to_string(c);
                    shader->setMat4("surfaceShadowViewProjections[" + idxStr + "]", surfaceShadowMatrices[c]);
                    shader->setFloat("surfaceShadowSplits[" + idxStr + "]", cascadeSplits[c]);
                    shader->setFloat("surfaceShadowTexelSizes[" + idxStr + "]", surfaceShadowTexelSizes[c]);
                    shader->setFloat("surfaceShadowDepthRanges[" + idxStr + "]", surfaceShadowDepthRanges[c]);
                }
                volumetric_cloud->BindAnalyticShadowUniforms(*shader, sunLight);

                int activePointLights = 0;
                for (const PointLight& pl : capturedPointLights) {
                    if (!pl.enabled || pl.intensity <= 0.0f || activePointLights >= MAX_SPOT_LIGHTS) continue;
                    const std::string idx = std::to_string(activePointLights);
                    glm::vec3 corners[4];
                    pl.GetCorners(corners);
                    for (int k = 0; k < 4; ++k) {
                        shader->setVec3("pointLightCorners[" + std::to_string(activePointLights * 4 + k) + "]", corners[k]);
                    }
                    const float tanX = glm::tan(glm::radians(glm::clamp(pl.barnAngleX, 1.0f, 85.0f)));
                    const float tanY = glm::tan(glm::radians(glm::clamp(pl.barnAngleY, 1.0f, 85.0f)));
                    shader->setVec3("pointLightPositions[" + idx + "]", pl.position);
                    shader->setVec3("pointLightRights[" + idx + "]", glm::normalize(pl.right));
                    shader->setVec3("pointLightUps[" + idx + "]", glm::normalize(pl.up));
                    shader->setVec3("pointLightDirections[" + idx + "]", glm::normalize(pl.direction));
                    shader->setVec3("pointLightBarnTan[" + idx + "]", glm::vec3(tanX, tanY, glm::clamp(pl.barnSoftness, 0.01f, 0.95f)));
                    shader->setVec3("pointLightColors[" + idx + "]", pl.color);
                    shader->setFloat("pointLightIntensities[" + idx + "]", pl.intensity);
                    shader->setFloat("pointLightRanges[" + idx + "]", pl.range);
                    shader->setMat4("spotShadowViewProjections[" + idx + "]", spotShadowMatrices[activePointLights]);
                    shader->setVec4("spotShadowParams[" + idx + "]", spotShadowParams[activePointLights]);
                    ++activePointLights;
                }
                shader->setInt("pointLightCount", activePointLights);
                shader->setBool("useSpotShadows", activePointLights > 0 && spotShadowRhi.IsValid());
                shader->setInt("spotShadowMap", static_cast<int>(ShaderBindings::MainPass::kSpotShadowRaw));
                shader->setInt("spotShadowCompare", static_cast<int>(ShaderBindings::MainPass::kSpotShadowCompare));
                shader->setInt("penumbraLayer", penumbraLayer);
            }

            const rhi::TextureHandle boundSpotRhi = spotShadowRhi.IsValid() ? spotShadowRhi : m_dummySpotShadowDepth;
            cmd.BindTexture(ShaderBindings::MainPass::kSpotShadowRaw, boundSpotRhi);
            cmd.BindTexture(ShaderBindings::MainPass::kSpotShadowCompare, boundSpotRhi, m_spotCompareSampler);
            cmd.BindTexture(ShaderBindings::MainPass::kSurfaceShadowCSM, surfaceCSMRhi);
            cmd.BindTexture(ShaderBindings::MainPass::kGTAO, gtaoRhi);

            terrain->Render(camera, ibl, *atmosphere, sunLight, aerialRhi);

            testShader.use();
            testShader.setMat4("view", camera.GetView());
            testShader.setMat4("projection", camera.GetProjection());
            testShader.setVec3("viewPos", camera.GetPosition());
            testShader.setBool("outputLinear", true);

            testShader.setBool("useDirectionalLight", true);
            testShader.setVec3("sunDirection", sunDirection);
            testShader.setVec3("light.intensity", sunLight.GetActiveRadiance());
            testShader.setFloat("groundIntersectionAngle", sunLight.groundIntersectionAngle);

            testShader.setMat3("environmentRotation", glm::mat3(1.0f));
            ibl.Bind(testShader, sunLight);
            testShader.setBool("useAerialPerspective", wantAerialPerspective && aerialRhi.IsValid());
            testShader.setVec3("aerialPerspectiveViewportSize", glm::vec3(static_cast<float>(targetWidth), static_cast<float>(targetHeight), 0.0f));
            testShader.setFloat("aerialPerspectiveMaxDistance", atmosphere->parameters.aerialPerspectiveMaxDistance);
            testShader.setFloat("aerialPerspectiveDistanceScale", atmosphere->parameters.objectAerialPerspectiveDistanceScale);
            testShader.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere->parameters.aerialPerspectiveSize, 1));
            testShader.setInt("aerialPerspectiveVolume", static_cast<int>(ShaderBindings::MainPass::kAerialPerspective));
            if (wantAerialPerspective && aerialRhi.IsValid()) {
                cmd.BindTexture(ShaderBindings::MainPass::kAerialPerspective, aerialRhi);
            }

            for (const auto& object : game_objects) {
                if (object.get() == terrain->GetGameObject()) continue;
                if (object->GetName() == "cloudVolume") continue;
                object->Draw();
            }
            cmd.UnbindTexture(ShaderBindings::MainPass::kSpotShadowCompare);

            if (penumbraLayer < 0) {
                volumetric_cloud->RecordCloudDraw(camera, sunLight, *atmosphere, ibl, aerialRhi, true, true);
            }
        }
    );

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
            pointLights,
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
        if (m_spotCompareSampler) device.DestroySampler(m_spotCompareSampler);
        if (m_dummySpotShadowDepth) device.DestroyTexture(m_dummySpotShadowDepth);
    }
    m_spotCompareSampler = {};
    m_dummySpotShadowDepth = {};

    gtao.Unload();
    ibl.Unload();
    if (volumetric_cloud) volumetric_cloud->Unload();
    if (atmosphere) atmosphere->Unload();
    Clear();
    if (terrain) terrain->Unload();
}

GameObject& Scene::AddGameObject(std::string name, Model* model, Shader* shader) {
    game_objects.push_back(std::make_unique<GameObject>(next_id++, std::move(name), model, shader));
    return *game_objects.back();
}

GameObject* Scene::GetSelected() {
    for (auto& gameObject : game_objects) if (gameObject->GetID() == selected_id) return gameObject.get();
    return nullptr;
}

void Scene::RenderEditor(Editor& editor) {
    if (editor.BeginSunLight(sunLight)) atmosphere->MarkParametersDirty();
    editor.BeginPointLights(pointLights, penumbraLight);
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

SkyAtmosphere& Scene::GetAtmosphere() { return *atmosphere; }

const SkyAtmosphere& Scene::GetAtmosphere() const { return *atmosphere; }

VolumetricCloud& Scene::GetVolumetricCloud() { return *volumetric_cloud; }

const VolumetricCloud& Scene::GetVolumetricCloud() const { return *volumetric_cloud; }
