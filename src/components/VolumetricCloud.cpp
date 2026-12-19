#include "components/VolumetricCloud.h"

#include <glm/gtc/matrix_transform.hpp>

#include "components/SkyAtmosphere.h"
#include "core/Editor.h"
#include "core/opengl.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/IBL.h"
#include "components/PointLight.h"
#include "components/SunLight.h"
#include "renderer/Texture.h"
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
    loaded &= Texture::Load3D(
        lowFreqNoiseTex, 128,
        "assets/textures/nubis2017_lowFrexqTex_128x128/nubis2017.%03d.tga"
    );
    loaded &= Texture::Load3D(
        highFreqNoiseTex, 32,
        "assets/textures/nubis2017_highFrexqTex_32x32/nubis-2017-high-freq.%03d.tga"
    );
    loaded &= Texture::Load2D(heightTex, "assets/textures/cloud_height.tga");
    loaded &= Texture::Load2D(cloudMapTex, "assets/textures/cloud_map.png");
    glBindTexture(GL_TEXTURE_2D, cloudMapTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);

    // 2-Cascade Beer Cloud Shadow Map (RGB16F array: frontDepth, meanExtinction, totalOpticalDepth)
    glGenTextures(1, &cloudShadowTexture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, cloudShadowTexture);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGB16F, cloudShadowSize, cloudShadowSize, 2, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

    glGenFramebuffers(1, &cloudShadowFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, cloudShadowFBO);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, cloudShadowTexture, 0, 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    glGenVertexArrays(1, &shadowFullscreenVao);
}

