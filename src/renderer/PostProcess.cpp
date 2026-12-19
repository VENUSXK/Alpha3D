#include "renderer/PostProcess.h"

#include <algorithm>

#include "core/opengl.h"

namespace {
float Halton(int index, int base) {
    float result = 0.0f;
    float f = 1.0f / static_cast<float>(base);
    int i = index;
    while (i > 0) {
        result += f * static_cast<float>(i % base);
        i /= base;
        f /= static_cast<float>(base);
    }
    return result;
}
}

PostProcess::~PostProcess() {
    if (fullscreenVao) glDeleteVertexArrays(1, &fullscreenVao);
    if (taaFBO) glDeleteFramebuffers(1, &taaFBO);
    if (taaHistory[0] || taaHistory[1]) glDeleteTextures(2, taaHistory);
    if (bloomFBO) glDeleteFramebuffers(1, &bloomFBO);
    if (bloomMips[0]) glDeleteTextures(BLOOM_MIP_COUNT, bloomMips);
}

void PostProcess::ResetTAAHistory() {
    taaHistoryValid = false;
}

glm::vec2 PostProcess::GetTAAJitterNDC(int width, int height) const {
    if (!enableTAA || width <= 0 || height <= 0) return glm::vec2(0.0f);
    const int sampleIdx = (taaFrameIndex % 16) + 1;
    const float jitterX = Halton(sampleIdx, 2) - 0.5f;
    const float jitterY = Halton(sampleIdx, 3) - 0.5f;
    return glm::vec2(
        (2.0f * jitterX) / static_cast<float>(width),
        (2.0f * jitterY) / static_cast<float>(height)
    );
}

unsigned int PostProcess::ResolveTAA(
    unsigned int currentHdrTexture,
    unsigned int sceneDepthTexture,
    const glm::mat4& unjitteredProjection,
    const glm::mat4& view,
    const glm::vec3& cameraPos,
    int width,
    int height
) {
    if (!enableTAA || width <= 0 || height <= 0 || currentHdrTexture == 0 || sceneDepthTexture == 0) {
        taaHistoryValid = false;
        return currentHdrTexture;
    }

    if (!fullscreenVao) glGenVertexArrays(1, &fullscreenVao);
    if (!taaFBO) glGenFramebuffers(1, &taaFBO);
    if (!taaHistory[0]) glGenTextures(2, taaHistory);

    if (taaWidth != width || taaHeight != height) {
        taaWidth = width;
        taaHeight = height;
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, taaHistory[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, taaWidth, taaHeight, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        taaHistoryValid = false;
    }

    GLint previousDrawFBO = 0;
    GLint previousViewport[4] = {};
    GLint previousActiveTexture = GL_TEXTURE0;
    GLboolean depthWriteEnabled = GL_TRUE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteEnabled);
    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullEnabled = glIsEnabled(GL_CULL_FACE);

    const int readIndex = 1 - taaWriteIndex;
    const unsigned int outputTexture = taaHistory[taaWriteIndex];
    const unsigned int historyTexture = taaHistory[readIndex];

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, taaFBO);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outputTexture, 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glViewport(0, 0, taaWidth, taaHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);

    const glm::mat4 currViewProj = unjitteredProjection * view;
    taaShader.use();
    taaShader.setInt("currentColorTex", 0);
    taaShader.setInt("historyColorTex", 1);
    taaShader.setInt("sceneDepthTex", 2);
    taaShader.setMat4("invCurrViewProj", glm::inverse(currViewProj));
    taaShader.setMat4("prevViewProj", prevViewProj);
    taaShader.setMat4("invCurrProjection", glm::inverse(unjitteredProjection));
    taaShader.setMat4("invCurrView", glm::inverse(view));
    taaShader.setVec3("prevCameraPos", prevCameraPos);
    taaShader.setFloat("blendFactor", taaBlend);
    taaShader.setFloat("varianceGamma", taaVarianceGamma);
    taaShader.setBool("historyValid", taaHistoryValid);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, currentHdrTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, historyTexture);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);

    glBindVertexArray(fullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glActiveTexture(previousActiveTexture);
    glDepthMask(depthWriteEnabled);
    if (depthTestEnabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (cullEnabled) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);

    prevViewProj = currViewProj;
    prevCameraPos = cameraPos;
    taaHistoryValid = true;
    taaWriteIndex = readIndex;
    ++taaFrameIndex;

    return outputTexture;
}

