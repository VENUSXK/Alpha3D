#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace rhi {

enum class BackendType : uint8_t {
    OpenGL = 0,
    Vulkan = 1,
};

template <typename Tag>
struct Handle {
    uint32_t index = 0;
    uint32_t generation = 0;

    constexpr bool IsValid() const noexcept { return index != 0 && generation != 0; }
    constexpr explicit operator bool() const noexcept { return IsValid(); }
    constexpr bool operator==(const Handle& rhs) const noexcept {
        return index == rhs.index && generation == rhs.generation;
    }
    constexpr bool operator!=(const Handle& rhs) const noexcept { return !(*this == rhs); }
    constexpr uint64_t Pack() const noexcept {
        return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index);
    }
};

struct BufferTag {};
struct TextureTag {};
struct TextureViewTag {};
struct SamplerTag {};
struct ShaderTag {};
struct QueryTag {};

using BufferHandle      = Handle<BufferTag>;
using TextureHandle     = Handle<TextureTag>;
using TextureViewHandle = Handle<TextureViewTag>;
using SamplerHandle     = Handle<SamplerTag>;
using ShaderHandle      = Handle<ShaderTag>;
using QueryHandle       = Handle<QueryTag>;

enum class Format : uint8_t {
    Undefined = 0,
    RGBA8_UNORM,
    RGB8_UNORM,
    RG16F,
    RGB16F,     // Note (M4 Vulkan): automatically promoted to RGBA16F when R16G16B16_SFLOAT is unsupported
    RGBA16F,
    RGBA32F,
    D24_UNORM,  // Note (M4 Vulkan): automatically promoted to D32F when D24 is unsupported
    D32F,
};

enum class PixelDataFormat : uint8_t {
    RGBA8_UBYTE = 0,
    RGB8_UBYTE,
    BGRA8_UBYTE,
    RGB32_FLOAT,
    RGBA32_FLOAT,
};

enum class TextureType : uint8_t {
    Tex2D = 0,
    Tex2DArray,
    Tex3D,
    TexCube,
    TexCubeArray,
};

enum class BufferUsage : uint32_t {
    None        = 0,
    Vertex      = 1u << 0,
    Index       = 1u << 1,
    Uniform     = 1u << 2,
    Storage     = 1u << 3,
    TransferSrc = 1u << 4,
    TransferDst = 1u << 5,
};

constexpr BufferUsage operator|(BufferUsage a, BufferUsage b) noexcept {
    return static_cast<BufferUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr BufferUsage operator&(BufferUsage a, BufferUsage b) noexcept {
    return static_cast<BufferUsage>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}
constexpr bool HasFlag(BufferUsage mask, BufferUsage flag) noexcept {
    return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(flag)) != 0;
}

enum class MemoryUsage : uint8_t {
    DeviceLocal = 0, // GPU-preferred memory (VMA AUTO_PREFER_DEVICE)
    HostVisible,     // CPU-mappable coherent memory (Uniforms / dynamic updates)
    Staging,         // CPU->GPU upload or GPU->CPU readback staging buffer
};

enum class TextureUsage : uint32_t {
    None                   = 0,
    Sampled                = 1u << 0,
    ColorAttachment        = 1u << 1,
    DepthStencilAttachment = 1u << 2,
    Storage                = 1u << 3,
    TransferSrc            = 1u << 4,
    TransferDst            = 1u << 5,
};

constexpr TextureUsage operator|(TextureUsage a, TextureUsage b) noexcept {
    return static_cast<TextureUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr TextureUsage operator&(TextureUsage a, TextureUsage b) noexcept {
    return static_cast<TextureUsage>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}
constexpr bool HasFlag(TextureUsage mask, TextureUsage flag) noexcept {
    return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(flag)) != 0;
}

enum class FilterMode : uint8_t {
    Nearest = 0,
    Linear,
};

enum class MipmapMode : uint8_t {
    None = 0,
    Nearest,
    Linear,
};

enum class AddressMode : uint8_t {
    Repeat = 0,
    MirroredRepeat,
    ClampToEdge,
};