void VolumetricCloud::RenderShadowMap(Camera& camera, const SunLight& sunLight, RenderProfiler& profiler) {
    cloudShadowValid = false;
    if (!loaded || !cloudVolume || !parameters.castCloudShadow || !cloudShadowFBO || !cloudShadowTexture) return;

    const glm::vec3 activeDir = sunLight.GetActiveDirection();
    const glm::vec3 sunDir = glm::length(activeDir) > 0.0001f
        ? glm::normalize(activeDir)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    if (sunDir.y <= 0.03f) return;

    A3_PROFILE_PASS(profiler, "Cloud Shadow Map (CSM)");

    const glm::vec3 shadowCenter(camera.GetPosition().x, parameters.cloudMapVolumeTranslation.y, camera.GetPosition().z);
    const glm::vec3 shadowUp = glm::abs(sunDir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const float cascadeExtents[2] = { 3500.0f, 16000.0f };
    const float lightDistance = 20000.0f;
    const float nearPlane = 100.0f;
    const float farPlane = 45000.0f;

    const glm::mat4 shadowView = glm::lookAt(shadowCenter + sunDir * lightDistance, shadowCenter, shadowUp);
    cloudShadowDepthRange = farPlane - nearPlane;

    GLint previousDrawFBO = 0, previousViewport[4] = {};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    const GLboolean previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean previousBlend = glIsEnabled(GL_BLEND);
    const GLboolean previousCull = glIsEnabled(GL_CULL_FACE);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, cloudShadowFBO);
    glViewport(0, 0, cloudShadowSize, cloudShadowSize);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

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
    shader_cloud_shadow.setFloat("time", static_cast<float>(glfwGetTime()));

    shader_cloud_shadow.setInt("lowFreqNoiseTex", 0);
    shader_cloud_shadow.setInt("cloudMapTex", 2);
    shader_cloud_shadow.setInt("heightTex", 3);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, lowFreqNoiseTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, cloudMapTex);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, heightTex);
    glActiveTexture(GL_TEXTURE0);

    glBindVertexArray(shadowFullscreenVao);
    for (int cascade = 0; cascade < 2; ++cascade) {
        const float extent = cascadeExtents[cascade];
        const glm::mat4 shadowProj = glm::ortho(-extent, extent, -extent, extent, nearPlane, farPlane);
        cloudShadowViewProjections[cascade] = shadowProj * shadowView;

        glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, cloudShadowTexture, 0, cascade);
        shader_cloud_shadow.setMat4("invCloudShadowViewProjection", glm::inverse(cloudShadowViewProjections[cascade]));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glBindVertexArray(0);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    if (previousDepthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (previousBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (previousCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);

    cloudShadowValid = true;
}

void VolumetricCloud::RenderGodRays(
    Camera& camera,
    const SunLight& sunLight,
    unsigned int sceneDepthTexture,
    unsigned int terrainShadowTexture,
    const glm::mat4& terrainShadowViewProjection,
    const std::vector<PointLight>& spotLights,
    unsigned int spotShadowTexture,
    const glm::mat4* spotShadowMatrices,
    RenderProfiler& profiler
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

    GLint previousDrawFBO = 0, previousViewport[4] = {};
    GLint previousBlendSrcRGB = GL_ONE, previousBlendDstRGB = GL_ZERO;
    GLint previousBlendSrcAlpha = GL_ONE, previousBlendDstAlpha = GL_ZERO;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_BLEND_SRC_RGB, &previousBlendSrcRGB);
    glGetIntegerv(GL_BLEND_DST_RGB, &previousBlendDstRGB);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &previousBlendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &previousBlendDstAlpha);
    const GLboolean previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean previousBlend = glIsEnabled(GL_BLEND);
    const GLboolean previousCull = glIsEnabled(GL_CULL_FACE);
    GLboolean previousDepthWrite = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthWrite);

    const int targetW = glm::max(previousViewport[2] / 2, 1);
    const int targetH = glm::max(previousViewport[3] / 2, 1);
    if (!godRayFBO) glGenFramebuffers(1, &godRayFBO);
    if (!godRayTexture) glGenTextures(1, &godRayTexture);
    if (godRayWidth != targetW || godRayHeight != targetH) {
        godRayWidth = targetW;
        godRayHeight = targetH;
        glBindTexture(GL_TEXTURE_2D, godRayTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, godRayWidth, godRayHeight, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, godRayFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, godRayTexture, 0);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
    }

    // 1) Half-res 3D volumetric god ray integration
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, godRayFBO);
    glViewport(0, 0, godRayWidth, godRayHeight);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    shader_cloud_god_rays.use();
    shader_cloud_god_rays.setMat4("invProjection", glm::inverse(camera.GetProjection()));
    shader_cloud_god_rays.setMat4("invView", glm::inverse(camera.GetView()));
    shader_cloud_god_rays.setVec3("cameraPos", camera.GetPosition());

    shader_cloud_god_rays.setBool("enableSunGodRays", enableSunRays);
    shader_cloud_god_rays.setVec3("lightDirection", sunDir);
    shader_cloud_god_rays.setVec3("lightColor", sunLight.GetActiveColor());
    shader_cloud_god_rays.setFloat("lightIntensity", sunLight.GetActiveIntensity());

    shader_cloud_god_rays.setBool("hasSceneDepth", sceneDepthTexture != 0);
    shader_cloud_god_rays.setInt("sceneDepthTex", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);

    shader_cloud_god_rays.setBool("useCloudShadow", enableSunRays);
    shader_cloud_god_rays.setInt("cloudShadowMap", 1);
    shader_cloud_god_rays.setMat4("cloudShadowViewProjections[0]", cloudShadowViewProjections[0]);
    shader_cloud_god_rays.setMat4("cloudShadowViewProjections[1]", cloudShadowViewProjections[1]);
    shader_cloud_god_rays.setFloat("cloudShadowDepthRange", cloudShadowDepthRange);
    shader_cloud_god_rays.setFloat("cloudShadowStrength", parameters.cloudShadowStrength);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, cloudShadowTexture);

    shader_cloud_god_rays.setBool("useTerrainVolumeShadow", enableSunRays && terrainShadowTexture != 0);
    shader_cloud_god_rays.setInt("terrainShadowMap", 2);
    shader_cloud_god_rays.setMat4("terrainShadowViewProjection", terrainShadowViewProjection);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, terrainShadowTexture);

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
    shader_cloud_god_rays.setBool("useSpotShadows", spotIdx > 0 && spotShadowTexture != 0 && spotShadowMatrices != nullptr);
    shader_cloud_god_rays.setInt("spotShadowMap", 3);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D_ARRAY, spotShadowTexture);

    shader_cloud_god_rays.setFloat("godRayDensity", parameters.godRayDensity);
    shader_cloud_god_rays.setFloat("godRayAnisotropy", parameters.godRayAnisotropy);
    shader_cloud_god_rays.setFloat("godRayMaxDistance", parameters.godRayMaxDistance);
    shader_cloud_god_rays.setFloat("godRayHeightFalloff", parameters.godRayHeightFalloff);
    const float cloudBottomY = parameters.cloudMapVolumeTranslation.y - parameters.cloudMapVolumeScale.y * 0.5f;
    shader_cloud_god_rays.setFloat("cloudBottomY", cloudBottomY);
    shader_cloud_god_rays.setInt("frameIndex", godRayFrameIndex++);

    glBindVertexArray(shadowFullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // 2) Composite back onto HDR viewport: final = inScatter + sceneColor * transmittance
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_SRC_ALPHA);

    shader_cloud_god_rays_composite.use();
    shader_cloud_god_rays_composite.setInt("godRayTexture", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, godRayTexture);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    glBlendFuncSeparate(previousBlendSrcRGB, previousBlendDstRGB, previousBlendSrcAlpha, previousBlendDstAlpha);
    glDepthMask(previousDepthWrite);
    if (previousDepthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (previousBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (previousCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
}

void VolumetricCloud::Render(Camera& camera, RenderProfiler& profiler, const SunLight& sunLight, const SkyAtmosphere& atmosphere, const IBL& ibl, bool useAerialPerspective, bool outputLinear) {
    if (!loaded || !cloudVolume) return;

    A3_PROFILE_PASS(profiler, "Volumetric Cloud Cube");
    shader_volumetric_cloud.use();

    const glm::mat4 model = cloudVolume->GetTransform().GetModelMatrix();
    const glm::mat4 inverseModel = glm::inverse(model);

    shader_volumetric_cloud.setMat4("model", model);
    shader_volumetric_cloud.setMat4("inverseModel", inverseModel);
    shader_volumetric_cloud.setMat4("view", camera.GetView());
    shader_volumetric_cloud.setMat4("projection", camera.GetProjection());
    shader_volumetric_cloud.setVec3("cameraPos", camera.GetPosition());
    GLint viewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewport);
    shader_volumetric_cloud.setVec4("viewportRect", glm::vec4(
        static_cast<float>(viewport[0]),
        static_cast<float>(viewport[1]),
        static_cast<float>(viewport[2]),
        static_cast<float>(viewport[3])
    ));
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
    shader_volumetric_cloud.setFloat("time", static_cast<float>(glfwGetTime()));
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

    const bool hasSkyIBL = ibl.skyIrradianceArray != 0;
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

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, lowFreqNoiseTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, highFreqNoiseTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, cloudMapTex);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, heightTex);
    if (applyAerialPerspective) atmosphere.BindAerialPerspectiveVolume(4);
    if (hasSkyIBL) ibl.BindSkyIrradianceArray(5);
    glActiveTexture(GL_TEXTURE0);

    const GLboolean cullEnabled = glIsEnabled(GL_CULL_FACE);
    const GLboolean depthClampEnabled = glIsEnabled(GL_DEPTH_CLAMP);
    GLboolean depthWriteEnabled = GL_TRUE;
    GLint previousCullMode = 0;
    GLint previousDepthFunction = 0;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteEnabled);
    glGetIntegerv(GL_CULL_FACE_MODE, &previousCullMode);
    glGetIntegerv(GL_DEPTH_FUNC, &previousDepthFunction);

    const glm::vec3 localCameraPos = glm::vec3(
        inverseModel * glm::vec4(camera.GetPosition(), 1.0f)
    );
    constexpr float epsilon = 0.0001f;
    const bool cameraInsideVolume =
        localCameraPos.x >= -0.5f - epsilon && localCameraPos.x <= 0.5f + epsilon &&
        localCameraPos.y >= -0.5f - epsilon && localCameraPos.y <= 0.5f + epsilon &&
        localCameraPos.z >= -0.5f - epsilon && localCameraPos.z <= 0.5f + epsilon;

    glEnable(GL_DEPTH_CLAMP);
    glEnable(GL_CULL_FACE);
    glCullFace(cameraInsideVolume ? GL_FRONT : GL_BACK);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    cloudVolume->Draw();

    glDepthMask(depthWriteEnabled);
    glDepthFunc(previousDepthFunction);
    glCullFace(previousCullMode);
    if (cullEnabled) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (depthClampEnabled) glEnable(GL_DEPTH_CLAMP); else glDisable(GL_DEPTH_CLAMP);
}

