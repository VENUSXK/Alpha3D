#pragma once

#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"

class Viewport {
public:
    ~Viewport();
    void Init(float width, float height);
    void Resize(float width, float height);
    void Unload();

    rhi::TextureHandle GetColorTexture() const { return m_colorTexture; }
    rhi::TextureHandle GetDepthTexture() const { return m_depthTexture; }
    float GetWidth() const { return width; }
    float GetHeight() const { return height; }

    rhi::RenderingInfo MakeRenderingInfo(
        rhi::LoadOp colorLoad = rhi::LoadOp::Load,
        rhi::LoadOp depthLoad = rhi::LoadOp::Load,
        bool includeDepth = true
    ) const;

private:
    void AllocateAttachments();

    rhi::TextureHandle m_colorTexture{};
    rhi::TextureHandle m_depthTexture{};
    float width = 0.0f;
    float height = 0.0f;
};
