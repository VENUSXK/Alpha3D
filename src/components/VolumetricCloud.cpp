#include "components/VolumetricCloud.h"

#include <glm/gtc/matrix_transform.hpp>

#include "components/PointLight.h"
#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "core/Editor.h"
#include "core/Time.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "renderer/Texture.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/GameObject.h"
#include "scene/Scene.h"
#include "utils/RenderProfiler.h"

void VolumetricCloud::updateVolumeTransform(const glm::vec3& scale,
                                            const glm::vec3& translation) {
    cloudVolume->GetTransform().SetScale(scale);
    cloudVolume->GetTransform().SetPosition(translation);
}

void VolumetricCloud::Load(Window&, Scene& scene) {
    cloudVolume = &scene.AddGameObject("cloudVolume", &cubeModel, &shader_volumetric_cloud);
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

    // 2-Cascade Beer Cloud Shadow Map (RGB16F array: frontDepth, meanExtinction, totalOpticalDepth)
    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::TextureDesc shadowDesc{};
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
    shadowDesc.debugName = "Cloud_ShadowCSM2";
    m_cloudShadowTexture = device.CreateTexture(shadowDesc);

    for (uint32_t cascade = 0; cascade < 2; ++cascade) {
        rhi::TextureViewDesc viewDesc{};
        viewDesc.texture = m_cloudShadowTexture;
        viewDesc.viewType = rhi::TextureType::Tex2D;
        viewDesc.baseMip = 0;
        viewDesc.mipCount = 1;
        viewDesc.baseLayer = cascade;
        viewDesc.layerCount = 1;
        viewDesc.debugName = cascade == 0 ? "Cloud_ShadowCascade0" : "Cloud_ShadowCascade1";
        m_cloudShadowCascadeViews[cascade] = device.CreateTextureView(viewDesc);
    }
}

