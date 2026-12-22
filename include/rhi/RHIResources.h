#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "rhi/RHITypes.h"

namespace rhi {

struct SamplerDesc {
    FilterMode minFilter = FilterMode::Linear;
    FilterMode magFilter = FilterMode::Linear;
    MipmapMode mipmapMode = MipmapMode::None;
    AddressMode addressU = AddressMode::ClampToEdge;
    AddressMode addressV = AddressMode::ClampToEdge;
    AddressMode addressW = AddressMode::ClampToEdge;
    bool compareEnable = false;
    CompareOp compareOp = CompareOp::LessEqual;
    const char* debugName = nullptr;

    bool operator==(const SamplerDesc& o) const noexcept {
        return minFilter == o.minFilter &&
               magFilter == o.magFilter &&
               mipmapMode == o.mipmapMode &&
               addressU == o.addressU &&
               addressV == o.addressV &&
               addressW == o.addressW &&
               compareEnable == o.compareEnable &&
               compareOp == o.compareOp;
    }
};

struct BufferDesc {
    std::size_t size = 0;
    BufferUsage usage = BufferUsage::None;
    MemoryUsage memoryUsage = MemoryUsage::DeviceLocal;
    const void* initialData = nullptr;
    const char* debugName = nullptr;
};

struct TextureDesc {
    TextureType type = TextureType::Tex2D;
    Format format = Format::RGBA8_UNORM;
    uint32_t width = 1;
    uint32_t height = 1;
    // For Tex3D: depth. For Tex2DArray: layer count. For TexCube: 6 (or 1). For TexCubeArray: total face-layers (6 * cubeCount).
    uint32_t depthOrLayers = 1;
    uint32_t mipLevels = 1;
    TextureUsage usage = TextureUsage::Sampled;
    // Default sampling parameters (used when bound without an explicit SamplerHandle override)
    SamplerDesc defaultSampler{};
    const char* debugName = nullptr;
};

struct TextureViewDesc {
    TextureHandle texture{};
    TextureType viewType = TextureType::Tex2D;
    uint32_t baseMip = 0;
    uint32_t mipCount = 1;
    // For Cubemap faces: 0..5 (+X,-X,+Y,-Y,+Z,-Z). For CubemapArray: slice*6 + face. For 3D attachment slice: z-slice.
    uint32_t baseLayer = 0;
    uint32_t layerCount = 1;
    const char* debugName = nullptr;
};

struct VertexAttributeDesc {
    uint32_t location = 0;
    uint32_t binding = 0;
    VertexFormat format = VertexFormat::Float3;
    uint32_t offset = 0;
};

struct VertexBindingDesc {
    uint32_t binding = 0;
    uint32_t stride = 0;
};

struct VertexInputDesc {
    std::vector<VertexBindingDesc> bindings;
    std::vector<VertexAttributeDesc> attributes;
};

struct ShaderSourceDesc {
    ShaderStage stage = ShaderStage::Vertex;
    std::string filePath;           // OpenGL 4.6 GLSL artifact path
    std::string spirvPath;          // Vulkan 1.4 SPIR-V 1.5 artifact path
    std::string reflectionJsonPath; // slangc -reflection-json sidecar path
    std::vector<uint8_t> bytecode;
    std::string entryPoint = "main";
};

struct ShaderProgramDesc {
    ShaderSourceDesc vertexShader;
    ShaderSourceDesc fragmentShader;
    std::vector<std::string> defines;
    // Corresponds to VK_SHADER_CREATE_LINK_STAGE_BIT_EXT in VK_EXT_shader_object (slide 61)
    bool linkStages = true;
    const char* debugName = nullptr;

    static ShaderProgramDesc FromSlang(const char* moduleRelPath, const char* debugLabel = nullptr) {
        const std::string base = std::string("generated/shaders/") + (moduleRelPath ? moduleRelPath : "");
        ShaderProgramDesc d{};
        d.vertexShader.stage = ShaderStage::Vertex;
        d.vertexShader.filePath = base + ".vert.glsl";
        d.vertexShader.spirvPath = base + ".vert.spv";
        d.vertexShader.reflectionJsonPath = base + ".vert.json";
        d.fragmentShader.stage = ShaderStage::Fragment;
        d.fragmentShader.filePath = base + ".frag.glsl";
        d.fragmentShader.spirvPath = base + ".frag.spv";
        d.fragmentShader.reflectionJsonPath = base + ".frag.json";
        d.linkStages = true;
        d.debugName = debugLabel ? debugLabel : moduleRelPath;
        return d;
    }
};

struct ClearColorValue {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct RenderingAttachmentDesc {
    // Either view OR texture (if view is invalid, mip 0 / layer 0 of texture is used; if both invalid when renderingSwapchain=true, default backbuffer)
    TextureViewHandle view{};
    TextureHandle texture{};
    uint32_t mipLevel = 0;
    uint32_t layerOrSlice = 0; // Used when view is invalid and binding a specific array layer / cube face / 3D slice
    bool bindLayer = false;
    LoadOp loadOp = LoadOp::Load;
    StoreOp storeOp = StoreOp::Store;
    ClearColorValue clearColor{};
    float clearDepth = 1.0f;
};

struct Rect2D {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Aligned with Vulkan Dynamic Rendering VkRenderingInfo (slides 74-76)
struct RenderingInfo {
    bool targetSwapchain = false;
    Rect2D renderArea{};
    std::vector<RenderingAttachmentDesc> colorAttachments;
    bool hasDepthAttachment = false;
    RenderingAttachmentDesc depthAttachment{};
};

struct ViewportState {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

struct DepthState {
    bool testEnable = true;
    bool writeEnable = true;
    CompareOp compareOp = CompareOp::Less;
    bool depthClampEnable = false;
};

struct BlendState {
    bool enable = false;
    BlendFactor srcColor = BlendFactor::One;
    BlendFactor dstColor = BlendFactor::Zero;
    BlendFactor srcAlpha = BlendFactor::One;
    BlendFactor dstAlpha = BlendFactor::Zero;
};

struct RasterState {
    CullMode cullMode = CullMode::None;
    FrontFace frontFace = FrontFace::CounterClockwise;
    bool polygonOffsetEnable = false;
    float polygonOffsetFactor = 0.0f;
    float polygonOffsetUnits = 0.0f;
};

struct ColorWriteMask {
    bool r = true;
    bool g = true;
    bool b = true;
    bool a = true;
};

// Aligned with VkImageMemoryBarrier2 + VK_KHR_unified_image_layouts (slides 103-105)
struct TextureBarrierDesc {
    TextureHandle texture{};
    PipelineStage srcStage = PipelineStage::AllCommands;
    AccessFlags srcAccess = AccessFlags::None;
    PipelineStage dstStage = PipelineStage::AllCommands;
    AccessFlags dstAccess = AccessFlags::None;
    TextureLayout oldLayout = TextureLayout::General;
    TextureLayout newLayout = TextureLayout::General;
};

} // namespace rhi
