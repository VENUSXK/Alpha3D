#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <vulkan/vulkan.h>

#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"

namespace rhi::vk {

inline VkFormat ToVKFormat(Format format) {
    switch (format) {
        case Format::RGBA8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
        // 3-channel RGB8/RGB16F are rarely supported as optimal storage/attachments in Vulkan; promote cleanly to 4-channel.
        case Format::RGB8_UNORM:  return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::RG16F:       return VK_FORMAT_R16G16_SFLOAT;
        case Format::RGB16F:      return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::RGBA16F:     return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::RGBA32F:     return VK_FORMAT_R32G32B32A32_SFLOAT;
        // Promote D24_UNORM to D32_SFLOAT for universal Vulkan support without stencil complexity.
        case Format::D24_UNORM:   return VK_FORMAT_D32_SFLOAT;
        case Format::D32F:        return VK_FORMAT_D32_SFLOAT;
        default:                  return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

inline bool IsDepthFormat(Format format) {
    return format == Format::D24_UNORM || format == Format::D32F;
}

inline VkImageAspectFlags GetImageAspect(Format format) {
    return IsDepthFormat(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

inline VkImageType ToVKImageType(TextureType type) {
    switch (type) {
        case TextureType::Tex3D: return VK_IMAGE_TYPE_3D;
        default:                 return VK_IMAGE_TYPE_2D;
    }
}

inline VkImageViewType ToVKImageViewType(TextureType type) {
    switch (type) {
        case TextureType::Tex2D:        return VK_IMAGE_VIEW_TYPE_2D;
        case TextureType::Tex2DArray:   return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        case TextureType::Tex3D:        return VK_IMAGE_VIEW_TYPE_3D;
        case TextureType::TexCube:      return VK_IMAGE_VIEW_TYPE_CUBE;
        case TextureType::TexCubeArray: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
        default:                        return VK_IMAGE_VIEW_TYPE_2D;
    }
}

inline VkFilter ToVKFilter(FilterMode mode) {
    return (mode == FilterMode::Nearest) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

inline VkSamplerMipmapMode ToVKMipmapMode(MipmapMode mode) {
    return (mode == MipmapMode::Nearest) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

inline VkSamplerAddressMode ToVKAddressMode(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:         return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge:    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        default:                          return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

inline VkCompareOp ToVKCompareOp(CompareOp op) {
    switch (op) {
        case CompareOp::Never:        return VK_COMPARE_OP_NEVER;
        case CompareOp::Less:         return VK_COMPARE_OP_LESS;
        case CompareOp::Equal:        return VK_COMPARE_OP_EQUAL;
        case CompareOp::LessEqual:    return VK_COMPARE_OP_LESS_OR_EQUAL;
        case CompareOp::Greater:      return VK_COMPARE_OP_GREATER;
        case CompareOp::NotEqual:     return VK_COMPARE_OP_NOT_EQUAL;
        case CompareOp::GreaterEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case CompareOp::Always:       return VK_COMPARE_OP_ALWAYS;
        default:                      return VK_COMPARE_OP_LESS;
    }
}

inline VkSamplerCreateInfo ToVKSamplerCreateInfo(const SamplerDesc& desc, uint32_t mipLevels = 1) {
    VkSamplerCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    ci.magFilter = ToVKFilter(desc.magFilter);
    ci.minFilter = ToVKFilter(desc.minFilter);
    ci.mipmapMode = ToVKMipmapMode(desc.mipmapMode);
    ci.addressModeU = ToVKAddressMode(desc.addressU);
    ci.addressModeV = ToVKAddressMode(desc.addressV);
    ci.addressModeW = ToVKAddressMode(desc.addressW);
    ci.mipLodBias = 0.0f;
    ci.anisotropyEnable = VK_FALSE;
    ci.maxAnisotropy = 1.0f;
    ci.compareEnable = desc.compareEnable ? VK_TRUE : VK_FALSE;
    ci.compareOp = ToVKCompareOp(desc.compareOp);
    ci.minLod = 0.0f;
    ci.maxLod = (desc.mipmapMode == MipmapMode::None || mipLevels <= 1) ? 0.0f : static_cast<float>(mipLevels);
    ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    ci.unnormalizedCoordinates = VK_FALSE;
    return ci;
}

inline VkBlendFactor ToVKBlendFactor(BlendFactor f) {
    switch (f) {
        case BlendFactor::Zero:             return VK_BLEND_FACTOR_ZERO;
        case BlendFactor::One:              return VK_BLEND_FACTOR_ONE;
        case BlendFactor::SrcColor:         return VK_BLEND_FACTOR_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case BlendFactor::SrcAlpha:         return VK_BLEND_FACTOR_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case BlendFactor::DstAlpha:         return VK_BLEND_FACTOR_DST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case BlendFactor::DstColor:         return VK_BLEND_FACTOR_DST_COLOR;
        case BlendFactor::OneMinusDstColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        default:                            return VK_BLEND_FACTOR_ONE;
    }
}

inline VkCullModeFlags ToVKCullMode(CullMode mode) {
    switch (mode) {
        case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
        case CullMode::Back:  return VK_CULL_MODE_BACK_BIT;
        default:              return VK_CULL_MODE_NONE;
    }
}

inline VkFrontFace ToVKFrontFace(FrontFace ff) {
    return (ff == FrontFace::Clockwise) ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
}

inline VkPrimitiveTopology ToVKTopology(PrimitiveTopology t) {
    return (t == PrimitiveTopology::TriangleStrip) ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

inline VkFormat ToVKVertexFormat(VertexFormat f) {
    switch (f) {
        case VertexFormat::Float1: return VK_FORMAT_R32_SFLOAT;
        case VertexFormat::Float2: return VK_FORMAT_R32G32_SFLOAT;
        case VertexFormat::Float3: return VK_FORMAT_R32G32B32_SFLOAT;
        case VertexFormat::Float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
        default:                   return VK_FORMAT_R32G32B32_SFLOAT;
    }
}

inline VkIndexType ToVKIndexType(IndexType t) {
    return (t == IndexType::Uint16) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
}

inline VkAttachmentLoadOp ToVKLoadOp(LoadOp op) {
    switch (op) {
        case LoadOp::Load:     return VK_ATTACHMENT_LOAD_OP_LOAD;
        case LoadOp::Clear:    return VK_ATTACHMENT_LOAD_OP_CLEAR;
        case LoadOp::DontCare: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        default:               return VK_ATTACHMENT_LOAD_OP_LOAD;
    }
}

inline VkAttachmentStoreOp ToVKStoreOp(StoreOp op) {
    return (op == StoreOp::DontCare) ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
}

inline VkImageLayout ToVKImageLayout(TextureLayout layout) {
    switch (layout) {
        case TextureLayout::Undefined: return VK_IMAGE_LAYOUT_UNDEFINED;
        case TextureLayout::Present:   return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        case TextureLayout::General:
        default:                       return VK_IMAGE_LAYOUT_GENERAL;
    }
}

inline VkPipelineStageFlags2 ToVKPipelineStage2(PipelineStage stage) {
    const uint32_t s = static_cast<uint32_t>(stage);
    VkPipelineStageFlags2 out = 0;
    if (s & static_cast<uint32_t>(PipelineStage::TopOfPipe))             out |= VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::VertexInput))           out |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::VertexShader))          out |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::FragmentShader))        out |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::EarlyFragmentTests))    out |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::LateFragmentTests))     out |= VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::ColorAttachmentOutput)) out |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::ComputeShader))         out |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::Transfer))              out |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::AllGraphics))           out |= VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    if (s & static_cast<uint32_t>(PipelineStage::AllCommands))           out |= VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    return out ? out : VK_PIPELINE_STAGE_2_NONE;
}