enum class CompareOp : uint8_t {
    Never = 0,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always,
};

enum class BlendFactor : uint8_t {
    Zero = 0,
    One,
    SrcColor,
    OneMinusSrcColor,
    SrcAlpha,
    OneMinusSrcAlpha,
    DstAlpha,
    OneMinusDstAlpha,
    DstColor,
    OneMinusDstColor,
};

enum class CullMode : uint8_t {
    None = 0,
    Front,
    Back,
};

enum class FrontFace : uint8_t {
    CounterClockwise = 0,
    Clockwise,
};

enum class PrimitiveTopology : uint8_t {
    TriangleList = 0,
    TriangleStrip,
};

enum class VertexFormat : uint8_t {
    Float1 = 0,
    Float2,
    Float3,
    Float4,
};

enum class IndexType : uint8_t {
    Uint16 = 0,
    Uint32,
};

enum class ShaderStage : uint8_t {
    None     = 0,
    Vertex   = 1u << 0,
    Fragment = 1u << 1,
    Compute  = 1u << 2,
};

constexpr ShaderStage operator|(ShaderStage a, ShaderStage b) noexcept {
    return static_cast<ShaderStage>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}
constexpr ShaderStage operator&(ShaderStage a, ShaderStage b) noexcept {
    return static_cast<ShaderStage>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}

enum class LoadOp : uint8_t {
    Load = 0,
    Clear,
    DontCare,
};

enum class StoreOp : uint8_t {
    Store = 0,
    DontCare,
};

// Aligned with VK_KHR_unified_image_layouts (SIGGRAPH 2026 Vulkan course, slide 104)
enum class TextureLayout : uint8_t {
    Undefined = 0,
    General,
    Present,
};

// Aligned with VK_KHR_synchronization2 (Vulkan 1.3/1.4 core, slide 103)
enum class PipelineStage : uint32_t {
    None                  = 0,
    TopOfPipe             = 1u << 0,
    VertexInput           = 1u << 1,
    VertexShader          = 1u << 2,
    FragmentShader        = 1u << 3,
    EarlyFragmentTests    = 1u << 4,
    LateFragmentTests     = 1u << 5,
    ColorAttachmentOutput = 1u << 6,
    ComputeShader         = 1u << 7,
    Transfer              = 1u << 8,
    AllGraphics           = 1u << 9,
    AllCommands           = 1u << 10,
};

constexpr PipelineStage operator|(PipelineStage a, PipelineStage b) noexcept {
    return static_cast<PipelineStage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

enum class AccessFlags : uint32_t {
    None                 = 0,
    VertexAttributeRead  = 1u << 0,
    IndexRead            = 1u << 1,
    UniformRead          = 1u << 2,
    ShaderSampledRead    = 1u << 3,
    ShaderStorageRead    = 1u << 4,
    ShaderStorageWrite   = 1u << 5,
    ColorAttachmentRead  = 1u << 6,
    ColorAttachmentWrite = 1u << 7,
    DepthStencilRead     = 1u << 8,
    DepthStencilWrite    = 1u << 9,
    TransferRead         = 1u << 10,
    TransferWrite        = 1u << 11,
};

constexpr AccessFlags operator|(AccessFlags a, AccessFlags b) noexcept {
    return static_cast<AccessFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

struct RHICapabilities {
    BackendType backend = BackendType::OpenGL;
    uint32_t maxTextureDimension2D = 4096;
    uint32_t maxTextureDimension3D = 512;
    uint32_t maxTextureArrayLayers = 256;
    bool supportsShaderObjects = false;
    bool supportsDescriptorHeap = false;
    bool supportsUnifiedImageLayouts = false;
    bool supportsDynamicRenderingLocalRead = false;
};

} // namespace rhi

namespace std {
template <typename Tag>
struct hash<rhi::Handle<Tag>> {
    size_t operator()(const rhi::Handle<Tag>& h) const noexcept {
        return std::hash<uint64_t>{}(h.Pack());
    }
};
} // namespace std
