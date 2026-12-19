#include "renderer/IBL.h"

#include <filesystem>
#include <iostream>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "stb_image.h"
#include "renderer/Camera.h"
#include "renderer/Model.h"
#include "renderer/Shader.h"
#include "utils/RenderProfiler.h"
#include "scene/Scene.h"
#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "renderer/ltc_matrix.hpp"

#include <algorithm>
#include <vector>

#include "stb_image_write.h"

static void RenderQuad_IBL()
{
    static unsigned int quadVAO = 0, quadVBO = 0;
    if (quadVAO == 0)
    {
        float quadVertices[] = {
            -1.0f,  1.0f, 0.0f, 0.0f, 1.0f,
            -1.0f, -1.0f, 0.0f, 0.0f, 0.0f,
             1.0f,  1.0f, 0.0f, 1.0f, 1.0f,
             1.0f, -1.0f, 0.0f, 1.0f, 0.0f,
        };
        glGenVertexArrays(1, &quadVAO);
        glGenBuffers(1, &quadVBO);
        glBindVertexArray(quadVAO);
        glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
    }
    glBindVertexArray(quadVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

void IBL::Render(Scene& scene, Camera& camera, RenderProfiler& profiler)
{
    GLsizei captureSize = 1024;

    // STAGE 1  CAPTURING SCENE TO CUBE_MAP
    // initing FBOs
    if (!captureFBO) glGenFramebuffers(1, &captureFBO);
    if (!captureRBO) glGenRenderbuffers(1, &captureRBO);

    

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3(1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0,-1, 0), glm::vec3(0, 0,-1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0, 1), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0,-1), glm::vec3(0,-1, 0)),
    };

    // generating cubemap
    if (!envCubemap) glGenTextures(1, &envCubemap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, captureSize, captureSize, 0, GL_RGB, GL_FLOAT, nullptr);
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    // saving previous view settings
    Camera captureCamera = camera;
    captureCamera.SetPosition(glm::vec3(0.0f));
    captureCamera.SetProjection(captureProjection);
    GLint previousDrawFBO = 0;
    GLint previousReadFBO = 0;
    GLint previousViewport[4];

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);

    // binding frame buffer object and render buffer object
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, captureSize, captureSize);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureRBO);

    // rendering frame to cube box
    bool captureComplete = true;
    glViewport(0, 0, captureSize, captureSize);
    for (unsigned int face = 0; face < 6; ++face) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, envCubemap, 0);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::cerr << "IBL capture framebuffer incomplete\n";
            captureComplete = false;
            break;
        }

        captureCamera.SetDirection(captureViews[face]);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        scene.RenderSkyLight(captureCamera, profiler, true);
    }

    // generarte mip maps
    if (captureComplete) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
        glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    }

    // recovering viewports and FBO
    if (!captureComplete) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFBO);
        glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
        return;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, captureSize, captureSize);


    // STAGE 2  GENERATING IRRADIANCE MAPS
    // generating irradiance map
    if (!irradianceMap) glGenTextures(1, &irradianceMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 32, 32, 0, GL_RGB, GL_FLOAT, nullptr);
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 32, 32);

    irradiance_shader.use();
    irradiance_shader.setInt("environmentMap", 0);
    irradiance_shader.setMat4("projection", captureProjection);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    glViewport(0, 0, 32, 32);
    for (unsigned int i = 0; i < 6; ++i) {
        irradiance_shader.setMat4("view", captureViews[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, irradianceMap, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        cubeModel.Draw(irradiance_shader);
    }

    // ------------------ Prefilter map ------------------
    
    const int prefilter_resolution = 1024;
    const int maxMipLevels = 5;

    if (!prefilterMap) glGenTextures(1, &prefilterMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, prefilter_resolution, prefilter_resolution, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    prefilter_shader.use();
    prefilter_shader.setInt("environmentMap", 0);
    prefilter_shader.setMat4("projection", captureProjection);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    for (int mip = 0; mip < maxMipLevels; ++mip) {
        const int mipSize = (unsigned int)(prefilter_resolution >> mip);
        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, mipSize, mipSize);
        glViewport(0, 0, mipSize, mipSize);

        const float roughness = static_cast<float>(mip) / static_cast<float>(maxMipLevels - 1);
        prefilter_shader.setFloat("roughness", roughness);
        for (unsigned int i = 0; i < 6; ++i) {
            prefilter_shader.setMat4("view", captureViews[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, prefilterMap, mip);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            cubeModel.Draw(prefilter_shader);
        }
    }


    // ------------------ BRDF LUT ------------------
    if (!brdfLUTTexture) glGenTextures(1, &brdfLUTTexture);
    glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 512, 512, 0, GL_RG, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 512, 512);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, brdfLUTTexture, 0);
    glViewport(0, 0, 512, 512);
    brdf_integrate_shader.use();
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    RenderQuad_IBL();

    // recovering FBO
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);

    dirty = false;
}

