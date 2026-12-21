#include "scene/Scene.h"

#include <algorithm>
#include <limits>
#include <glm/gtc/quaternion.hpp>

#include "components/SkyAtmosphere.h"
#include "components/Terrain.h"
#include "components/VolumetricCloud.h"
#include "core/Editor.h"
#include "core/Viewport.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "renderer/Model.h"
#include "renderer/Shader.h"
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

    rhi::RHIDevice& device = rhi::GetDevice();

    // 1) Terrain / volume directional shadow texture (hardware PCF compare)
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::D32F;
        desc.width = static_cast<uint32_t>(shadowSize);
        desc.height = static_cast<uint32_t>(shadowSize);
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.compareEnable = true;
        desc.defaultSampler.compareOp = rhi::CompareOp::LessEqual;
        desc.debugName = "Scene_TerrainShadow2D";
        m_shadowTexture = device.CreateTexture(desc);
    }

    // 2) 4-Cascade Surface CSM raw depth array
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2DArray;
        desc.format = rhi::Format::D32F;
        desc.width = static_cast<uint32_t>(surfaceShadowSize);
        desc.height = static_cast<uint32_t>(surfaceShadowSize);
        desc.depthOrLayers = SURFACE_SHADOW_CASCADES;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
        desc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.compareEnable = false;
        desc.debugName = "Scene_SurfaceShadowCSM4";
        m_surfaceShadowTexture = device.CreateTexture(desc);
    }

    // 3) Spot light raw depth array + dedicated PCF compare sampler
    {
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2DArray;
        desc.format = rhi::Format::D32F;
        desc.width = static_cast<uint32_t>(spotShadowSize);
        desc.height = static_cast<uint32_t>(spotShadowSize);
        desc.depthOrLayers = MAX_SPOT_LIGHTS;
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
        desc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.compareEnable = false;
        desc.debugName = "Scene_SpotShadowArray";
        m_spotShadowTexture = device.CreateTexture(desc);
    }

    {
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
}

