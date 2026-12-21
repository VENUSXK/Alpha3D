#include "core/Viewport.h"

#include <algorithm>

#include "rhi/RHIDevice.h"

Viewport::~Viewport() {
    Unload();
}

void Viewport::AllocateAttachments() {
    if (!rhi::HasDevice() || width <= 0.0f || height <= 0.0f) return;

    rhi::RHIDevice& device = rhi::GetDevice();
    if (m_colorTexture) device.DestroyTexture(m_colorTexture);
    if (m_depthTexture) device.DestroyTexture(m_depthTexture);

    const uint32_t w = static_cast<uint32_t>(std::max(static_cast<int>(width), 1));
    const uint32_t h = static_cast<uint32_t>(std::max(static_cast<int>(height), 1));

    rhi::TextureDesc colorDesc{};
    colorDesc.type = rhi::TextureType::Tex2D;
    colorDesc.format = rhi::Format::RGBA16F;
    colorDesc.width = w;
    colorDesc.height = h;
    colorDesc.mipLevels = 1;
    colorDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    colorDesc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    colorDesc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    colorDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    colorDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    colorDesc.debugName = "Viewport_HDRColor";
    m_colorTexture = device.CreateTexture(colorDesc);

    rhi::TextureDesc depthDesc{};
    depthDesc.type = rhi::TextureType::Tex2D;
    depthDesc.format = rhi::Format::D24_UNORM;
    depthDesc.width = w;
    depthDesc.height = h;
    depthDesc.mipLevels = 1;
    depthDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    depthDesc.defaultSampler.minFilter = rhi::FilterMode::Nearest;
    depthDesc.defaultSampler.magFilter = rhi::FilterMode::Nearest;
    depthDesc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    depthDesc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    depthDesc.debugName = "Viewport_SceneDepth";
    m_depthTexture = device.CreateTexture(depthDesc);
}

void Viewport::Init(float w, float h) {
    width = w;
    height = h;
    AllocateAttachments();
}

void Viewport::Unload() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_colorTexture) device.DestroyTexture(m_colorTexture);
        if (m_depthTexture) device.DestroyTexture(m_depthTexture);
    }
    m_colorTexture = {};
    m_depthTexture = {};
}

void Viewport::Resize(float newWidth, float newHeight) {
    if (newWidth == width && newHeight == height) return;
    if (newWidth <= 0.0f || newHeight <= 0.0f) return;

    width = newWidth;
    height = newHeight;
    AllocateAttachments();
}

rhi::RenderingInfo Viewport::MakeRenderingInfo(rhi::LoadOp colorLoad, rhi::LoadOp depthLoad, bool includeDepth) const {
    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = m_colorTexture;
    colorAtt.loadOp = colorLoad;
    colorAtt.storeOp = rhi::StoreOp::Store;
    colorAtt.clearColor = { 0.0f, 0.0f, 0.0f, 1.0f };

    rhi::RenderingInfo info{};
    info.renderArea = {
        0, 0,
        static_cast<uint32_t>(std::max(static_cast<int>(width), 1)),
        static_cast<uint32_t>(std::max(static_cast<int>(height), 1))
    };
    info.colorAttachments = { colorAtt };

    if (includeDepth && m_depthTexture.IsValid()) {
        rhi::RenderingAttachmentDesc depthAtt{};
        depthAtt.texture = m_depthTexture;
        depthAtt.loadOp = depthLoad;
        depthAtt.storeOp = rhi::StoreOp::Store;
        depthAtt.clearDepth = 1.0f;
        info.hasDepthAttachment = true;
        info.depthAttachment = depthAtt;
    }
    return info;
}