void IBL::Bind(Shader& shader, const SunLight& sunLight) const
{
    shader.use();

    const float invRefIntensity = 1.0f / glm::max(bakedSkyReferenceIntensity, 0.001f);

    const float skySlice = LatitudeToSlice(sunLight.latitude);
    const float skySlice0 = glm::floor(skySlice);
    const float skySlice1 = glm::min(skySlice0 + 1.0f, static_cast<float>(SKY_IBL_SLICES - 1));
    const float skySliceBlend = skySlice - skySlice0;
    const glm::mat3 skyIblRotation = glm::mat3(
        glm::rotate(glm::mat4(1.0f), glm::radians(sunLight.longitude), glm::vec3(0.0f, 1.0f, 0.0f))
    );
    const float sunHorizonFade = glm::smoothstep(-6.0f, -2.0f, sunLight.latitude);
    const glm::vec3 skyIblScale = sunLight.baseColor * (sunLight.intensity * invRefIntensity * sunHorizonFade);

    const float moonSlice = LatitudeToSlice(sunLight.moonLatitude);
    const float moonSlice0 = glm::floor(moonSlice);
    const float moonSlice1 = glm::min(moonSlice0 + 1.0f, static_cast<float>(SKY_IBL_SLICES - 1));
    const float moonSliceBlend = moonSlice - moonSlice0;
    const glm::mat3 moonIblRotation = glm::mat3(
        glm::rotate(glm::mat4(1.0f), glm::radians(sunLight.moonLongitude), glm::vec3(0.0f, 1.0f, 0.0f))
    );
    const float moonHorizonFade = sunLight.enableMoon ? glm::smoothstep(-6.0f, -2.0f, sunLight.moonLatitude) : 0.0f;
    const glm::vec3 moonIblScale = sunLight.moonBaseColor * (sunLight.moonIntensity * invRefIntensity * moonHorizonFade);

    shader.setInt("skyIrradianceArray", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, skyIrradianceArray);

    shader.setInt("skyPrefilterArray", 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, skyPrefilterArray);

    shader.setInt("brdfLUT", 2);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

    shader.setInt("ltc1", 8);
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_2D, ltc1Texture);

    shader.setInt("ltc2", 9);
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, ltc2Texture);

    shader.setFloat("skyIblSlice0", skySlice0);
    shader.setFloat("skyIblSlice1", skySlice1);
    shader.setFloat("skyIblBlend", skySliceBlend);
    shader.setMat3("skyIblRotation", skyIblRotation);
    shader.setVec3("skyIblScale", skyIblScale);

    shader.setFloat("moonIblSlice0", moonSlice0);
    shader.setFloat("moonIblSlice1", moonSlice1);
    shader.setFloat("moonIblBlend", moonSliceBlend);
    shader.setMat3("moonIblRotation", moonIblRotation);
    shader.setVec3("moonIblScale", moonIblScale);
}

float IBL::SliceToLatitude(int sliceIndex)
{
    const float u = static_cast<float>(std::clamp(sliceIndex, 0, SKY_IBL_SLICES - 1)) / static_cast<float>(SKY_IBL_SLICES - 1);
    return SKY_IBL_MIN_LATITUDE + (SKY_IBL_MAX_LATITUDE - SKY_IBL_MIN_LATITUDE) * (u * u);
}

