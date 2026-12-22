#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/opengl.h"
#include "rhi/RHIDevice.h"

namespace rhi::gl {

class GLCommandList;

struct GLBufferRecord {
    uint32_t generation = 0;
    bool alive = false;
    GLuint id = 0;
    BufferDesc desc{};
};

struct GLTextureRecord {
    uint32_t generation = 0;
    bool alive = false;
    bool external = false; // true when wrapped via RHIGLInterop (non-owning)
    GLuint id = 0;
    GLenum target = GL_TEXTURE_2D;
    TextureDesc desc{};
};

struct GLTextureViewRecord {
    uint32_t generation = 0;
    bool alive = false;
    TextureViewDesc desc{};
};

struct GLSamplerRecord {
    uint32_t generation = 0;
    bool alive = false;
    GLuint id = 0;
    SamplerDesc desc{};
};

struct GLShaderRecord {
    uint32_t generation = 0;
    bool alive = false;
    GLuint programId = 0;
    ShaderReflection reflection{};
};

struct GLQueryRecord {
    uint32_t generation = 0;
    bool alive = false;
    GLuint id = 0;
};

struct FBOAttachmentKey {
    uint64_t texturePack = 0;
    uint32_t mipLevel = 0;
    uint32_t layer = 0;
    bool layered = false;

    bool operator==(const FBOAttachmentKey& o) const noexcept {
        return texturePack == o.texturePack &&
               mipLevel == o.mipLevel &&
               layer == o.layer &&
               layered == o.layered;
    }
};

struct FBOCacheKey {
    FBOAttachmentKey color0{};
    bool hasColor0 = false;
    FBOAttachmentKey depth{};
    bool hasDepth = false;

    bool operator==(const FBOCacheKey& o) const noexcept {
        return hasColor0 == o.hasColor0 &&
               hasDepth == o.hasDepth &&
               (!hasColor0 || color0 == o.color0) &&
               (!hasDepth || depth == o.depth);
    }
};

struct FBOCacheKeyHasher {
    std::size_t operator()(const FBOCacheKey& k) const noexcept;
};

struct VAOCacheKey {
    uint64_t vboPack = 0;
    std::size_t vboOffset = 0;
    uint64_t eboPack = 0;
    uint32_t stride = 0;
    uint64_t attributesHash = 0;

    bool operator==(const VAOCacheKey& o) const noexcept {
        return vboPack == o.vboPack &&
               vboOffset == o.vboOffset &&
               eboPack == o.eboPack &&
               stride == o.stride &&
               attributesHash == o.attributesHash;
    }
};

struct VAOCacheKeyHasher {
    std::size_t operator()(const VAOCacheKey& k) const noexcept;
};

class GLDevice final : public RHIDevice {
public:
    explicit GLDevice(bool enableValidation);
    ~GLDevice() override;

    BackendType GetBackendType() const override { return BackendType::OpenGL; }
    const RHICapabilities& GetCapabilities() const override { return m_caps; }

    void BeginFrame() override;
    void EndFrame() override;
    uint32_t GetCurrentFrameIndex() const override { return m_frameIndex; }

    RHICommandList& GetImmediateCommandList() override;
    void Submit(RHICommandList& cmd) override;

    BufferHandle CreateBuffer(const BufferDesc& desc) override;
    void DestroyBuffer(BufferHandle handle) override;
    void UpdateBuffer(BufferHandle handle, std::size_t offset, std::size_t size, const void* data) override;

    TextureHandle CreateTexture(const TextureDesc& desc) override;
    void DestroyTexture(TextureHandle handle) override;
    void UploadTextureData(
        TextureHandle handle,
        uint32_t mipLevel,
        uint32_t x,
        uint32_t y,
        uint32_t z,
        uint32_t width,
        uint32_t height,
        uint32_t depth,
        PixelDataFormat dataFormat,
        const void* pixels
    ) override;
    bool ReadTextureData(
        TextureHandle handle,
        uint32_t mipLevel,
        uint32_t x,
        uint32_t y,
        uint32_t z,
        uint32_t width,
        uint32_t height,
        uint32_t depth,
        PixelDataFormat dataFormat,
        std::size_t outByteSize,
        void* outPixels
    ) override;
    void GenerateMipmaps(TextureHandle handle) override;
    void UpdateTextureSampler(TextureHandle handle, const SamplerDesc& samplerDesc) override;

    TextureViewHandle CreateTextureView(const TextureViewDesc& desc) override;
    void DestroyTextureView(TextureViewHandle handle) override;

    SamplerHandle CreateSampler(const SamplerDesc& desc) override;
    void DestroySampler(SamplerHandle handle) override;

    ShaderHandle CreateShaderProgram(const ShaderProgramDesc& desc) override;
    void DestroyShader(ShaderHandle handle) override;
    const ShaderReflection* GetShaderReflection(ShaderHandle handle) const override;

    QueryHandle CreateTimestampQuery() override;
    void DestroyTimestampQuery(QueryHandle handle) override;
    bool TryGetTimestampResult(QueryHandle handle, uint64_t& outNanoseconds) override;

    // Internal accessors for GLCommandList
    const GLBufferRecord* GetBuffer(BufferHandle handle) const;
    const GLTextureRecord* GetTexture(TextureHandle handle) const;
    const GLTextureViewRecord* GetTextureView(TextureViewHandle handle) const;
    const GLSamplerRecord* GetSampler(SamplerHandle handle) const;
    const GLShaderRecord* GetShader(ShaderHandle handle) const;
    const GLQueryRecord* GetQuery(QueryHandle handle) const;

    static constexpr std::size_t kMaxPushConstantBytes = 256;
    GLuint GetEmptyVAO() const { return m_emptyVao; }
    GLuint GetPushConstantUBO() const { return m_pushConstantUbo; }
    GLuint GetOrCreateFBO(const FBOCacheKey& key);
    GLuint GetOrCreateVAO(
        const VertexInputDesc& layout,
        BufferHandle vbo,
        std::size_t vboOffset,
        BufferHandle ebo
    );

private:
    void ApplyTextureSamplerParams(GLuint texId, const SamplerDesc& sampler, uint32_t mipLevels);
    void EvictFBOsForTexture(uint64_t texturePack);
    void EvictVAOsForBuffer(uint64_t bufferPack);

    RHICapabilities m_caps{};
    uint32_t m_frameIndex = 0;
    GLuint m_emptyVao = 0;
    GLuint m_pushConstantUbo = 0;

    std::vector<GLBufferRecord> m_buffers;
    std::vector<uint32_t> m_freeBuffers;

    std::vector<GLTextureRecord> m_textures;
    std::vector<uint32_t> m_freeTextures;

    std::vector<GLTextureViewRecord> m_textureViews;
    std::vector<uint32_t> m_freeTextureViews;

    std::vector<GLSamplerRecord> m_samplers;
    std::vector<uint32_t> m_freeSamplers;

    std::vector<GLShaderRecord> m_shaders;
    std::vector<uint32_t> m_freeShaders;

    std::vector<GLQueryRecord> m_queries;
    std::vector<uint32_t> m_freeQueries;

    std::unordered_map<FBOCacheKey, GLuint, FBOCacheKeyHasher> m_fboCache;
    std::unordered_map<VAOCacheKey, GLuint, VAOCacheKeyHasher> m_vaoCache;

    std::unique_ptr<GLCommandList> m_commandList;
};

} // namespace rhi::gl
