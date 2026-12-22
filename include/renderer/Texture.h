#pragma once

#include <array>
#include <string>
#include <assimp/types.h>

#include "core/Log.h"
#include "rhi/RHITypes.h"

struct aiTexture;

class DefaultTextures {
public:
    static rhi::TextureHandle Black();
    static rhi::TextureHandle White();
    static rhi::TextureHandle Normal();
    static void Shutdown();

private:
    static rhi::TextureHandle Create(std::array<unsigned char, 4> color, const char* debugName);
};

class Texture {
public:
    struct DecodedImage {
        int width = 0;
        int height = 0;
        rhi::PixelDataFormat uploadFormat = rhi::PixelDataFormat::RGBA8_UBYTE;
        const void* pixels = nullptr;
        bool ownsPixels = false;

        DecodedImage() = default;
        ~DecodedImage() { Reset(); }
        DecodedImage(const DecodedImage&) = delete;
        DecodedImage& operator=(const DecodedImage&) = delete;
        DecodedImage(DecodedImage&& other) noexcept;
        DecodedImage& operator=(DecodedImage&& other) noexcept;

        bool IsValid() const { return pixels != nullptr && width > 0 && height > 0; }
        void Reset();
    };

    explicit Texture(const std::string& path);
    Texture(aiString texName, const std::string& directory, const std::string& typeName, const aiTexture* embedded = nullptr);
    Texture(rhi::TextureHandle handle, const std::string& type, aiString name = {})
        : m_handle(handle), mType(type), mName(name) {
    }

    ~Texture() = default;

    rhi::TextureHandle GetHandle() const { return m_handle; }
    aiString GetTexName() const { return mName; }
    const std::string& GetType() const { return mType; }

    static void SetFlipVerticallyOnLoad(bool flip);
    // Pure CPU decode (thread-safe as long as SetFlipVerticallyOnLoad is called on main thread beforehand).
    static DecodedImage DecodeEmbeddedToMemory(const aiTexture& embedded);
    // Must be called on the render/main thread (uploads to GPU and generates mipmaps).
    static bool UploadDecoded2DRHI(rhi::TextureHandle& outTexture, const DecodedImage& decoded, const char* debugName = nullptr);
    static bool LoadEmbedded(rhi::TextureHandle& outTexture, const aiTexture& embedded, const char* debugName = nullptr);
    static bool Load2DRHI(
        rhi::TextureHandle& outTexture,
        const std::string& path,
        rhi::AddressMode wrapMode = rhi::AddressMode::Repeat,
        const char* debugName = nullptr
    );
    static bool Load3DRHI(
        rhi::TextureHandle& outTexture,
        uint32_t size,
        const std::string& pathTemplate,
        const char* debugName = nullptr
    );

    void Bind(unsigned int slot = 0) const;

private:
    rhi::TextureHandle m_handle{};
    int width = 128;
    int height = 128;
    std::string mType;
    aiString mName;
};