void VolumetricCloud::RenderShadowMap(Camera& camera, const SunLight& sunLight, RenderProfiler& profiler) {
    cloudShadowValid = false;
    if (!loaded || !cloudVolume || !parameters.castCloudShadow || !m_cloudShadowTexture) return;

    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    if (sunDir.y <= 0.03f) return;

    A3_PROFILE_PASS(profiler, "Cloud Shadow Map (CSM)");

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "VolumetricCloud/ShadowCSM");

    const glm::vec3 shadowCenter(camera.GetPosition().x, parameters.cloudMapVolumeTranslation.y, camera.GetPosition().z);
    const glm::vec3 shadowUp = glm::abs(sunDir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const float cascadeExtents[2] = { 3500.0f, 16000.0f };
    const float lightDistance = 20000.0f;
    const float nearPlane = 100.0f;
    const float farPlane = 45000.0f;

    const glm::mat4 shadowView = glm::lookAt(shadowCenter + sunDir * lightDistance, shadowCenter, shadowUp);
    cloudShadowDepthRange = farPlane - nearPlane;

    cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
    cmd.SetBlendState({ false });
    cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetColorWriteMask({ true, true, true, true });
    cmd.SetScissor(false);
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.BindVertexBuffer(0, {});

    shader_cloud_shadow.use();
    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    shader_cloud_shadow.setMat4("model", model);
    shader_cloud_shadow.setMat4("inverseModel", glm::inverse(model));

    shader_cloud_shadow.setFloat("densityScale", parameters.densityScale);
    shader_cloud_shadow.setFloat("extinction", parameters.extinction);
    shader_cloud_shadow.setFloat("cloudOpacity", parameters.cloudOpacity);
    shader_cloud_shadow.setFloat("cloudTopOffset", parameters.cloudTopOffset);
    shader_cloud_shadow.setFloat("anvilBias", parameters.anvilBias);
    shader_cloud_shadow.setFloat("cloudCoverageBlend", parameters.cloudCoverageBlend);
    shader_cloud_shadow.setBool("animateCoverageBlend", parameters.animateCoverageBlend);
    shader_cloud_shadow.setFloat("coverageBlendAmplitude", parameters.coverageBlendAmplitude);
    shader_cloud_shadow.setFloat("coverageBlendSpeed", parameters.coverageBlendSpeed);

    shader_cloud_shadow.setBool("useLowFreqNoise", parameters.useLowFreqNoise);
    shader_cloud_shadow.setBool("useHeightProfile", parameters.useHeightProfile);
    shader_cloud_shadow.setBool("useBaseReduction", parameters.useBaseReduction);
    shader_cloud_shadow.setVec4("stratusProfile", parameters.stratusProfile);
    shader_cloud_shadow.setVec4("stratocumulusProfile", parameters.stratocumulusProfile);
    shader_cloud_shadow.setVec4("cumulusProfile", parameters.cumulusProfile);
    shader_cloud_shadow.setFloat("lowFreqNoiseScale", parameters.lowFreqNoiseScale);
    shader_cloud_shadow.setFloat("cloudMapScale", parameters.cloudMapScale);

    shader_cloud_shadow.setVec3("windDirection", parameters.windDirection);
    shader_cloud_shadow.setFloat("windSpeed", parameters.windSpeed);
    shader_cloud_shadow.setFloat("noiseSpeed", parameters.noiseSpeed);
    shader_cloud_shadow.setFloat("time", Time::Now());

    shader_cloud_shadow.setInt("lowFreqNoiseTex", 0);
    shader_cloud_shadow.setInt("cloudMapTex", 2);
    shader_cloud_shadow.setInt("heightTex", 3);

    cmd.BindTexture(0, m_lowFreqNoiseTex);
    cmd.BindTexture(2, m_cloudMapTex);
    cmd.BindTexture(3, m_heightTex);

    for (int cascade = 0; cascade < 2; ++cascade) {
        const float extent = cascadeExtents[cascade];
        const glm::mat4 shadowProj = glm::ortho(-extent, extent, -extent, extent, nearPlane, farPlane);
        cloudShadowViewProjections[cascade] = shadowProj * shadowView;

        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.view = m_cloudShadowCascadeViews[cascade];
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(cloudShadowSize), static_cast<uint32_t>(cloudShadowSize) };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        shader_cloud_shadow.setMat4("invCloudShadowViewProjection", glm::inverse(cloudShadowViewProjections[cascade]));
        cmd.Draw(3);
        cmd.EndRendering();
    }

    cmd.Barrier({
        m_cloudShadowTexture,
        rhi::PipelineStage::ColorAttachmentOutput,
        rhi::AccessFlags::ColorAttachmentWrite,
        rhi::PipelineStage::FragmentShader,
        rhi::AccessFlags::ShaderSampledRead,
        rhi::TextureLayout::General,
        rhi::TextureLayout::General
    });

    cloudShadowValid = true;
}

