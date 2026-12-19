#pragma once

#include <glm/glm.hpp>

#include "renderer/Shader.h"

class RenderProfiler;

class GTAO {
public:
    bool enabled = true;
    float radius = 8.0f;
    float strength = 3.0f;
    bool multiBounce = true;
    bool debugView = false;

    bool enableContactShadows = true;
    float contactShadowLength = 2.0f;
    float contactShadowThickness = 0.5f;

    ~GTAO();

    unsigned int Render(
        unsigned int sceneDepthTexture,
        const glm::mat4& projection,
        const glm::vec3& viewSunDir,
        int fullWidth,
        int fullHeight,
        int frameIndex,
        RenderProfiler& profiler
    );
    unsigned int GetTexture() const { return gtaoTextures[0]; }
    void Unload();

private:
    Shader gtaoShader{ "shaders/post_process/full_screen.vert", "shaders/gtao/gtao.frag" };
    Shader blurShader{ "shaders/post_process/full_screen.vert", "shaders/gtao/gtao_blur.frag" };

    unsigned int fullscreenVao = 0;
    unsigned int fbo = 0;
    unsigned int gtaoTextures[2] = { 0, 0 };
    int width = 0;
    int height = 0;
};