unsigned int PostProcess::RenderBloom(unsigned int hdrTexture, int width, int height) {
    if (!enableBloom || bloomIntensity <= 0.0f || hdrTexture == 0 || width <= 1 || height <= 1) {
        return 0;
    }

    if (!fullscreenVao) glGenVertexArrays(1, &fullscreenVao);
    if (!bloomFBO) glGenFramebuffers(1, &bloomFBO);
    if (!bloomMips[0]) glGenTextures(BLOOM_MIP_COUNT, bloomMips);

    if (bloomSourceWidth != width || bloomSourceHeight != height) {
        bloomSourceWidth = width;
        bloomSourceHeight = height;
        int mipW = width;
        int mipH = height;
        for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
            mipW = std::max(mipW / 2, 1);
            mipH = std::max(mipH / 2, 1);
            bloomMipSizes[i] = glm::ivec2(mipW, mipH);
            glBindTexture(GL_TEXTURE_2D, bloomMips[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, mipW, mipH, 0, GL_RGBA, GL_FLOAT, nullptr);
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
    GLint prevBlendSrcRGB = GL_ONE, prevBlendDstRGB = GL_ZERO;
    GLint prevBlendSrcAlpha = GL_ONE, prevBlendDstAlpha = GL_ZERO;
    GLboolean depthWriteEnabled = GL_TRUE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFBO);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetIntegerv(GL_BLEND_SRC_RGB, &prevBlendSrcRGB);
    glGetIntegerv(GL_BLEND_DST_RGB, &prevBlendDstRGB);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &prevBlendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &prevBlendDstAlpha);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteEnabled);
    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullEnabled = glIsEnabled(GL_CULL_FACE);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, bloomFBO);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glBindVertexArray(fullscreenVao);

    // 1) Progressive 13-tap downsample (level 0 applies soft threshold + Karis average)
    bloomDownsampleShader.use();
    bloomDownsampleShader.setInt("srcTexture", 0);
    bloomDownsampleShader.setFloat("bloomThreshold", bloomThreshold);
    bloomDownsampleShader.setFloat("bloomSoftKnee", bloomSoftKnee);

    unsigned int srcTex = hdrTexture;
    glm::ivec2 srcSize(width, height);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < BLOOM_MIP_COUNT; ++i) {
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloomMips[i], 0);
        glViewport(0, 0, bloomMipSizes[i].x, bloomMipSizes[i].y);
        bloomDownsampleShader.setVec2("srcTexelSize", glm::vec2(1.0f / static_cast<float>(srcSize.x), 1.0f / static_cast<float>(srcSize.y)));
        bloomDownsampleShader.setInt("mipLevel", i);
        glBindTexture(GL_TEXTURE_2D, srcTex);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        srcTex = bloomMips[i];
        srcSize = bloomMipSizes[i];
    }

    // 2) Progressive 3x3 tent upsample with additive blending
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    bloomUpsampleShader.use();
    bloomUpsampleShader.setInt("srcTexture", 0);
    bloomUpsampleShader.setFloat("filterRadius", bloomFilterRadius);
    bloomUpsampleShader.setFloat("aspectRatio", static_cast<float>(width) / static_cast<float>(std::max(height, 1)));

    for (int i = BLOOM_MIP_COUNT - 1; i > 0; --i) {
        const glm::ivec2 nextSize = bloomMipSizes[i - 1];
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloomMips[i - 1], 0);
        glViewport(0, 0, nextSize.x, nextSize.y);
        glBindTexture(GL_TEXTURE_2D, bloomMips[i]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    glBindVertexArray(0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFBO);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glActiveTexture(previousActiveTexture);
    glBlendFuncSeparate(prevBlendSrcRGB, prevBlendDstRGB, prevBlendSrcAlpha, prevBlendDstAlpha);
    glDepthMask(depthWriteEnabled);
    if (depthTestEnabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (cullEnabled) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);

    return bloomMips[0];
}

void PostProcess::Render(unsigned int hdrTexture) {
    if (!fullscreenVao) glGenVertexArrays(1, &fullscreenVao);
    GLint currentViewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, currentViewport);
    const unsigned int bloomTex = RenderBloom(hdrTexture, currentViewport[2], currentViewport[3]);

    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST), blendEnabled = glIsEnabled(GL_BLEND), cullEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean depthWriteEnabled = GL_TRUE;
    GLint previousActiveTexture = GL_TEXTURE0;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteEnabled);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDepthMask(GL_FALSE);
    shader.use();
    shader.setInt("hdrSceneTexture", 0);
    shader.setInt("bloomTexture", 1);
    shader.setBool("enableBloom", bloomTex != 0);
    shader.setFloat("bloomIntensity", bloomIntensity);
    shader.setFloat("exposure", exposure);
    shader.setFloat("gamma", gamma);
    shader.setInt("toneMappingMode", toneMappingMode);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, hdrTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, bloomTex);
    glBindVertexArray(fullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(previousActiveTexture);
    glDepthMask(depthWriteEnabled);
    if (depthTestEnabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (cullEnabled) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
}