void VolumetricCloud::RenderGodRays(
    Camera& camera,
    const SunLight& sunLight,
    rhi::TextureHandle sceneDepthTexture,
    rhi::TextureHandle terrainShadowTexture,
    const glm::mat4& terrainShadowViewProjection,
    const std::vector<PointLight>& spotLights,
    rhi::TextureHandle spotShadowTexture,
    const glm::mat4* spotShadowMatrices,
    RenderProfiler& profiler,
    rhi::TextureHandle compositeTargetColor,
    int targetWidth,
    int targetHeight
) {
    if (!loaded || !parameters.enableGodRays) return;

    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const bool enableSunRays = sunDir.y > 0.03f && IsCloudShadowActive() && parameters.godRayDensity > 0.0f;

    int activeSpotCount = 0;
    for (const PointLight& pl : spotLights) {
        if (pl.enabled && pl.intensity > 0.0f && pl.beamStrength > 0.0f && activeSpotCount < 3) {
            ++activeSpotCount;
        }
    }
    if (!enableSunRays && activeSpotCount == 0) return;

    A3_PROFILE_PASS(profiler, "Volumetric God Rays");

    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::RHICommandList& cmd = device.GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "VolumetricCloud/GodRays");

    if (targetWidth <= 0 || targetHeight <= 0) {
        const rhi::ViewportState vp = cmd.GetViewport();
        targetWidth = static_cast<int>(vp.width);
        targetHeight = static_cast<int>(vp.height);
    }

    const int halfW = glm::max(targetWidth / 2, 1);
    const int halfH = glm::max(targetHeight / 2, 1);
    if (!m_godRayTexture || godRayWidth != halfW || godRayHeight != halfH) {
        if (m_godRayTexture) device.DestroyTexture(m_godRayTexture);
        godRayWidth = halfW;
        godRayHeight = halfH;

        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = rhi::Format::RGBA16F;
        desc.width = static_cast<uint32_t>(godRayWidth);
        desc.height = static_cast<uint32_t>(godRayHeight);
        desc.mipLevels = 1;
        desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
        desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
        desc.debugName = "Cloud_GodRaysHalf";
        m_godRayTexture = device.CreateTexture(desc);
    }

    // 1) Half-res 3D volumetric god ray integration
    {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = m_godRayTexture;
        colorAtt.loadOp = rhi::LoadOp::DontCare;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(godRayWidth), static_cast<uint32_t>(godRayHeight) };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
        cmd.SetBlendState({ false });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
        cmd.SetColorWriteMask({ true, true, true, true });
        cmd.SetScissor(false);
        cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
        cmd.BindVertexBuffer(0, {});

        shader_cloud_god_rays.use();
        shader_cloud_god_rays.setMat4("invProjection", glm::inverse(camera.GetProjection()));
        shader_cloud_god_rays.setMat4("invView", glm::inverse(camera.GetView()));
        shader_cloud_god_rays.setVec3("cameraPos", camera.GetPosition());

        shader_cloud_god_rays.setBool("enableSunGodRays", enableSunRays);
        shader_cloud_god_rays.setVec3("lightDirection", sunDir);
        shader_cloud_god_rays.setVec3("lightColor", sunLight.GetActiveColor());
        shader_cloud_god_rays.setFloat("lightIntensity", sunLight.GetActiveIntensity());

        shader_cloud_god_rays.setBool("hasSceneDepth", sceneDepthTexture.IsValid());
        shader_cloud_god_rays.setInt("sceneDepthTex", 0);
        cmd.BindTexture(0, sceneDepthTexture);

        shader_cloud_god_rays.setBool("useCloudShadow", enableSunRays);
        shader_cloud_god_rays.setInt("cloudShadowMap", 1);
        shader_cloud_god_rays.setMat4("cloudShadowViewProjections[0]", cloudShadowViewProjections[0]);
        shader_cloud_god_rays.setMat4("cloudShadowViewProjections[1]", cloudShadowViewProjections[1]);
        shader_cloud_god_rays.setFloat("cloudShadowDepthRange", cloudShadowDepthRange);
        shader_cloud_god_rays.setFloat("cloudShadowStrength", parameters.cloudShadowStrength);
        cmd.BindTexture(1, m_cloudShadowTexture);

        shader_cloud_god_rays.setBool("useTerrainVolumeShadow", enableSunRays && terrainShadowTexture.IsValid());
        shader_cloud_god_rays.setInt("terrainShadowMap", 2);
        shader_cloud_god_rays.setMat4("terrainShadowViewProjection", terrainShadowViewProjection);
        cmd.BindTexture(2, terrainShadowTexture);

        int spotIdx = 0;
        for (const PointLight& pl : spotLights) {
            if (!pl.enabled || pl.intensity <= 0.0f || spotIdx >= 3) continue;
            const std::string s = std::to_string(spotIdx);
            const float tanX = glm::tan(glm::radians(glm::clamp(pl.barnAngleX, 1.0f, 85.0f)));
            const float tanY = glm::tan(glm::radians(glm::clamp(pl.barnAngleY, 1.0f, 85.0f)));
            shader_cloud_god_rays.setVec3("spotLightPositions[" + s + "]", pl.position);
            shader_cloud_god_rays.setVec3("spotLightRights[" + s + "]", glm::normalize(pl.right));
            shader_cloud_god_rays.setVec3("spotLightUps[" + s + "]", glm::normalize(pl.up));
            shader_cloud_god_rays.setVec3("spotLightDirections[" + s + "]", glm::normalize(pl.direction));
            shader_cloud_god_rays.setVec3("spotLightBarnTan[" + s + "]", glm::vec3(tanX, tanY, glm::clamp(pl.barnSoftness, 0.01f, 0.95f)));
            shader_cloud_god_rays.setVec3("spotLightSizes[" + s + "]", glm::vec3(pl.width, pl.height, 0.0f));
            shader_cloud_god_rays.setVec3("spotLightColors[" + s + "]", pl.color);
            shader_cloud_god_rays.setFloat("spotLightIntensities[" + s + "]", pl.intensity * 250.0f);
            shader_cloud_god_rays.setFloat("spotLightRanges[" + s + "]", pl.range);
            shader_cloud_god_rays.setFloat("spotLightBeamStrengths[" + s + "]", pl.beamStrength);
            if (spotShadowMatrices) {
                shader_cloud_god_rays.setMat4("spotShadowViewProjections[" + s + "]", spotShadowMatrices[spotIdx]);
            }
            ++spotIdx;
        }
        shader_cloud_god_rays.setInt("spotLightCount", spotIdx);
        shader_cloud_god_rays.setBool("useSpotShadows", spotIdx > 0 && spotShadowTexture.IsValid() && spotShadowMatrices != nullptr);
        shader_cloud_god_rays.setInt("spotShadowMap", 3);
        cmd.BindTexture(3, spotShadowTexture);

        shader_cloud_god_rays.setFloat("godRayDensity", parameters.godRayDensity);
        shader_cloud_god_rays.setFloat("godRayAnisotropy", parameters.godRayAnisotropy);
        shader_cloud_god_rays.setFloat("godRayMaxDistance", parameters.godRayMaxDistance);
        shader_cloud_god_rays.setFloat("godRayHeightFalloff", parameters.godRayHeightFalloff);
        const float cloudBottomY = parameters.cloudMapVolumeTranslation.y - parameters.cloudMapVolumeScale.y * 0.5f;
        shader_cloud_god_rays.setFloat("cloudBottomY", cloudBottomY);
        shader_cloud_god_rays.setInt("frameIndex", godRayFrameIndex++);

        cmd.Draw(3);
        cmd.EndRendering();

        cmd.Barrier({
            m_godRayTexture,
            rhi::PipelineStage::ColorAttachmentOutput,
            rhi::AccessFlags::ColorAttachmentWrite,
            rhi::PipelineStage::FragmentShader,
            rhi::AccessFlags::ShaderSampledRead,
            rhi::TextureLayout::General,
            rhi::TextureLayout::General
        });
    }

    // 2) Composite back onto HDR target: final = inScatter + sceneColor * transmittance
    if (compositeTargetColor.IsValid()) {
        rhi::RenderingAttachmentDesc colorAtt{};
        colorAtt.texture = compositeTargetColor;
        colorAtt.loadOp = rhi::LoadOp::Load;
        colorAtt.storeOp = rhi::StoreOp::Store;

        rhi::RenderingInfo renderInfo{};
        renderInfo.renderArea = { 0, 0, static_cast<uint32_t>(targetWidth), static_cast<uint32_t>(targetHeight) };
        renderInfo.colorAttachments = { colorAtt };

        cmd.BeginRendering(renderInfo);
        cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
        cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::SrcAlpha, rhi::BlendFactor::One, rhi::BlendFactor::SrcAlpha });
        cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
        cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
        cmd.BindVertexBuffer(0, {});

        shader_cloud_god_rays_composite.use();
        shader_cloud_god_rays_composite.setInt("godRayTexture", 0);
        cmd.BindTexture(0, m_godRayTexture);
        cmd.Draw(3);
        cmd.EndRendering();
    }
}

