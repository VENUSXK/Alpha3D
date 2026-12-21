#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"

namespace rg {

struct RGTextureHandle {
    uint32_t id = 0; // 1-based index into RenderGraph's per-frame texture nodes

    constexpr bool IsValid() const noexcept { return id != 0; }
    constexpr explicit operator bool() const noexcept { return IsValid(); }
    constexpr bool operator==(const RGTextureHandle& rhs) const noexcept { return id == rhs.id; }
    constexpr bool operator!=(const RGTextureHandle& rhs) const noexcept { return id != rhs.id; }
};

struct RGPassHandle {
    uint32_t id = 0; // 1-based index into RenderGraph's per-frame pass nodes

    constexpr bool IsValid() const noexcept { return id != 0; }
    constexpr explicit operator bool() const noexcept { return IsValid(); }
};

using RGTextureDesc = rhi::TextureDesc;

struct RGResourceState {
    rhi::PipelineStage stage = rhi::PipelineStage::None;
    rhi::AccessFlags access = rhi::AccessFlags::None;
    rhi::TextureLayout layout = rhi::TextureLayout::Undefined;
};

struct RGAttachmentInfo {
    RGTextureHandle texture{};
    uint32_t mipLevel = 0;
    uint32_t layerOrSlice = 0;
    bool bindLayer = false;
    rhi::LoadOp loadOp = rhi::LoadOp::Load;
    rhi::StoreOp storeOp = rhi::StoreOp::Store;
    rhi::ClearColorValue clearColor{ 0.0f, 0.0f, 0.0f, 1.0f };
    float clearDepth = 1.0f;
};

struct RGDebugTextureInfo {
    std::string name;
    RGTextureHandle rgHandle{};
    rhi::TextureHandle rhiHandle{};
    rhi::TextureType type = rhi::TextureType::Tex2D;
    rhi::Format format = rhi::Format::Undefined;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depthOrLayers = 1;
    uint32_t mipLevels = 1;
    bool imported = false;
    bool alive = false;
};

struct RGPassStats {
    std::string name;
    bool culled = false;
    std::vector<std::string> reads;
    std::vector<std::string> writes;
    std::vector<std::string> barriers;
};

} // namespace rg
