#include "renderer/GTAO.h"

#include <algorithm>

#include "core/opengl.h"
#include "utils/RenderProfiler.h"

GTAO::~GTAO() {
    Unload();
}

void GTAO::Unload() {
    if (fullscreenVao) {
        glDeleteVertexArrays(1, &fullscreenVao);
        fullscreenVao = 0;
    }
    if (fbo) {
        glDeleteFramebuffers(1, &fbo);
        fbo = 0;
    }
    if (gtaoTextures[0] || gtaoTextures[1]) {
        glDeleteTextures(2, gtaoTextures);
        gtaoTextures[0] = 0;
        gtaoTextures[1] = 0;
    }
    width = 0;
    height = 0;
}

unsigned int GTAO::Render(
    unsigned int sceneDepthTexture,
    const glm::mat4& projection,
    const glm::vec3& viewSunDir,
    int fullWidth,
    int fullHeight,
    int frameIndex,
    RenderProfiler& profiler
) {
    if ((!enabled && !enableContactShadows) || sceneDepthTexture == 0 || fullWidth <= 0 || fullHeight <= 0) {
        return 0;
    }

    A3_PROFILE_PASS(profiler, "GTAO");

    const int targetW = std::max(fullWidth / 2, 1);
    const int targetH = std::max(fullHeight / 2, 1);

    if (!fullscreenVao) glGenVertexArrays(1, &fullscreenVao);
    if (!fbo) glGenFramebuffers(1, &fbo);
    if (!gtaoTextures[0]) glGenTextures(2, gtaoTextures);

    if (width != targetW || height != targetH) {
        width = targetW;
        height = targetH;
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, gtaoTextures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, width, height, 0, GL_RG, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    GLint previousDrawFBO = 0;
    GLint previousViewport[4] = {};
    GLint previousActiveTexture = GL_TEXTURE0;
    GLboolean previousDepthWrite = GL_TRUE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthWrite);
    const GLboolean previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean previousBlend = glIsEnabled(GL_BLEND);
    const GLboolean previousCull = glIsEnabled(GL_CULL_FACE);
    const GLboolean previousScissor = glIsEnabled(GL_SCISSOR_TEST);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, height);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_FALSE);

    const glm::mat4 invProjection = glm::inverse(projection);

    // 1) Half-res GTAO horizon integration -> gtaoTextures[0]
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gtaoTextures[0], 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    gtaoShader.use();
    gtaoShader.setInt("sceneDepthTex", 0);
    gtaoShader.setMat4("invProjection", invProjection);
    gtaoShader.setMat4("projection", projection);
    gtaoShader.setVec2("fullResolution", glm::vec2(static_cast<float>(fullWidth), static_cast<float>(fullHeight)));
    gtaoShader.setBool("enableGTAO", enabled);
    gtaoShader.setFloat("aoRadius", radius);
    gtaoShader.setFloat("aoStrength", strength);
    gtaoShader.setBool("enableContactShadows", enableContactShadows);
    gtaoShader.setVec3("viewSunDir", viewSunDir);
    gtaoShader.setFloat("contactShadowLength", contactShadowLength);
    gtaoShader.setFloat("contactShadowThickness", contactShadowThickness);
    gtaoShader.setInt("frameIndex", frameIndex);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);
    glBindVertexArray(fullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // 2) Horizontal depth-aware bilateral blur: gtaoTextures[0] -> gtaoTextures[1]
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gtaoTextures[1], 0);
    blurShader.use();
    blurShader.setInt("aoInputTex", 0);
    blurShader.setInt("sceneDepthTex", 1);
    blurShader.setMat4("invProjection", invProjection);
    blurShader.setVec2("blurDirection", glm::vec2(1.0f / static_cast<float>(width), 0.0f));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gtaoTextures[0]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // 3) Vertical depth-aware bilateral blur: gtaoTextures[1] -> gtaoTextures[0]
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gtaoTextures[0], 0);
    blurShader.setVec2("blurDirection", glm::vec2(0.0f, 1.0f / static_cast<float>(height)));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gtaoTextures[1]);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindVertexArray(0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glActiveTexture(previousActiveTexture);
    glDepthMask(previousDepthWrite);
    if (previousDepthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (previousBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (previousCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (previousScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);

    return gtaoTextures[0];
}
