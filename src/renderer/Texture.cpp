#include "renderer/Texture.h"

#include <cstdio>
#include <assimp/texture.h>

#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "stb_image.h"

namespace {
rhi::TextureHandle g_defaultBlack{};
rhi::TextureHandle g_defaultWhite{};
rhi::TextureHandle g_defaultNormal{};
} // namespace

rhi::TextureHandle DefaultTextures::Black() {
    if (!g_defaultBlack) g_defaultBlack = Create({ 0, 0, 0, 255 }, "DefaultTex_Black");
    return g_defaultBlack;
}

rhi::TextureHandle DefaultTextures::White() {
    if (!g_defaultWhite) g_defaultWhite = Create({ 255, 255, 255, 255 }, "DefaultTex_White");
    return g_defaultWhite;
}

rhi::TextureHandle DefaultTextures::Normal() {
    if (!g_defaultNormal) g_defaultNormal = Create({ 128, 128, 255, 255 }, "DefaultTex_Normal");
    return g_defaultNormal;
}

void DefaultTextures::Shutdown() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (g_defaultBlack) device.DestroyTexture(g_defaultBlack);
        if (g_defaultWhite) device.DestroyTexture(g_defaultWhite);
        if (g_defaultNormal) device.DestroyTexture(g_defaultNormal);
    }
    g_defaultBlack = {};
    g_defaultWhite = {};
    g_defaultNormal = {};
}

rhi::TextureHandle DefaultTextures::Create(std::array<unsigned char, 4> color, const char* debugName) {
    rhi::RHIDevice& device = rhi::GetDevice();
    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.width = 1;
    desc.height = 1;
    desc.mipLevels = 1;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::Repeat;
    desc.defaultSampler.addressV = rhi::AddressMode::Repeat;
    desc.debugName = debugName;

    rhi::TextureHandle handle = device.CreateTexture(desc);
    device.UploadTextureData(handle, 0, 0, 0, 0, 1, 1, 1, rhi::PixelDataFormat::RGBA8_UBYTE, color.data());
    return handle;
}

Texture::Texture(aiString texName, const std::string& directory, const std::string& typeName, const aiTexture* embedded) {
    const bool loaded = embedded
        ? LoadEmbedded(m_handle, *embedded, texName.C_Str())
        : Load2DRHI(m_handle, directory + '/' + texName.C_Str(), rhi::AddressMode::Repeat, texName.C_Str());
    if (!loaded) {
        m_handle = typeName == "normal" ? DefaultTextures::Normal() : DefaultTextures::White();
        LOG_ERROR("Failed to load model texture '{}'", texName.C_Str());
    }
    this->mType = typeName;
    this->mName = texName.C_Str();
}

Texture::DecodedImage::DecodedImage(DecodedImage&& other) noexcept
    : width(other.width)
    , height(other.height)
    , uploadFormat(other.uploadFormat)
    , pixels(other.pixels)
    , ownsPixels(other.ownsPixels) {
    other.width = 0;
    other.height = 0;
    other.pixels = nullptr;
    other.ownsPixels = false;
}

Texture::DecodedImage& Texture::DecodedImage::operator=(DecodedImage&& other) noexcept {
    if (this != &other) {
        Reset();
        width = other.width;
        height = other.height;
        uploadFormat = other.uploadFormat;
        pixels = other.pixels;
        ownsPixels = other.ownsPixels;
        other.width = 0;
        other.height = 0;
        other.pixels = nullptr;
        other.ownsPixels = false;
    }
    return *this;
}

void Texture::DecodedImage::Reset() {
    if (ownsPixels && pixels) {
        stbi_image_free(const_cast<void*>(pixels));
    }
    width = 0;
    height = 0;
    pixels = nullptr;
    ownsPixels = false;
}

void Texture::SetFlipVerticallyOnLoad(bool flip) {
    stbi_set_flip_vertically_on_load(flip ? 1 : 0);
}

Texture::DecodedImage Texture::DecodeEmbeddedToMemory(const aiTexture& embedded) {
    DecodedImage result{};
    if (embedded.mHeight == 0) {
        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* decoded = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(embedded.pcData),
            static_cast<int>(embedded.mWidth),
            &width,
            &height,
            &channels,
            STBI_rgb_alpha
        );
        if (!decoded || width <= 0 || height <= 0) {
            stbi_image_free(decoded);
            return result;
        }
        result.width = width;
        result.height = height;
        result.uploadFormat = rhi::PixelDataFormat::RGBA8_UBYTE;
        result.pixels = decoded;
        result.ownsPixels = true;
    } else {
        result.width = static_cast<int>(embedded.mWidth);
        result.height = static_cast<int>(embedded.mHeight);
        result.uploadFormat = rhi::PixelDataFormat::BGRA8_UBYTE;
        result.pixels = embedded.pcData;
        result.ownsPixels = false;
    }
    return result;
}

