#include "components/VolumetricCloud.h"

#include <algorithm>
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
            [this, invCascadeVP](const rg::RenderGraphContext& ctx) {
                rhi::RHICommandList& cmd = ctx.GetCommandList();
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

                shader_cloud_shadow.setInt("lowFreqNoiseTex", static_cast<int>(ShaderBindings::CloudPass::kLowFreqNoise3D));
                shader_cloud_shadow.setInt("cloudMapTex", static_cast<int>(ShaderBindings::CloudPass::kWeatherMap2D));
                shader_cloud_shadow.setInt("heightTex", static_cast<int>(ShaderBindings::CloudPass::kHeightLUT2D));

                cmd.BindTexture(ShaderBindings::CloudPass::kLowFreqNoise3D, m_lowFreqNoiseTex);
                cmd.BindTexture(ShaderBindings::CloudPass::kWeatherMap2D, m_cloudMapTex);
                cmd.BindTexture(ShaderBindings::CloudPass::kHeightLUT2D, m_heightTex);

                shader_cloud_shadow.setMat4("invCloudShadowViewProjection", invCascadeVP);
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

            shader_cloud_god_rays.use();
            shader_cloud_god_rays.setMat4("invProjection", invProj);
            shader_cloud_god_rays.setMat4("invView", invView);
            shader_cloud_god_rays.setVec3("cameraPos", camPos);

            shader_cloud_god_rays.setBool("enableSunGodRays", enableSunRays);
            shader_cloud_god_rays.setVec3("lightDirection", sunDir);
            shader_cloud_god_rays.setVec3("lightColor", sunLightPtr->GetActiveColor());
            shader_cloud_god_rays.setFloat("lightIntensity", sunLightPtr->GetActiveIntensity());

            shader_cloud_god_rays.setBool("hasSceneDepth", depthRhi.IsValid());
            shader_cloud_god_rays.setInt("sceneDepthTex", static_cast<int>(ShaderBindings::GodRaysPass::kSceneDepth));
            cmd.BindTexture(ShaderBindings::GodRaysPass::kSceneDepth, depthRhi);

            shader_cloud_god_rays.setBool("useCloudShadow", enableSunRays);
            shader_cloud_god_rays.setInt("cloudShadowMap", static_cast<int>(ShaderBindings::GodRaysPass::kCloudShadowCSM));
            shader_cloud_god_rays.setMat4("cloudShadowViewProjections[0]", cloudShadowViewProjections[0]);
            shader_cloud_god_rays.setMat4("cloudShadowViewProjections[1]", cloudShadowViewProjections[1]);
            shader_cloud_god_rays.setFloat("cloudShadowDepthRange", cloudShadowDepthRange);
            shader_cloud_god_rays.setFloat("cloudShadowStrength", parameters.cloudShadowStrength);
            cmd.BindTexture(ShaderBindings::GodRaysPass::kCloudShadowCSM, cloudRhi);

            shader_cloud_god_rays.setBool("useTerrainVolumeShadow", enableSunRays && terrainRhi.IsValid());
            shader_cloud_god_rays.setInt("terrainShadowMap", static_cast<int>(ShaderBindings::GodRaysPass::kTerrainShadow));
            shader_cloud_god_rays.setMat4("terrainShadowViewProjection", terrainShadowViewProjection);
            cmd.BindTexture(ShaderBindings::GodRaysPass::kTerrainShadow, terrainRhi);

            int spotIdx = 0;
            for (const PointLight& pl : capturedSpots) {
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
                if (hasSpotMats) {
                    shader_cloud_god_rays.setMat4("spotShadowViewProjections[" + s + "]", capturedSpotMats[spotIdx]);
                }
                ++spotIdx;
            }
            shader_cloud_god_rays.setInt("spotLightCount", spotIdx);
            shader_cloud_god_rays.setBool("useSpotShadows", spotIdx > 0 && spotRhi.IsValid() && hasSpotMats);
            shader_cloud_god_rays.setInt("spotShadowMap", static_cast<int>(ShaderBindings::GodRaysPass::kSpotShadowArray));
            cmd.BindTexture(ShaderBindings::GodRaysPass::kSpotShadowArray, spotRhi);

            shader_cloud_god_rays.setFloat("godRayDensity", parameters.godRayDensity);
            shader_cloud_god_rays.setFloat("godRayAnisotropy", parameters.godRayAnisotropy);
            shader_cloud_god_rays.setFloat("godRayMaxDistance", parameters.godRayMaxDistance);
            shader_cloud_god_rays.setFloat("godRayHeightFalloff", parameters.godRayHeightFalloff);
            const float cloudBottomY = parameters.cloudMapVolumeTranslation.y - parameters.cloudMapVolumeScale.y * 0.5f;
            shader_cloud_god_rays.setFloat("cloudBottomY", cloudBottomY);
            shader_cloud_god_rays.setInt("frameIndex", godRayFrameIndex++);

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

                shader_cloud_god_rays_composite.use();
                shader_cloud_god_rays_composite.setInt("godRayTexture", static_cast<int>(ShaderBindings::GodRaysPass::kCompositeHalfInput));
                cmd.BindTexture(ShaderBindings::GodRaysPass::kCompositeHalfInput, ctx.GetTexture(godRaysHalf));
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
    bool outputLinear
) {
    if (!loaded || !cloudVolume) return;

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

    const bool applyAerialPerspective = useAerialPerspective && atmosphere.parameters.useAerialPerspective && aerialPerspectiveTex.IsValid();
    shader_volumetric_cloud.setBool("useAerialPerspective", applyAerialPerspective);
    shader_volumetric_cloud.setFloat("aerialPerspectiveMaxDistance", atmosphere.parameters.aerialPerspectiveMaxDistance);
    shader_volumetric_cloud.setFloat("aerialPerspectiveDistanceScale", parameters.aerialPerspectiveDistanceScale);
    shader_volumetric_cloud.setInt("aerialPerspectiveSliceCount", glm::max(atmosphere.parameters.aerialPerspectiveSize, 1));
    shader_volumetric_cloud.setInt("aerialPerspectiveVolume", static_cast<int>(ShaderBindings::CloudPass::kAerialPerspective3D));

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
    shader_volumetric_cloud.setInt("skyIrradianceArray", static_cast<int>(ShaderBindings::CloudPass::kSkyIrradianceArray));

    shader_volumetric_cloud.setInt("lowFreqNoiseTex", static_cast<int>(ShaderBindings::CloudPass::kLowFreqNoise3D));
    shader_volumetric_cloud.setInt("highFreqNoiseTex", static_cast<int>(ShaderBindings::CloudPass::kHighFreqNoise3D));
    shader_volumetric_cloud.setInt("cloudMapTex", static_cast<int>(ShaderBindings::CloudPass::kWeatherMap2D));
    shader_volumetric_cloud.setInt("heightTex", static_cast<int>(ShaderBindings::CloudPass::kHeightLUT2D));

    cmd.BindTexture(ShaderBindings::CloudPass::kLowFreqNoise3D, m_lowFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kHighFreqNoise3D, m_highFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kWeatherMap2D, m_cloudMapTex);
    cmd.BindTexture(ShaderBindings::CloudPass::kHeightLUT2D, m_heightTex);
    if (applyAerialPerspective) {
        cmd.BindTexture(ShaderBindings::CloudPass::kAerialPerspective3D, aerialPerspectiveTex);
    }
    if (hasSkyIBL) {
        ibl.BindSkyIrradianceArray(ShaderBindings::CloudPass::kSkyIrradianceArray);
    }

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
        if (m_lowFreqNoiseTex) device.DestroyTexture(m_lowFreqNoiseTex);
        if (m_highFreqNoiseTex) device.DestroyTexture(m_highFreqNoiseTex);
        if (m_cloudMapTex) device.DestroyTexture(m_cloudMapTex);
        if (m_heightTex) device.DestroyTexture(m_heightTex);
    }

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
    shader.setInt("cloudLowFreqNoiseTex", static_cast<int>(ShaderBindings::MainPass::kCloudLowFreqNoise));
    shader.setInt("cloudMapTex", static_cast<int>(ShaderBindings::MainPass::kCloudWeatherMap));
    shader.setInt("cloudHeightTex", static_cast<int>(ShaderBindings::MainPass::kCloudHeightLUT));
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
    cmd.BindTexture(ShaderBindings::MainPass::kCloudLowFreqNoise, m_lowFreqNoiseTex);
    cmd.BindTexture(ShaderBindings::MainPass::kCloudWeatherMap, m_cloudMapTex);
    cmd.BindTexture(ShaderBindings::MainPass::kCloudHeightLUT, m_heightTex);
}

void VolumetricCloud::RenderEditor(Editor& editor) {
    editor.BeginVolumetricCloud(*this);
}
