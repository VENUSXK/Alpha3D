#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/opengl.h"
#include "rhi/RHITypes.h"

namespace rhi::gl {

inline uint32_t CalculateFullMipLevels(uint32_t width, uint32_t height, uint32_t depth = 1) {
    const uint32_t maxDim = std::max({ width, height, depth, 1u });
    return static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(maxDim)))) + 1u;
}

inline GLenum ToGLTextureTarget(TextureType type) {
    switch (type) {
        case TextureType::Tex2D:        return GL_TEXTURE_2D;
        case TextureType::Tex2DArray:   return GL_TEXTURE_2D_ARRAY;
        case TextureType::Tex3D:        return GL_TEXTURE_3D;
        case TextureType::TexCube:      return GL_TEXTURE_CUBE_MAP;
        case TextureType::TexCubeArray: return GL_TEXTURE_CUBE_MAP_ARRAY;
    }
    return GL_TEXTURE_2D;
}

inline GLenum ToGLInternalFormat(Format format) {
    switch (format) {
        case Format::RGBA8_UNORM: return GL_RGBA8;
        case Format::RGB8_UNORM:  return GL_RGB8;
        case Format::RG16F:       return GL_RG16F;
        case Format::RGB16F:      return GL_RGB16F;
        case Format::RGBA16F:     return GL_RGBA16F;
        case Format::RGBA32F:     return GL_RGBA32F;
        case Format::D24_UNORM:   return GL_DEPTH_COMPONENT24;
        case Format::D32F:        return GL_DEPTH_COMPONENT32F;
        case Format::Undefined:   break;
    }
    return GL_RGBA8;
}

inline bool IsDepthFormat(Format format) {
    return format == Format::D24_UNORM || format == Format::D32F;
}

inline void ToGLPixelFormatAndType(PixelDataFormat dataFormat, GLenum& outFormat, GLenum& outType, int& outAlignment) {
    switch (dataFormat) {
        case PixelDataFormat::RGBA8_UBYTE:
            outFormat = GL_RGBA;
            outType = GL_UNSIGNED_BYTE;
            outAlignment = 4;
            return;
        case PixelDataFormat::RGB8_UBYTE:
            outFormat = GL_RGB;
            outType = GL_UNSIGNED_BYTE;
            outAlignment = 1;
            return;
        case PixelDataFormat::BGRA8_UBYTE:
            outFormat = GL_BGRA;
            outType = GL_UNSIGNED_BYTE;
            outAlignment = 4;
            return;
        case PixelDataFormat::RGB32_FLOAT:
            outFormat = GL_RGB;
            outType = GL_FLOAT;
            outAlignment = 4;
            return;
        case PixelDataFormat::RGBA32_FLOAT:
            outFormat = GL_RGBA;
            outType = GL_FLOAT;
            outAlignment = 4;
            return;
    }
    outFormat = GL_RGBA;
    outType = GL_UNSIGNED_BYTE;
    outAlignment = 4;
}

inline GLint ToGLMinFilter(FilterMode minFilter, MipmapMode mipmapMode) {
    if (mipmapMode == MipmapMode::None) {
        return minFilter == FilterMode::Nearest ? GL_NEAREST : GL_LINEAR;
    }
    if (mipmapMode == MipmapMode::Nearest) {
        return minFilter == FilterMode::Nearest ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_NEAREST;
    }
    return minFilter == FilterMode::Nearest ? GL_NEAREST_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_LINEAR;
}

inline GLint ToGLMagFilter(FilterMode magFilter) {
    return magFilter == FilterMode::Nearest ? GL_NEAREST : GL_LINEAR;
}

inline GLint ToGLWrap(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:         return GL_REPEAT;
        case AddressMode::MirroredRepeat: return GL_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge:    return GL_CLAMP_TO_EDGE;
    }
    return GL_CLAMP_TO_EDGE;
}

inline GLenum ToGLCompareOp(CompareOp op) {
    switch (op) {
        case CompareOp::Never:        return GL_NEVER;
        case CompareOp::Less:         return GL_LESS;
        case CompareOp::Equal:        return GL_EQUAL;
        case CompareOp::LessEqual:    return GL_LEQUAL;
        case CompareOp::Greater:      return GL_GREATER;
        case CompareOp::NotEqual:     return GL_NOTEQUAL;
        case CompareOp::GreaterEqual: return GL_GEQUAL;
        case CompareOp::Always:       return GL_ALWAYS;
    }
    return GL_LESS;
}

inline GLenum ToGLBlendFactor(BlendFactor factor) {
    switch (factor) {
        case BlendFactor::Zero:             return GL_ZERO;
        case BlendFactor::One:              return GL_ONE;
        case BlendFactor::SrcColor:         return GL_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return GL_ONE_MINUS_SRC_COLOR;
        case BlendFactor::SrcAlpha:         return GL_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
        case BlendFactor::DstAlpha:         return GL_DST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
        case BlendFactor::DstColor:         return GL_DST_COLOR;
        case BlendFactor::OneMinusDstColor: return GL_ONE_MINUS_DST_COLOR;
    }
    return GL_ONE;
}

inline GLenum ToGLCullFace(CullMode mode) {
    switch (mode) {
        case CullMode::Front: return GL_FRONT;
        case CullMode::Back:  return GL_BACK;
        case CullMode::None:  break;
    }
    return GL_BACK;
}

inline GLenum ToGLFrontFace(FrontFace face) {
    return face == FrontFace::Clockwise ? GL_CW : GL_CCW;
}

inline GLenum ToGLTopology(PrimitiveTopology topology) {
    switch (topology) {
        case PrimitiveTopology::TriangleList:  return GL_TRIANGLES;
        case PrimitiveTopology::TriangleStrip: return GL_TRIANGLE_STRIP;
    }
    return GL_TRIANGLES;
}

inline GLint VertexFormatComponentCount(VertexFormat fmt) {
    switch (fmt) {
        case VertexFormat::Float1: return 1;
        case VertexFormat::Float2: return 2;
        case VertexFormat::Float3: return 3;
        case VertexFormat::Float4: return 4;
    }
    return 3;
}

inline GLenum ToGLIndexType(IndexType type) {
    return type == IndexType::Uint16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
}

inline std::size_t IndexTypeByteSize(IndexType type) {
    return type == IndexType::Uint16 ? sizeof(uint16_t) : sizeof(uint32_t);
}

} // namespace rhi::gl