bool Texture::UploadDecoded2DRHI(rhi::TextureHandle& outTexture, const DecodedImage& decoded, const char* debugName) {
    if (!decoded.IsValid()) return false;

    rhi::RHIDevice& device = rhi::GetDevice();
    if (outTexture) {
        device.DestroyTexture(outTexture);
        outTexture = {};
    }

    // Color maps are converted from sRGB by the PBR shaders; data maps stay linear.
    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.width = static_cast<uint32_t>(decoded.width);
    desc.height = static_cast<uint32_t>(decoded.height);
    desc.mipLevels = 0; // Full mipmap pyramid
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst | rhi::TextureUsage::TransferSrc;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::Repeat;
    desc.defaultSampler.addressV = rhi::AddressMode::Repeat;
    desc.debugName = debugName;

    outTexture = device.CreateTexture(desc);
    device.UploadTextureData(
        outTexture,
        0,
        0, 0, 0,
        static_cast<uint32_t>(decoded.width),
        static_cast<uint32_t>(decoded.height),
        1,
        decoded.uploadFormat,
        decoded.pixels
    );
    device.GenerateMipmaps(outTexture);
    return true;
}

bool Texture::LoadEmbedded(rhi::TextureHandle& outTexture, const aiTexture& embedded, const char* debugName) {
    SetFlipVerticallyOnLoad(false);
    DecodedImage decoded = DecodeEmbeddedToMemory(embedded);
    return UploadDecoded2DRHI(outTexture, decoded, debugName);
}

Texture::Texture(const std::string& path) {
    int nrChannels = 0;
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &nrChannels, 0);
    if (data && width > 0 && height > 0) {
        rhi::RHIDevice& device = rhi::GetDevice();
        rhi::TextureDesc desc{};
        desc.type = rhi::TextureType::Tex2D;
        desc.format = (nrChannels == 4) ? rhi::Format::RGBA8_UNORM : rhi::Format::RGB8_UNORM;
        desc.width = static_cast<uint32_t>(width);
        desc.height = static_cast<uint32_t>(height);
        desc.mipLevels = 0;
        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst | rhi::TextureUsage::TransferSrc;
        desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
        desc.defaultSampler.mipmapMode = rhi::MipmapMode::None;
        desc.defaultSampler.addressU = rhi::AddressMode::Repeat;
        desc.defaultSampler.addressV = rhi::AddressMode::Repeat;
        desc.debugName = path.c_str();

        m_handle = device.CreateTexture(desc);
        device.UploadTextureData(
            m_handle,
            0,
            0, 0, 0,
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            1,
            (nrChannels == 4) ? rhi::PixelDataFormat::RGBA8_UBYTE : rhi::PixelDataFormat::RGB8_UBYTE,
            data
        );
        device.GenerateMipmaps(m_handle);
        LOG_INFO("Texture loaded: {}", path);
    } else {
        m_handle = DefaultTextures::White();
        LOG_ERROR("Failed to load texture: {}", path);
    }
    stbi_image_free(data);
}

void Texture::Bind(unsigned int slot) const {
    if (!rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindTexture(slot, m_handle);
}

bool Texture::Load2DRHI(
    rhi::TextureHandle& outTexture,
    const std::string& path,
    rhi::AddressMode wrapMode,
    const char* debugName
) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
    if (!data || width <= 0 || height <= 0) {
        LOG_ERROR("Failed to load texture: {}", path);
        stbi_image_free(data);
        return false;
    }

    rhi::RHIDevice& device = rhi::GetDevice();
    if (outTexture) {
        device.DestroyTexture(outTexture);
        outTexture = {};
    }

    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);
    desc.mipLevels = 0; // Full mipmap pyramid
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst | rhi::TextureUsage::TransferSrc;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
    desc.defaultSampler.addressU = wrapMode;
    desc.defaultSampler.addressV = wrapMode;
    desc.debugName = debugName ? debugName : path.c_str();

    outTexture = device.CreateTexture(desc);
    device.UploadTextureData(
        outTexture,
        0,
        0, 0, 0,
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        1,
        rhi::PixelDataFormat::RGBA8_UBYTE,
        data
    );
    device.GenerateMipmaps(outTexture);
    stbi_image_free(data);
    return true;
}

bool Texture::Load3DRHI(
    rhi::TextureHandle& outTexture,
    uint32_t size,
    const std::string& pathTemplate,
    const char* debugName
) {
    if (size == 0) return false;

    rhi::RHIDevice& device = rhi::GetDevice();
    if (outTexture) {
        device.DestroyTexture(outTexture);
        outTexture = {};
    }

    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex3D;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.width = size;
    desc.height = size;
    desc.depthOrLayers = size;
    desc.mipLevels = 0; // Full 3D mipmap pyramid
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst | rhi::TextureUsage::TransferSrc;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.mipmapMode = rhi::MipmapMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::Repeat;
    desc.defaultSampler.addressV = rhi::AddressMode::Repeat;
    desc.defaultSampler.addressW = rhi::AddressMode::Repeat;
    desc.debugName = debugName;

    outTexture = device.CreateTexture(desc);

    for (uint32_t layer = 0; layer < size; ++layer) {
        char path[512] = {};
        std::snprintf(path, sizeof(path), pathTemplate.c_str(), layer);

        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* data = stbi_load(path, &width, &height, &channels, STBI_rgb_alpha);
        if (!data || width != static_cast<int>(size) || height != static_cast<int>(size)) {
            LOG_ERROR("Failed to load 3D texture layer: {}", path);
            stbi_image_free(data);
            device.DestroyTexture(outTexture);
            outTexture = {};
            return false;
        }

        device.UploadTextureData(
            outTexture,
            0,
            0, 0, layer,
            size, size, 1,
            rhi::PixelDataFormat::RGBA8_UBYTE,
            data
        );
        stbi_image_free(data);
    }

    device.GenerateMipmaps(outTexture);
    return true;
}