void VolumetricCloud::Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, const SkyAtmosphere& atmosphere, const IBL& ibl, bool useAerialPerspective, bool outputLinear) {
    if (!loaded || !cloudVolume) return;

    A3_PROFILE_PASS(profiler, "Volumetric Cloud Cube");

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    rhi::ScopedDebugLabel label(cmd, "VolumetricCloud/Cube");

    shader_volumetric_cloud.use();

    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    const glm::mat4 inverseModel = glm::inverse(model);

    shader_volumetric_cloud.setMat4("model", model);
    shader_volumetric_cloud.setMat4("inverseModel", inverseModel);
    shader_volumetric_cloud.setMat4("view", camera.GetView());
    shader_volumetric_cloud.setMat4("projection", camera.GetProjection());
    shader_volumetric_cloud.setVec3("cameraPos", camera.GetPosition());

    const rhi::ViewportState vp = cmd.GetViewport();
    shader_volumetric_cloud.setVec4("viewportRect", glm::vec4(vp.x, vp.y, vp.width, vp.height));
    shader_volumetric_cloud.setMat4("invProjection", glm::inverse(camera.GetProjection()));
    shader_volumetric_cloud.setMat4("invView", glm::inverse(camera.GetView()));
    shader_volumetric_cloud.setBool("outputLinear", outputLinear);
    shader_volumetric_cloud.setFloat("exposure", atmosphere.parameters.exposure);
    shader_volumetric_cloud.setFloat("gamma", atmosphere.parameters.gamma);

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

    shader_volumetric_cloud.setVec3("lightDirection", lightDirection);
    shader_volumetric_cloud.setVec3("lightColor", cachedCloudSunColor);
    shader_volumetric_cloud.setFloat("groundIntersectionAngle", cloudGroundIntersectionAngle);
    shader_volumetric_cloud.setFloat("lightIntensity", sunLight.GetActiveIntensity() * parameters.sunLightMultiplier);
    shader_volumetric_cloud.setFloat("extinction", parameters.extinction);
    shader_volumetric_cloud.setFloat("cloudOpacity", parameters.cloudOpacity);

    shader_volumetric_cloud.setFloat("densityScale", parameters.densityScale);
    shader_volumetric_cloud.setFloat("anvilBias", parameters.anvilBias);
    shader_volumetric_cloud.setFloat("cloudCoverageBlend", parameters.cloudCoverageBlend);
    shader_volumetric_cloud.setBool("animateCoverageBlend", parameters.animateCoverageBlend);
    shader_volumetric_cloud.setFloat("coverageBlendAmplitude", parameters.coverageBlendAmplitude);
    shader_volumetric_cloud.setFloat("coverageBlendSpeed", parameters.coverageBlendSpeed);
    shader_volumetric_cloud.setFloat("cloudMapScale", parameters.cloudMapScale);

    shader_volumetric_cloud.setBool("useLowFreqNoise", parameters.useLowFreqNoise);
    shader_volumetric_cloud.setBool("useHighFreqNoise", parameters.useHighFreqNoise);
    shader_volumetric_cloud.setBool("useHeightProfile", parameters.useHeightProfile);
    shader_volumetric_cloud.setBool("useBaseReduction", parameters.useBaseReduction);
    shader_volumetric_cloud.setVec4("stratusProfile", parameters.stratusProfile);
    shader_volumetric_cloud.setVec4("stratocumulusProfile", parameters.stratocumulusProfile);
    shader_volumetric_cloud.setVec4("cumulusProfile", parameters.cumulusProfile);
    shader_volumetric_cloud.setFloat("lowFreqNoiseScale", parameters.lowFreqNoiseScale);
    shader_volumetric_cloud.setFloat("highFreqNoiseScale", parameters.highFreqNoiseScale);
    shader_volumetric_cloud.setFloat("erosionStrength", parameters.erosionStrength);

    shader_volumetric_cloud.setFloat("windSpeed", parameters.windSpeed);
    shader_volumetric_cloud.setFloat("noiseSpeed", parameters.noiseSpeed);
    shader_volumetric_cloud.setVec3("windDirection", parameters.windDirection);
    shader_volumetric_cloud.setFloat("time", Time::Now());
    shader_volumetric_cloud.setFloat("cloudTopOffset", parameters.cloudTopOffset);

    shader_volumetric_cloud.setInt("primarySteps", parameters.primarySteps);
    shader_volumetric_cloud.setInt("lightSteps", parameters.lightSteps);
    shader_volumetric_cloud.setFloat("rayJitterStrength", parameters.rayJitterStrength);
    shader_volumetric_cloud.setInt("frameIndex", cloudFrameIndex++);
    shader_volumetric_cloud.setFloat("transmittanceCutoff", parameters.transmittanceCutoff);
    shader_volumetric_cloud.setFloat("phaseG", parameters.phaseG);
    shader_volumetric_cloud.setFloat("silverIntensity", parameters.silverIntensity);
    shader_volumetric_cloud.setFloat("silverSpread", parameters.silverSpread);
    shader_volumetric_cloud.setInt("multiScatterOctaves", parameters.multiScatterOctaves);
    shader_volumetric_cloud.setFloat("multiScatterAttenuation", parameters.multiScatterAttenuation);
    shader_volumetric_cloud.setFloat("multiScatterExtinction", parameters.multiScatterExtinction);
    shader_volumetric_cloud.setFloat("multiScatterEccentricity", parameters.multiScatterEccentricity);
    shader_volumetric_cloud.setFloat("heightExponentTop", parameters.heightExponentTop);
    shader_volumetric_cloud.setBool("useVerticalProbability", parameters.useVerticalProbability);
    shader_volumetric_cloud.setFloat("lightingDensityLodScale", parameters.lightingDensityLodScale);

    const bool applyAerialPerspective = useAerialPerspective && atmosphere.parameters.useAerialPerspective;
    shader_volumetric_cloud.setBool("useAerialPerspective", applyAerialPerspective);
    shader_volumetric_cloud.setFloat("aerialPerspectiveMaxDistance", atmosphere.parameters.aerialPerspectiveMaxDistance);
    shader_volumetric_cloud.setFloat("aerialPerspectiveDistanceScale", parameters.aerialPerspectiveDistanceScale);
    shader_volumetric_cloud.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere.parameters.aerialPerspectiveSize, 1));
    shader_volumetric_cloud.setInt("aerialPerspectiveVolume", 4);

    const bool hasSkyIBL = ibl.skyIrradianceArray.IsValid();
    const float activeLat = sunLight.GetActiveLatitude();
    const float skySlice = IBL::LatitudeToSlice(activeLat);
    const float skySlice0 = glm::floor(skySlice);
    const float skySlice1 = glm::min(skySlice0 + 1.0f, static_cast<float>(IBL::SKY_IBL_SLICES - 1));
    const float skySliceBlend = skySlice - skySlice0;
    const float activeHorizonFade = glm::smoothstep(-6.0f, -2.0f, activeLat);
    const glm::vec3 cloudSkyIblScale = activeTint * (sunLight.GetActiveIntensity() * 0.1f * activeHorizonFade);
    shader_volumetric_cloud.setBool("useSkyIBL", hasSkyIBL);
    shader_volumetric_cloud.setFloat("skyIblSlice0", skySlice0);
    shader_volumetric_cloud.setFloat("skyIblSlice1", skySlice1);
    shader_volumetric_cloud.setFloat("skyIblBlend", skySliceBlend);
    shader_volumetric_cloud.setVec3("skyIblScale", cloudSkyIblScale);
    shader_volumetric_cloud.setInt("skyIrradianceArray", 5);

    shader_volumetric_cloud.setInt("lowFreqNoiseTex", 0);
    shader_volumetric_cloud.setInt("highFreqNoiseTex", 1);
    shader_volumetric_cloud.setInt("cloudMapTex", 2);
    shader_volumetric_cloud.setInt("heightTex", 3);

    cmd.BindTexture(0, m_lowFreqNoiseTex);
    cmd.BindTexture(1, m_highFreqNoiseTex);
    cmd.BindTexture(2, m_cloudMapTex);
    cmd.BindTexture(3, m_heightTex);
    if (applyAerialPerspective) atmosphere.BindAerialPerspectiveVolume(4);
    if (hasSkyIBL) ibl.BindSkyIrradianceArray(5);

    const glm::vec3 localCameraPos = glm::vec3(
        inverseModel * glm::vec4(camera.GetPosition(), 1.0f)
    );
    constexpr float epsilon = 0.0001f;
    const bool cameraInsideVolume =
        localCameraPos.x >= -0.5f - epsilon && localCameraPos.x <= 0.5f + epsilon &&
        localCameraPos.y >= -0.5f - epsilon && localCameraPos.y <= 0.5f + epsilon &&
        localCameraPos.z >= -0.5f - epsilon && localCameraPos.z <= 0.5f + epsilon;

    cmd.SetDepthState({ true, false, rhi::CompareOp::LessEqual, /*depthClampEnable=*/true });
    cmd.SetRasterState({ cameraInsideVolume ? rhi::CullMode::Front : rhi::CullMode::Back, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
    cmd.SetBlendState({ true, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha, rhi::BlendFactor::One, rhi::BlendFactor::OneMinusSrcAlpha });

    cloudVolume->Draw();
}

void VolumetricCloud::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (rhi::TextureViewHandle& v : m_cloudShadowCascadeViews) {
            if (v) device.DestroyTextureView(v);
            v = {};
        }
        if (m_lowFreqNoiseTex) device.DestroyTexture(m_lowFreqNoiseTex);
        if (m_highFreqNoiseTex) device.DestroyTexture(m_highFreqNoiseTex);
        if (m_cloudMapTex) device.DestroyTexture(m_cloudMapTex);
        if (m_heightTex) device.DestroyTexture(m_heightTex);
        if (m_cloudShadowTexture) device.DestroyTexture(m_cloudShadowTexture);
        if (m_godRayTexture) device.DestroyTexture(m_godRayTexture);
    }

    m_lowFreqNoiseTex = {};
    m_highFreqNoiseTex = {};
    m_cloudMapTex = {};
    m_heightTex = {};
    m_cloudShadowTexture = {};
    m_cloudShadowCascadeViews[0] = {};
    m_cloudShadowCascadeViews[1] = {};
    m_godRayTexture = {};
    godRayWidth = 0;
    godRayHeight = 0;
    cloudShadowValid = false;
    cloudVolume = nullptr;
    loaded = false;
}

