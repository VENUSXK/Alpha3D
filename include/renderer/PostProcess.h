#pragma once

#include <glm/glm.hpp>

#include "renderer/Shader.h"

class PostProcess {
public:
    float exposure = 0.0f;
    float gamma = 2.2f;
    int toneMappingMode = 1; // 0 = Reinhard, 1 = ACES Filmic

    bool enableTAA = true;
    float taaBlend = 0.10f;
    float taaVarianceGamma = 1.25f;

    bool enableBloom = true;
    float bloomThreshold = 1.2f;
    float bloomSoftKnee = 0.5f;
    float bloomIntensity = 0.08f;
    float bloomFilterRadius = 0.005f;

    ~PostProcess();
    glm::vec2 GetTAAJitterNDC(int width, int height) const;
    unsigned int ResolveTAA(
        unsigned int currentHdrTexture,
        unsigned int sceneDepthTexture,
        const glm::mat4& unjitteredProjection,
        const glm::mat4& view,
        const glm::vec3& cameraPos,
        int width,
        int height
    );
    void ResetTAAHistory();
    void Render(unsigned int hdrTexture);

private:
    static constexpr int BLOOM_MIP_COUNT = 5;
    unsigned int RenderBloom(unsigned int hdrTexture, int width, int height);

    unsigned int fullscreenVao = 0;
    Shader shader{ "shaders/post_process/full_screen.vert", "shaders/post_process/post_process.frag" };
    Shader taaShader{ "shaders/post_process/full_screen.vert", "shaders/post_process/taa.frag" };
    Shader bloomDownsampleShader{ "shaders/post_process/full_screen.vert", "shaders/post_process/bloom_downsample.frag" };
    Shader bloomUpsampleShader{ "shaders/post_process/full_screen.vert", "shaders/post_process/bloom_upsample.frag" };

    unsigned int taaFBO = 0;
    unsigned int taaHistory[2] = { 0, 0 };
    int taaWriteIndex = 0;
    int taaFrameIndex = 0;
    int taaWidth = 0;
    int taaHeight = 0;
    bool taaHistoryValid = false;
    glm::mat4 prevViewProj = glm::mat4(1.0f);
    glm::vec3 prevCameraPos = glm::vec3(0.0f);

    unsigned int bloomFBO = 0;
    unsigned int bloomMips[BLOOM_MIP_COUNT] = {};
    glm::ivec2 bloomMipSizes[BLOOM_MIP_COUNT] = {};
    int bloomSourceWidth = 0;
    int bloomSourceHeight = 0;
};