void Scene::Render(Camera& camera, RenderProfiler& profiler, Viewport& targetViewport) {
    const int vpWidth = static_cast<int>(targetViewport.GetWidth());
    const int vpHeight = static_cast<int>(targetViewport.GetHeight());
    if (vpWidth <= 0 || vpHeight <= 0) return;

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
    shadowCenter /= float(shadowCorners.size());

    float shadowRadius = 1.0f;
    for (const glm::vec3& corner : shadowCorners) shadowRadius = glm::max(shadowRadius, glm::length(corner - shadowCenter));

    const float shadowMargin = glm::max(shadowRadius * 0.01f, 1.0f);
    const glm::vec3 sunDirection = glm::normalize(sunLight.GetActiveDirection());
    const glm::vec3 shadowUp = glm::abs(sunDirection.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 shadowView = glm::lookAt(shadowCenter + sunDirection * (shadowRadius + shadowMargin + 1.0f), shadowCenter, shadowUp);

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
    const float cascadeSplits[SURFACE_SHADOW_CASCADES] = { 30.0f, 120.0f, 500.0f, 2500.0f };
    glm::mat4 surfaceShadowMatrices[SURFACE_SHADOW_CASCADES];
    float surfaceShadowTexelSizes[SURFACE_SHADOW_CASCADES] = {};
    float surfaceShadowDepthRanges[SURFACE_SHADOW_CASCADES] = {};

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

        const float texelWorldSize = (cascadeRadius * 2.0f) / float(surfaceShadowSize);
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

    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::RHICommandList& cmd = device.GetImmediateCommandList();

    // Update flood lights from parent object's live transform/rotation matrix
    const glm::mat4 floodParentModel = testObject ? testObject->GetTransform().GetModelMatrix() : glm::mat4(1.0f);
    const glm::mat3 floodParentRot = glm::mat3(floodParentModel);
    glm::mat4 spotShadowMatrices[MAX_SPOT_LIGHTS] = { glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    int activeSpotCount = 0;
    for (PointLight& pl : pointLights) {
        pl.position = glm::vec3(floodParentModel * glm::vec4(pl.localPosition, 1.0f));
        pl.right = glm::normalize(floodParentRot * pl.localRight);
        pl.up = glm::normalize(floodParentRot * pl.localUp);
        pl.direction = glm::normalize(floodParentRot * pl.localDirection);
    }

    // =========================================================================
    // Pass Group 1: Shadow Maps (Terrain 2D + Surface 4-Cascade CSM + Spot Lights)
    // =========================================================================
    int penumbraLayer = -1;
    glm::vec4 spotShadowParams[MAX_SPOT_LIGHTS] = {};
    {
        rhi::ScopedDebugLabel shadowLabel(cmd, "Scene/ShadowMaps");
        cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
        cmd.SetBlendState({ false });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, /*polygonOffsetEnable=*/true, 2.0f, 4.0f });
        cmd.SetScissor(false);

        // 1a) Terrain volume directional shadow
        {
            rhi::RenderingAttachmentDesc depthAtt{};
            depthAtt.texture = m_shadowTexture;
            depthAtt.loadOp = rhi::LoadOp::Clear;
            depthAtt.storeOp = rhi::StoreOp::Store;
            depthAtt.clearDepth = 1.0f;

            rhi::RenderingInfo info{};
            info.renderArea = { 0, 0, static_cast<uint32_t>(shadowSize), static_cast<uint32_t>(shadowSize) };
            info.hasDepthAttachment = true;
            info.depthAttachment = depthAtt;

            cmd.BeginRendering(info);
            shadowShader.use();
            shadowShader.setVec4("spotEmitter", glm::vec4(0.0f));
            shadowShader.setMat4("shadowViewProjection", shadowViewProjection);
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(shadowShader);
            }
            cmd.EndRendering();
        }

        // 1b) 4-Cascade Surface CSM
        for (int shadowLayer = 0; shadowLayer < SURFACE_SHADOW_CASCADES; ++shadowLayer) {
            rhi::RenderingAttachmentDesc depthAtt{};
            depthAtt.texture = m_surfaceShadowTexture;
            depthAtt.mipLevel = 0;
            depthAtt.layerOrSlice = static_cast<uint32_t>(shadowLayer);
            depthAtt.bindLayer = true;
            depthAtt.loadOp = rhi::LoadOp::Clear;
            depthAtt.storeOp = rhi::StoreOp::Store;
            depthAtt.clearDepth = 1.0f;

            rhi::RenderingInfo info{};
            info.renderArea = { 0, 0, static_cast<uint32_t>(surfaceShadowSize), static_cast<uint32_t>(surfaceShadowSize) };
            info.hasDepthAttachment = true;
            info.depthAttachment = depthAtt;

            cmd.BeginRendering(info);
            shadowShader.use();
            shadowShader.setVec4("spotEmitter", glm::vec4(0.0f));
            shadowShader.setMat4("shadowViewProjection", surfaceShadowMatrices[shadowLayer]);
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(shadowShader);
            }
            cmd.EndRendering();
        }

        // 1c) Flood Spotlight perspective shadow maps
        for (int i = 0; i < int(pointLights.size()); ++i) {
            const PointLight& pl = pointLights[i];
            if (!pl.enabled || pl.intensity <= 0.0f || activeSpotCount >= MAX_SPOT_LIGHTS) continue;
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
            spotShadowParams[activeSpotCount] = glm::vec4(spotNear, spotFar, pl.width, pl.height);

            rhi::RenderingAttachmentDesc depthAtt{};
            depthAtt.texture = m_spotShadowTexture;
            depthAtt.mipLevel = 0;
            depthAtt.layerOrSlice = static_cast<uint32_t>(activeSpotCount);
            depthAtt.bindLayer = true;
            depthAtt.loadOp = rhi::LoadOp::Clear;
            depthAtt.storeOp = rhi::StoreOp::Store;
            depthAtt.clearDepth = 1.0f;

            rhi::RenderingInfo info{};
            info.renderArea = { 0, 0, static_cast<uint32_t>(spotShadowSize), static_cast<uint32_t>(spotShadowSize) };
            info.hasDepthAttachment = true;
            info.depthAttachment = depthAtt;

            cmd.BeginRendering(info);
            shadowShader.use();
            shadowShader.setMat4("shadowViewProjection", spotShadowMatrices[activeSpotCount]);
            shadowShader.setVec4("spotEmitter", glm::vec4(pl.position, 0.5f * glm::length(floodParentRot[0])));
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(shadowShader);
            }
            cmd.EndRendering();
            ++activeSpotCount;
        }

        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    }

    atmosphere->shadowTextureHandle = m_shadowTexture;
    atmosphere->shadowViewProjection = shadowViewProjection;

    // =========================================================================
    // Pass Group 2: One-time / On-dirty Sky Atmosphere IBL Table
    // =========================================================================
    if (ibl.IsSkyTableDirty()) {
        ibl.RenderSkyAtmosphereTable(*atmosphere, sunLight, camera, profiler);
    }

    // =========================================================================
    // Pass Group 3: Volumetric Cloud Shadow CSM
    // =========================================================================
    volumetric_cloud->RenderShadowMap(camera, sunLight, profiler);
    const bool hasCloudShadow = volumetric_cloud->IsCloudShadowActive();
    atmosphere->cloudShadowTextureHandle = hasCloudShadow ? volumetric_cloud->GetCloudShadowTextureHandle() : rhi::TextureHandle{};
    atmosphere->cloudShadowViewProjections[0] = volumetric_cloud->GetCloudShadowViewProjection(0);
    atmosphere->cloudShadowViewProjections[1] = volumetric_cloud->GetCloudShadowViewProjection(1);
    atmosphere->cloudShadowDepthRange = volumetric_cloud->GetCloudShadowDepthRange();
    atmosphere->cloudShadowStrength = hasCloudShadow ? volumetric_cloud->parameters.cloudShadowStrength : 0.0f;

    ++frameIndex;

    // =========================================================================
    // Pass Group 4: Depth Pre-Pass + Half-Res GTAO & Contact Shadows
    // =========================================================================
    const rhi::TextureHandle sceneDepthTex = targetViewport.GetDepthTexture();
    const bool runDepthEffects = (gtao.enabled || gtao.enableContactShadows) && sceneDepthTex.IsValid();
    rhi::TextureHandle gtaoTex{};
    if (runDepthEffects) {
        {
            A3_PROFILE_PASS(profiler, "Depth Pre-Pass");
            rhi::ScopedDebugLabel depthLabel(cmd, "Scene/DepthPrePass");

            rhi::RenderingInfo prepassInfo = targetViewport.MakeRenderingInfo(rhi::LoadOp::Clear, rhi::LoadOp::Clear, true);
            cmd.BeginRendering(prepassInfo);
            cmd.SetColorWriteMask({ false, false, false, false });
            cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });

            depthPrepassShader.use();
            depthPrepassShader.setMat4("view", camera.GetView());
            depthPrepassShader.setMat4("projection", camera.GetProjection());
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(depthPrepassShader);
            }
            cmd.SetColorWriteMask({ true, true, true, true });
            cmd.EndRendering();

            cmd.Barrier({
                sceneDepthTex,
                rhi::PipelineStage::LateFragmentTests,
                rhi::AccessFlags::DepthStencilWrite,
                rhi::PipelineStage::FragmentShader,
                rhi::AccessFlags::ShaderSampledRead,
                rhi::TextureLayout::General,
                rhi::TextureLayout::General
            });
        }

        const glm::vec3 viewSunDir = glm::normalize(glm::mat3(camera.GetView()) * sunDirection);
        gtaoTex = gtao.Render(sceneDepthTex, camera.GetProjection(), viewSunDir, vpWidth, vpHeight, frameIndex, profiler);
    }

    // =========================================================================
    // Pass Group 5: Offscreen Sky LUT Refresh & 32^3 Aerial Perspective Volume
    // =========================================================================
    atmosphere->RefreshLUTsIfDirty(sunLight);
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
    atmosphere->RenderAerialPerspectiveVolume(camera, sunLight);

    // =========================================================================
    // Pass Group 6: Main HDR Scene Pass (Sky -> Terrain -> PBR Objects -> Cloud)
    // =========================================================================
    {
        rhi::ScopedDebugLabel mainLabel(cmd, "Scene/MainHDRPass");
        // Depth is cleared fresh so the main pass renders cleanly with CompareOp::Less
        rhi::RenderingInfo mainPassInfo = targetViewport.MakeRenderingInfo(rhi::LoadOp::Clear, rhi::LoadOp::Clear, true);
        cmd.BeginRendering(mainPassInfo);

        RenderSky(camera, profiler, true, true);

        cmd.SetDepthState({ true, true, rhi::CompareOp::Less, false });
        cmd.SetBlendState({ false });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
        cmd.SetColorWriteMask({ true, true, true, true });

        for (Shader* shader : { &terrain->terrainShader, &testShader }) {
            shader->use();
            shader->setInt("frameIndex", frameIndex);
            shader->setBool("useGTAO", gtao.enabled && gtaoTex.IsValid());
            shader->setBool("useContactShadows", gtao.enableContactShadows && gtaoTex.IsValid() && sunDirection.y > 0.02f);
            shader->setBool("gtaoMultiBounce", gtao.multiBounce);
            shader->setBool("gtaoDebugView", gtao.debugView && gtao.enabled && gtaoTex.IsValid());
            shader->setVec2("gtaoViewportSize", glm::vec2(float(vpWidth), float(vpHeight)));
            shader->setInt("gtaoTexture", 17);
            shader->setBool("useSurfaceShadow", true);
            shader->setBool("usePCSS", sunLight.usePCSS);
            shader->setFloat("pcssLightSize", sunLight.shadowLightSize);
            shader->setInt("surfaceShadowMap", 13);
            for (int c = 0; c < SURFACE_SHADOW_CASCADES; ++c) {
                const std::string idxStr = std::to_string(c);
                shader->setMat4("surfaceShadowViewProjections[" + idxStr + "]", surfaceShadowMatrices[c]);
                shader->setFloat("surfaceShadowSplits[" + idxStr + "]", cascadeSplits[c]);
                shader->setFloat("surfaceShadowTexelSizes[" + idxStr + "]", surfaceShadowTexelSizes[c]);
                shader->setFloat("surfaceShadowDepthRanges[" + idxStr + "]", surfaceShadowDepthRanges[c]);
            }
            volumetric_cloud->BindAnalyticShadowUniforms(*shader, sunLight);

            int activePointLights = 0;
            for (const PointLight& pl : pointLights) {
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
            shader->setBool("useSpotShadows", activePointLights > 0 && m_spotShadowTexture.IsValid());
            shader->setInt("spotShadowMap", 7);
            shader->setInt("spotShadowCompare", 16);
            shader->setInt("penumbraLayer", penumbraLayer);
        }

        cmd.BindTexture(7, m_spotShadowTexture);
        cmd.BindTexture(16, m_spotShadowTexture, m_spotCompareSampler);
        cmd.BindTexture(13, m_surfaceShadowTexture);
        cmd.BindTexture(17, gtaoTex);

        terrain->Render(camera, ibl, *atmosphere, sunLight, profiler);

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
        testShader.setBool("useAerialPerspective", atmosphere->parameters.useAerialPerspective);
        testShader.setVec3("aerialPerspectiveViewportSize", glm::vec3(float(vpWidth), float(vpHeight), 0.0f));
        testShader.setFloat("aerialPerspectiveMaxDistance", atmosphere->parameters.aerialPerspectiveMaxDistance);
        testShader.setFloat("aerialPerspectiveDistanceScale", atmosphere->parameters.objectAerialPerspectiveDistanceScale);
        testShader.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere->parameters.aerialPerspectiveSize, 1));
        testShader.setInt("aerialPerspectiveVolume", 12);
        atmosphere->BindAerialPerspectiveVolume(12);

        for (const auto& object : game_objects) {
            if (object.get() == terrain->GetGameObject()) continue;
            if (object->GetName() == "cloudVolume") continue;
            object->Draw();
        }
        cmd.UnbindTexture(16);

        if (penumbraLayer < 0) {
            RenderCloud(camera, profiler, true, true);
        }

        cmd.EndRendering();
    }

    if (penumbraLayer >= 0) return;

    // =========================================================================
    // Pass Group 7: Volumetric God Rays (Half-Res Offscreen + HDR Composite)
    // =========================================================================
    volumetric_cloud->RenderGodRays(
        camera,
        sunLight,
        sceneDepthTex,
        m_shadowTexture,
        shadowViewProjection,
        pointLights,
        m_spotShadowTexture,
        spotShadowMatrices,
        profiler,
        targetViewport.GetColorTexture(),
        vpWidth,
        vpHeight
    );
}