float IBL::LatitudeToSlice(float latitude)
{
    const float norm = glm::clamp(
        (latitude - SKY_IBL_MIN_LATITUDE) / (SKY_IBL_MAX_LATITUDE - SKY_IBL_MIN_LATITUDE),
        0.0f, 1.0f
    );
    return glm::sqrt(norm) * static_cast<float>(SKY_IBL_SLICES - 1);
}

void IBL::BindSkyIrradianceArray(unsigned int slot) const
{
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, skyIrradianceArray);
}

void IBL::RenderSkyAtmosphereTable(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera, RenderProfiler& profiler)
{
    A3_PROFILE_PASS(profiler, "One-time/Sky Atmosphere IBL Table");

    const GLsizei skyCaptureSize = 128;
    const GLsizei irradianceSize = 32;
    const GLsizei prefilterSize = 128;
    const int maxMipLevels = 5;

    if (!captureFBO) glGenFramebuffers(1, &captureFBO);
    if (!captureRBO) glGenRenderbuffers(1, &captureRBO);

    unsigned int tempSkyCubemap = 0;
    glGenTextures(1, &tempSkyCubemap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, tempSkyCubemap);
    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, skyCaptureSize, skyCaptureSize, 0, GL_RGB, GL_FLOAT, nullptr);
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (!skyIrradianceArray) glGenTextures(1, &skyIrradianceArray);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, skyIrradianceArray);
    glTexImage3D(
        GL_TEXTURE_CUBE_MAP_ARRAY, 0, GL_RGB16F,
        irradianceSize, irradianceSize, 6 * SKY_IBL_SLICES,
        0, GL_RGB, GL_FLOAT, nullptr
    );
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (!skyPrefilterArray) glGenTextures(1, &skyPrefilterArray);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, skyPrefilterArray);
    for (int mip = 0; mip < maxMipLevels; ++mip) {
        const GLsizei mipSize = prefilterSize >> mip;
        glTexImage3D(
            GL_TEXTURE_CUBE_MAP_ARRAY, mip, GL_RGB16F,
            mipSize, mipSize, 6 * SKY_IBL_SLICES,
            0, GL_RGB, GL_FLOAT, nullptr
        );
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAX_LEVEL, maxMipLevels - 1);

    const glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    const glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3(1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1, 0, 0), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0,-1, 0), glm::vec3(0, 0,-1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0, 1), glm::vec3(0,-1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0,-1), glm::vec3(0,-1, 0)),
    };

    Camera captureCamera = camera;
    captureCamera.SetPosition(glm::vec3(0.0f));
    captureCamera.SetProjection(captureProjection);

    GLint previousDrawFBO = 0, previousReadFBO = 0, previousViewport[4] = {};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    const GLboolean previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean previousBlend = glIsEnabled(GL_BLEND);
    GLboolean previousDepthWrite = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthWrite);

    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureRBO);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);

    SunLight tempSun;
    tempSun.enableMoon = false;
    tempSun.longitude = 0.0f;
    bakedSkyReferenceIntensity = glm::max(tempSun.intensity, 0.001f);
    tempSun.baseColor = referenceSun.baseColor;
    tempSun.intensity = referenceSun.intensity;

    for (int slice = 0; slice < SKY_IBL_SLICES; ++slice) {
        tempSun.latitude = SliceToLatitude(slice);
        tempSun.UpdateDirection();
        atmosphere.MarkParametersDirty();

        // 1) Render pure sky-atmosphere into temp cubemap
        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, skyCaptureSize, skyCaptureSize);
        glViewport(0, 0, skyCaptureSize, skyCaptureSize);
        for (unsigned int face = 0; face < 6; ++face) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, tempSkyCubemap, 0);
            captureCamera.SetDirection(captureViews[face]);
            glClear(GL_COLOR_BUFFER_BIT);
            atmosphere.Render(captureCamera, profiler, tempSun, true, false);
        }

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, tempSkyCubemap);
        glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

        // 2) Convolve into skyIrradianceArray layer (slice * 6 + face)
        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, irradianceSize, irradianceSize);
        glViewport(0, 0, irradianceSize, irradianceSize);

        irradiance_shader.use();
        irradiance_shader.setInt("environmentMap", 0);
        irradiance_shader.setMat4("projection", captureProjection);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, tempSkyCubemap);

        for (unsigned int face = 0; face < 6; ++face) {
            irradiance_shader.setMat4("view", captureViews[face]);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, skyIrradianceArray, 0, slice * 6 + static_cast<int>(face));
            glClear(GL_COLOR_BUFFER_BIT);
            cubeModel.Draw(irradiance_shader);
        }

        // 3) Convolve specular prefilter into skyPrefilterArray
        prefilter_shader.use();
        prefilter_shader.setInt("environmentMap", 0);
        prefilter_shader.setMat4("projection", captureProjection);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, tempSkyCubemap);

        for (int mip = 0; mip < maxMipLevels; ++mip) {
            const GLsizei mipSize = prefilterSize >> mip;
            glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, mipSize, mipSize);
            glViewport(0, 0, mipSize, mipSize);

            const float roughness = static_cast<float>(mip) / static_cast<float>(maxMipLevels - 1);
            prefilter_shader.setFloat("roughness", roughness);
            for (unsigned int face = 0; face < 6; ++face) {
                prefilter_shader.setMat4("view", captureViews[face]);
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, skyPrefilterArray, mip, slice * 6 + static_cast<int>(face));
                glClear(GL_COLOR_BUFFER_BIT);
                cubeModel.Draw(prefilter_shader);
            }
        }
    }

    // 4) Generate BRDF LUT once if needed
    if (!brdfLUTTexture) {
        glGenTextures(1, &brdfLUTTexture);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 512, 512, 0, GL_RG, GL_FLOAT, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 512, 512);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, brdfLUTTexture, 0);
        glViewport(0, 0, 512, 512);
        brdf_integrate_shader.use();
        glClear(GL_COLOR_BUFFER_BIT);
        RenderQuad_IBL();
    }

    // 5) Upload official 64x64 LTC1 (inverse matrix) and LTC2 (amplitude / Fresnel) LUTs once
    if (!ltc1Texture) {
        glGenTextures(1, &ltc1Texture);
        glBindTexture(GL_TEXTURE_2D, ltc1Texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 64, 64, 0, GL_RGBA, GL_FLOAT, LTC1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    if (!ltc2Texture) {
        glGenTextures(1, &ltc2Texture);
        glBindTexture(GL_TEXTURE_2D, ltc2Texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 64, 64, 0, GL_RGBA, GL_FLOAT, LTC2);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    glDeleteTextures(1, &tempSkyCubemap);

    // Ensure SkyAtmosphere refreshes its SkyView LUT for the actual scene SunLight
    atmosphere.MarkParametersDirty();

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glDepthMask(previousDepthWrite);
    if (previousDepthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (previousBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);

    skyTableDirty = false;
}

IBL::~IBL()
{
    if (envCubemap)         glDeleteTextures(1, &envCubemap);
    if (irradianceMap)      glDeleteTextures(1, &irradianceMap);
    if (prefilterMap)       glDeleteTextures(1, &prefilterMap);
    if (brdfLUTTexture)     glDeleteTextures(1, &brdfLUTTexture);
    if (skyIrradianceArray) glDeleteTextures(1, &skyIrradianceArray);
    if (skyPrefilterArray)  glDeleteTextures(1, &skyPrefilterArray);
    if (ltc1Texture)        glDeleteTextures(1, &ltc1Texture);
    if (ltc2Texture)        glDeleteTextures(1, &ltc2Texture);
    if (captureFBO)         glDeleteFramebuffers(1, &captureFBO);
    if (captureRBO)         glDeleteRenderbuffers(1, &captureRBO);
}