void VolumetricCloud::Unload() {
    glDisable(GL_BLEND);
    glDeleteTextures(1, &lowFreqNoiseTex);
    glDeleteTextures(1, &highFreqNoiseTex);
    glDeleteTextures(1, &cloudMapTex);
    glDeleteTextures(1, &heightTex);
    glDeleteTextures(1, &cloudShadowTexture);
    glDeleteFramebuffers(1, &cloudShadowFBO);
    glDeleteTextures(1, &godRayTexture);
    glDeleteFramebuffers(1, &godRayFBO);
    glDeleteVertexArrays(1, &shadowFullscreenVao);

    lowFreqNoiseTex = 0;
    highFreqNoiseTex = 0;
    cloudMapTex = 0;
    heightTex = 0;
    cloudShadowTexture = 0;
    cloudShadowFBO = 0;
    godRayTexture = 0;
    godRayFBO = 0;
    godRayWidth = 0;
    godRayHeight = 0;
    shadowFullscreenVao = 0;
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
    shader.setFloat("cloudTime", static_cast<float>(glfwGetTime()));

    shader.setInt("cloudLowFreqNoiseTex", 11);
    shader.setInt("cloudMapTex", 14);
    shader.setInt("cloudHeightTex", 15);

    glActiveTexture(GL_TEXTURE11);
    glBindTexture(GL_TEXTURE_3D, lowFreqNoiseTex);
    glActiveTexture(GL_TEXTURE14);
    glBindTexture(GL_TEXTURE_2D, cloudMapTex);
    glActiveTexture(GL_TEXTURE15);
    glBindTexture(GL_TEXTURE_2D, heightTex);
    glActiveTexture(GL_TEXTURE0);
}

void VolumetricCloud::RenderEditor(Editor& editor) {
    editor.BeginVolumetricCloud(*this);
}