inline VkAccessFlags2 ToVKAccessFlags2(AccessFlags flags) {
    const uint32_t f = static_cast<uint32_t>(flags);
    VkAccessFlags2 out = 0;
    if (f & static_cast<uint32_t>(AccessFlags::VertexAttributeRead))      out |= VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::IndexRead))                out |= VK_ACCESS_2_INDEX_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::UniformRead))              out |= VK_ACCESS_2_UNIFORM_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::ShaderSampledRead))        out |= VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::ShaderStorageRead))        out |= VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::ShaderStorageWrite))       out |= VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::ColorAttachmentRead))      out |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::ColorAttachmentWrite))     out |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::DepthStencilRead))         out |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::DepthStencilWrite))        out |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::TransferRead))             out |= VK_ACCESS_2_TRANSFER_READ_BIT;
    if (f & static_cast<uint32_t>(AccessFlags::TransferWrite))            out |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    return out;
}

inline VkDeviceSize AlignUp(VkDeviceSize value, VkDeviceSize alignment) {
    if (alignment <= 1) return value;
    return (value + alignment - 1) & ~(alignment - 1);
}

inline uint32_t FormatBytesPerPixel(Format format) {
    switch (format) {
        case Format::RGBA8_UNORM:
        case Format::RGB8_UNORM:  return 4;
        case Format::RG16F:       return 4;
        case Format::RGB16F:
        case Format::RGBA16F:     return 8;
        case Format::RGBA32F:     return 16;
        case Format::D24_UNORM:
        case Format::D32F:        return 4;
        default:                  return 4;
    }
}

} // namespace rhi::vk
