#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "rhi/RHICommandList.h"
#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"
#include "rhi/ShaderReflection.h"

namespace rhi {

class RHIDevice {
public:
    static constexpr uint32_t kMaxFramesInFlight = 2;

    virtual ~RHIDevice() = default;

    virtual BackendType GetBackendType() const = 0;
    virtual const RHICapabilities& GetCapabilities() const = 0;

    // Frame lifecycle (Frames in Flight = 2 in Vulkan; direct single-slot pass-through in OpenGL)
    virtual void BeginFrame() = 0;
    virtual void EndFrame() = 0;
    virtual uint32_t GetCurrentFrameIndex() const = 0;
    virtual void OnResize(uint32_t /*width*/, uint32_t /*height*/) {}
    virtual void WaitIdle() {}

    virtual RHICommandList& GetImmediateCommandList() = 0;
    virtual void Submit(RHICommandList& cmd) = 0;

    // Buffers
    virtual BufferHandle CreateBuffer(const BufferDesc& desc) = 0;
    virtual void DestroyBuffer(BufferHandle handle) = 0;
    virtual void UpdateBuffer(BufferHandle handle, std::size_t offset, std::size_t size, const void* data) = 0;

    // Textures & Views
    virtual TextureHandle CreateTexture(const TextureDesc& desc) = 0;
    virtual void DestroyTexture(TextureHandle handle) = 0;
    virtual void UploadTextureData(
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
    ) = 0;
    virtual bool ReadTextureData(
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
    ) = 0;
    virtual void GenerateMipmaps(TextureHandle handle) = 0;
    virtual void UpdateTextureSampler(TextureHandle handle, const SamplerDesc& samplerDesc) = 0;

    virtual TextureViewHandle CreateTextureView(const TextureViewDesc& desc) = 0;
    virtual void DestroyTextureView(TextureViewHandle handle) = 0;

    // Samplers
    virtual SamplerHandle CreateSampler(const SamplerDesc& desc) = 0;
    virtual void DestroySampler(SamplerHandle handle) = 0;

    // Shaders (VK_EXT_shader_object / GL Program)
    virtual ShaderHandle CreateShaderProgram(const ShaderProgramDesc& desc) = 0;
    virtual void DestroyShader(ShaderHandle handle) = 0;
    virtual const ShaderReflection* GetShaderReflection(ShaderHandle handle) const = 0;

    // Timestamp Queries (returns GPU timestamp in nanoseconds when available)
    virtual QueryHandle CreateTimestampQuery() = 0;
    virtual void DestroyTimestampQuery(QueryHandle handle) = 0;
    virtual bool TryGetTimestampResult(QueryHandle handle, uint64_t& outNanoseconds) = 0;
};

// Global device lifecycle for the engine instance
bool InitDevice(BackendType backend, bool enableValidation = true, void* nativeWindowHandle = nullptr);
void ShutdownDevice();
bool HasDevice() noexcept;
RHIDevice& GetDevice();

} // namespace rhi