void VolumetricCloud::BindAnalyticShadowUniforms(Shader& shader, const SunLight& sunLight) const {
    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    const bool active = loaded && cloudVolume != nullptr && parameters.castCloudShadow && parameters.cloudShadowStrength > 0.0f && sunDir.y > 0.03f;

    shader.use();
    shader.setBool("useAnalyticCloudShadow", active);
    shader.setFloat("cloudShadowStrength", parameters.cloudShadowStrength);
    shader.setFloat("cloudGroundShadowScale", parameters.cloudGroundShadowScale);
    shader.setFloat("cloudGroundShadowThreshold", parameters.cloudGroundShadowThreshold);
    shader.setFloat("cloudGroundShadowMin", parameters.cloudGroundShadowMin);
    shader.setInt("cloudLowFreqNoiseTex", 11);
    shader.setInt("cloudMapTex", 14);
    shader.setInt("cloudHeightTex", 15);
    if (!active) return;

    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    shader.setVec3("cloudShadowSunDir", sunDir);
    shader.setMat4("cloudVolumeInverseModel", glm::inverse(model));
    shader.setFloat("cloudVolumeCenterY", parameters.cloudMapVolumeTranslation.y);
    shader.setFloat("cloudVolumeHeight", parameters.cloudMapVolumeScale.y);
    shader.setFloat("cloudEffectiveExtinction", parameters.extinction * parameters.densityScale * glm::clamp(parameters.cloudOpacity, 0.0f, 1.0f));
    shader.setFloat("cloudTopOffset", parameters.cloudTopOffset);
    shader.setFloat("cloudAnvilBias", parameters.anvilBias);
    shader.setFloat("cloudCoverageBlend", parameters.cloudCoverageBlend);
    shader.setBool("cloudAnimateCoverageBlend", parameters.animateCoverageBlend);
    shader.setFloat("cloudCoverageBlendAmplitude", parameters.coverageBlendAmplitude);
    shader.setFloat("cloudCoverageBlendSpeed", parameters.coverageBlendSpeed);
    shader.setBool("cloudUseLowFreqNoise", parameters.useLowFreqNoise);
    shader.setBool("cloudUseHeightProfile", parameters.useHeightProfile);
    shader.setBool("cloudUseBaseReduction", parameters.useBaseReduction);
    shader.setVec4("cloudStratusProfile", parameters.stratusProfile);
    shader.setVec4("cloudStratocumulusProfile", parameters.stratocumulusProfile);
    shader.setVec4("cloudCumulusProfile", parameters.cumulusProfile);
    shader.setFloat("cloudLowFreqNoiseScale", parameters.lowFreqNoiseScale);
    shader.setFloat("cloudMapScale", parameters.cloudMapScale);
    shader.setVec3("cloudWindDirection", parameters.windDirection);
    shader.setFloat("cloudWindSpeed", parameters.windSpeed);
    shader.setFloat("cloudNoiseSpeed", parameters.noiseSpeed);
    shader.setFloat("cloudTime", Time::Now());

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindTexture(11, m_lowFreqNoiseTex);
    cmd.BindTexture(14, m_cloudMapTex);
    cmd.BindTexture(15, m_heightTex);
}

void VolumetricCloud::RenderEditor(Editor& editor) {
    editor.BeginVolumetricCloud(*this);
}