void Scene::RenderSkyLight(Camera& camera, RenderProfiler& profiler, bool outputLinear) {
    A3_PROFILE_PASS(profiler, "SkyLight");
    RenderSky(camera, profiler, outputLinear, false);
    RenderCloud(camera, profiler, false, outputLinear);
}

void Scene::RenderSky(Camera& camera, RenderProfiler& profiler, bool outputLinear, bool useSceneShadow) {
    atmosphere->Render(camera, profiler, sunLight, outputLinear, useSceneShadow);
    const SkyAtmosphereParams& atmosphereParameters = atmosphere->parameters;
    if (const LUT* transmittanceLUT = atmosphere->GetTransmittanceLUT()) {
        const float observerHeight = atmosphereParameters.cameraHeight + camera.GetPosition().y;
        sunLight.UpdateColorFromTransmittanceLUT(
            *transmittanceLUT,
            observerHeight,
            atmosphereParameters.planetRadius,
            atmosphereParameters.atmosphereRadius
        );
    }
}

void Scene::RenderCloud(Camera& camera, RenderProfiler& profiler, bool useAerialPerspective, bool outputLinear) {
    volumetric_cloud->Render(camera, profiler, sunLight, *atmosphere, ibl, useAerialPerspective, outputLinear);
}

void Scene::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_shadowTexture) device.DestroyTexture(m_shadowTexture);
        if (m_surfaceShadowTexture) device.DestroyTexture(m_surfaceShadowTexture);
        if (m_spotShadowTexture) device.DestroyTexture(m_spotShadowTexture);
        if (m_spotCompareSampler) device.DestroySampler(m_spotCompareSampler);
    }
    m_shadowTexture = {};
    m_surfaceShadowTexture = {};
    m_spotShadowTexture = {};
    m_spotCompareSampler = {};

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
