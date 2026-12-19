#include "scene/Scene.h"
#include <limits>
#include <glm/gtc/quaternion.hpp>

#include "components/SkyAtmosphere.h"
#include "components/VolumetricCloud.h"
#include "components/Terrain.h"

#include "core/Editor.h"
#include "core/opengl.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/Model.h"
#include "renderer/Shader.h"
#include "scene/GameObject.h"
#include "utils/RenderProfiler.h"

#include "renderer/IBL.h"
#include "scene/GameObject.h"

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
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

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

    // shadow texture generation
    glGenTextures(1, &shadowTexture);
    glBindTexture(GL_TEXTURE_2D, shadowTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, shadowSize, shadowSize, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindTexture(GL_TEXTURE_2D, 0);

    glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &surfaceShadowTexture);
    glTextureStorage3D(surfaceShadowTexture, 1, GL_DEPTH_COMPONENT32F, surfaceShadowSize, surfaceShadowSize, SURFACE_SHADOW_CASCADES);
    glTextureParameteri(surfaceShadowTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(surfaceShadowTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(surfaceShadowTexture, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTextureParameteri(surfaceShadowTexture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(surfaceShadowTexture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &spotShadowTexture);
    glTextureStorage3D(spotShadowTexture, 1, GL_DEPTH_COMPONENT32F, spotShadowSize, spotShadowSize, MAX_SPOT_LIGHTS);
    glTextureParameteri(spotShadowTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(spotShadowTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(spotShadowTexture, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTextureParameteri(spotShadowTexture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(spotShadowTexture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // Keep raw depth for blocker search and god rays. Only PCF uses comparison mode.
    glCreateSamplers(1, &spotCompareSampler);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(spotCompareSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // shadow frame buffer generation
    glGenFramebuffers(1, &shadowFramebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFramebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTexture, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Scene::Render(Camera& camera, RenderProfiler& profiler, unsigned int sceneDepthTexture) {

    std::vector<glm::vec3> shadowCorners;
    shadowCorners.reserve(16);
    for (GameObject* object : { terrain->GetGameObject(), testObject }) {
        if (!object || !object->GetModel()) continue;
        const auto& corners = object->GetCorners();
        shadowCorners.insert(shadowCorners.end(), corners.begin(), corners.end());
    }
    if (shadowCorners.empty()) return;

    // get the center of shadow corners.
    glm::vec3 shadowCenter(0.0f);
    for (const glm::vec3& corner : shadowCorners) shadowCenter += corner;
    shadowCenter /= float(shadowCorners.size());

    // get sphere bouding box radius of all shadow 
    float shadowRadius = 1.0f;
    for (const glm::vec3& corner : shadowCorners) shadowRadius = glm::max(shadowRadius, glm::length(corner - shadowCenter));

    float shadowMargin = glm::max(shadowRadius * 0.01f, 1.0f);
    glm::vec3 sunDirection = glm::normalize(sunLight.GetActiveDirection());
    glm::vec3 shadowUp = glm::abs(sunDirection.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    glm::mat4 shadowView = glm::lookAt(shadowCenter + sunDirection * (shadowRadius + shadowMargin + 1.0f), shadowCenter, shadowUp);
    
    glm::vec3 minPosition(std::numeric_limits<float>::max());
    glm::vec3 maxPosition(-std::numeric_limits<float>::max());
    
    for (const glm::vec3& corner : shadowCorners) {
        glm::vec3 lightPosition = glm::vec3(shadowView * glm::vec4(corner, 1.0f));
        minPosition = glm::min(minPosition, lightPosition);
        maxPosition = glm::max(maxPosition, lightPosition);
    }
    
    float nearPlane = glm::max(0.1f, -maxPosition.z - shadowMargin);
    float farPlane = -minPosition.z + shadowMargin;
    
    glm::mat4 shadowProjection = glm::ortho(minPosition.x - shadowMargin, maxPosition.x + shadowMargin, minPosition.y - shadowMargin, maxPosition.y + shadowMargin, nearPlane, farPlane);
    glm::mat4 shadowViewProjection = shadowProjection * shadowView;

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
                    glm::vec4 pt = invSubVP * glm::vec4(2.0f * x - 1.0f, 2.0f * y - 1.0f, 2.0f * z - 1.0f, 1.0f);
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
        glm::mat4 lightView = glm::lookAt(frustumCenter + sunDirection * (cascadeRadius + zBackPull), frustumCenter, shadowUp);
        glm::vec4 centerLS = lightView * glm::vec4(frustumCenter, 1.0f);
        centerLS.x = glm::floor(centerLS.x / texelWorldSize) * texelWorldSize;
        centerLS.y = glm::floor(centerLS.y / texelWorldSize) * texelWorldSize;

        const float cascadeNear = 0.1f;
        const float cascadeFar = zBackPull + cascadeRadius * 2.0f + 500.0f;
        surfaceShadowDepthRanges[c] = cascadeFar - cascadeNear;
        glm::mat4 lightProj = glm::ortho(
            centerLS.x - cascadeRadius, centerLS.x + cascadeRadius,
            centerLS.y - cascadeRadius, centerLS.y + cascadeRadius,
            cascadeNear, cascadeFar
        );
        surfaceShadowMatrices[c] = lightProj * lightView;
        prevSplit = splitFar;
    }

    GLint previousFramebuffer = 0, previousViewport[4] = {}, previousDepthFunction = 0;
    GLboolean previousDepthWrite = GL_TRUE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_DEPTH_FUNC, &previousDepthFunction);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthWrite);

    GLboolean previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
    GLboolean previousCull = glIsEnabled(GL_CULL_FACE), previousScissor = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean previousPolyOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 4.0f);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, shadowFramebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTexture, 0);
    glViewport(0, 0, shadowSize, shadowSize);
    glClear(GL_DEPTH_BUFFER_BIT);
    shadowShader.use();
    shadowShader.setVec4("spotEmitter", glm::vec4(0.0f));
    shadowShader.setMat4("shadowViewProjection", shadowViewProjection);

    for (const auto& object : game_objects) {
        if (object->GetName() == "cloudVolume") continue;
        object->Draw(shadowShader);
    }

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

    glViewport(0, 0, surfaceShadowSize, surfaceShadowSize);
    for (int shadowLayer = 0; shadowLayer < SURFACE_SHADOW_CASCADES; ++shadowLayer) {
        glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, surfaceShadowTexture, 0, shadowLayer);
        glClear(GL_DEPTH_BUFFER_BIT);
        shadowShader.setMat4("shadowViewProjection", surfaceShadowMatrices[shadowLayer]);
        for (const auto& object : game_objects) {
            if (object->GetName() == "cloudVolume") continue;
            object->Draw(shadowShader);
        }
    }

    // Render perspective shadow maps for active flood spotlights (aspect matches Barn Doors)
    glViewport(0, 0, spotShadowSize, spotShadowSize);
    int penumbraLayer = -1;
    glm::vec4 spotShadowParams[MAX_SPOT_LIGHTS] = {};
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

        glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, spotShadowTexture, 0, activeSpotCount);
        glClear(GL_DEPTH_BUFFER_BIT);
        shadowShader.setMat4("shadowViewProjection", spotShadowMatrices[activeSpotCount]);
        shadowShader.setVec4("spotEmitter", glm::vec4(pl.position, 0.5f * glm::length(floodParentRot[0])));
        for (const auto& object : game_objects) {
            if (object->GetName() == "cloudVolume") continue;
            object->Draw(shadowShader);
        }
        ++activeSpotCount;
    }
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTexture, 0);

    if (!previousPolyOffset) glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousFramebuffer);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glDepthFunc(previousDepthFunction);
    glDepthMask(previousDepthWrite);
    if (previousDepthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);

    if (previousCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (previousScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    atmosphere->shadowTexture = shadowTexture;
    atmosphere->shadowViewProjection = shadowViewProjection;


    if (ibl.IsSkyTableDirty()) ibl.RenderSkyAtmosphereTable(*atmosphere, sunLight, camera, profiler);

    volumetric_cloud->RenderShadowMap(camera, sunLight, profiler);
    const bool hasCloudShadow = volumetric_cloud->IsCloudShadowActive();
    atmosphere->cloudShadowTexture = hasCloudShadow ? volumetric_cloud->GetCloudShadowTexture() : 0;
    atmosphere->cloudShadowViewProjections[0] = volumetric_cloud->GetCloudShadowViewProjection(0);
    atmosphere->cloudShadowViewProjections[1] = volumetric_cloud->GetCloudShadowViewProjection(1);
    atmosphere->cloudShadowDepthRange = volumetric_cloud->GetCloudShadowDepthRange();
    atmosphere->cloudShadowStrength = hasCloudShadow ? volumetric_cloud->parameters.cloudShadowStrength : 0.0f;

    ++frameIndex;

    const bool runDepthEffects = (gtao.enabled || gtao.enableContactShadows) && sceneDepthTexture != 0 && previousViewport[2] > 0 && previousViewport[3] > 0;
    unsigned int gtaoTex = 0;
    if (runDepthEffects) {
        {
            A3_PROFILE_PASS(profiler, "Depth Pre-Pass");
            GLboolean prevColorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
            glGetBooleanv(GL_COLOR_WRITEMASK, prevColorMask);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_LESS);

            depthPrepassShader.use();
            depthPrepassShader.setMat4("view", camera.GetView());
            depthPrepassShader.setMat4("projection", camera.GetProjection());
            for (const auto& object : game_objects) {
                if (object->GetName() == "cloudVolume") continue;
                object->Draw(depthPrepassShader);
            }
            glColorMask(prevColorMask[0], prevColorMask[1], prevColorMask[2], prevColorMask[3]);
        }
        const glm::vec3 viewSunDir = glm::normalize(glm::mat3(camera.GetView()) * sunDirection);
        gtaoTex = gtao.Render(sceneDepthTexture, camera.GetProjection(), viewSunDir, previousViewport[2], previousViewport[3], frameIndex, profiler);
        // Fast Hi-Z depth clear so the main pass renders cleanly with GL_LESS (zero LEQUAL precision dropouts on terrain)
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
    }

    RenderSky(camera, profiler, true, true);
    atmosphere->RenderAerialPerspectiveVolume(camera, sunLight);
    for (Shader* shader : {&terrain->terrainShader, &testShader}) {
        shader->use();
        shader->setInt("frameIndex", frameIndex);
        shader->setBool("useGTAO", gtao.enabled && gtaoTex != 0);
        shader->setBool("useContactShadows", gtao.enableContactShadows && gtaoTex != 0 && sunDirection.y > 0.02f);
        shader->setBool("gtaoMultiBounce", gtao.multiBounce);
        shader->setBool("gtaoDebugView", gtao.debugView && gtao.enabled && gtaoTex != 0);
        shader->setVec2("gtaoViewportSize", glm::vec2(float(previousViewport[2]), float(previousViewport[3])));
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
        shader->setBool("useSpotShadows", activePointLights > 0 && spotShadowTexture != 0);
        shader->setInt("spotShadowMap", 7);
        shader->setInt("spotShadowCompare", 16);
        shader->setInt("penumbraLayer", penumbraLayer);
    }
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D_ARRAY, spotShadowTexture);
    glBindTextureUnit(16, spotShadowTexture);
    glBindSampler(16, spotCompareSampler);
    glActiveTexture(GL_TEXTURE13);
    glBindTexture(GL_TEXTURE_2D_ARRAY, surfaceShadowTexture);
    glActiveTexture(GL_TEXTURE17);
    glBindTexture(GL_TEXTURE_2D, gtaoTex);
    glActiveTexture(GL_TEXTURE0);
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
    testShader.setVec3("aerialPerspectiveViewportSize", glm::vec3(float(previousViewport[2]), float(previousViewport[3]), 0.0f));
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
    glBindSampler(16, 0);
    glBindTextureUnit(16, 0);
    if (penumbraLayer >= 0) return;
    RenderCloud(camera, profiler, true, true);
    volumetric_cloud->RenderGodRays(camera, sunLight, sceneDepthTexture, shadowTexture, shadowViewProjection, pointLights, spotShadowTexture, spotShadowMatrices, profiler);
}


void Scene::RenderSkyLight(Camera& camera, RenderProfiler& profiler, bool outputLinear) {
    A3_PROFILE_PASS(profiler, "SkyLight");
    RenderSky(camera, profiler, outputLinear, false);
    RenderCloud(camera, profiler, false, outputLinear);
}

void Scene::RenderSky(Camera& camera, RenderProfiler& profiler, bool outputLinear, bool useSceneShadow) {
    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLboolean depthWriteEnabled = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteEnabled);

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    atmosphere->Render(camera, profiler, sunLight, outputLinear, useSceneShadow);
    const SkyAtmosphereParams& atmosphereParameters = atmosphere->parameters;
    if (const LUT* transmittanceLUT = atmosphere->GetTransmittanceLUT()) {
        float observerHeight = atmosphereParameters.cameraHeight + camera.GetPosition().y;
        sunLight.UpdateColorFromTransmittanceLUT(*transmittanceLUT, observerHeight, atmosphereParameters.planetRadius, atmosphereParameters.atmosphereRadius);
    }

    glDepthMask(depthWriteEnabled);
    if (depthTestEnabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}

void Scene::RenderCloud(Camera& camera, RenderProfiler& profiler, bool useAerialPerspective, bool outputLinear) {
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    volumetric_cloud->Render(camera, profiler, sunLight, *atmosphere, ibl, useAerialPerspective, outputLinear);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}


void Scene::Unload() {
    glDeleteTextures(1, &shadowTexture);
    glDeleteTextures(1, &surfaceShadowTexture);
    glDeleteSamplers(1, &spotCompareSampler);
    spotCompareSampler = 0;
    glDeleteTextures(1, &spotShadowTexture);
    glDeleteFramebuffers(1, &shadowFramebuffer);
    shadowTexture = 0;
    surfaceShadowTexture = 0;
    spotShadowTexture = 0;
    shadowFramebuffer = 0;

    gtao.Unload();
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
