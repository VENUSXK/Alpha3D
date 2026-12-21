#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"

namespace rhi {

class RHICommandList {
public:
    virtual ~RHICommandList() = default;

    virtual void Begin() = 0;
    virtual void End() = 0;

    // Dynamic Rendering (Vulkan 1.3/1.4 vkCmdBeginRendering / vkCmdEndRendering)
    virtual void BeginRendering(const RenderingInfo& info) = 0;
    virtual void EndRendering() = 0;
    // Clears color and/or depth attachments inside an active rendering scope (maps to vkCmdClearAttachments / glClear)
    virtual void ClearAttachments(bool clearColor, const ClearColorValue& color, bool clearDepth, float depth = 1.0f) = 0;

    // Shader Objects & Dynamic Graphics State (VK_EXT_shader_object + extended_dynamic_state3 + vertex_input_dynamic_state)
    virtual void BindShader(ShaderHandle shader) = 0;
    virtual void SetViewport(const ViewportState& viewport) = 0;
    virtual ViewportState GetViewport() const = 0;
    virtual void SetScissor(bool enable, const Rect2D& rect = {}) = 0;
    virtual void SetDepthState(const DepthState& state) = 0;
    virtual void SetBlendState(const BlendState& state) = 0;
    virtual void SetRasterState(const RasterState& state) = 0;
    virtual void SetColorWriteMask(const ColorWriteMask& mask) = 0;
    virtual void SetPrimitiveTopology(PrimitiveTopology topology) = 0;
    virtual void SetVertexInput(const VertexInputDesc& layout) = 0;
    virtual void BindVertexBuffer(uint32_t binding, BufferHandle buffer, std::size_t offset = 0) = 0;
    virtual void BindIndexBuffer(BufferHandle buffer, std::size_t offset = 0, IndexType indexType = IndexType::Uint32) = 0;

    // Resource Binding & Push Data (VK_EXT_descriptor_heap + vkCmdPushDataEXT ready)
    virtual void BindTexture(uint32_t slot, TextureHandle texture, SamplerHandle sampler = {}) = 0;
    virtual void BindTextureView(uint32_t slot, TextureViewHandle view, SamplerHandle sampler = {}) = 0;
    virtual void UnbindTexture(uint32_t slot) = 0;
    virtual void BindUniformBuffer(uint32_t slot, BufferHandle buffer, std::size_t offset = 0, std::size_t size = 0) = 0;
    virtual void PushConstants(ShaderStage stages, const void* data, std::size_t size, std::size_t offset = 0) = 0;

    // Transitional M1-M2 GLSL uniform setters (cached locations; replaced by ConstantBuffer + PushConstants in M3 Slang)
    virtual void SetUniformBool(const char* name, bool value) = 0;
    virtual void SetUniformInt(const char* name, int value) = 0;
    virtual void SetUniformFloat(const char* name, float value) = 0;
    virtual void SetUniformVec2(const char* name, const glm::vec2& value) = 0;
    virtual void SetUniformVec3(const char* name, const glm::vec3& value) = 0;
    virtual void SetUniformVec4(const char* name, const glm::vec4& value) = 0;
    virtual void SetUniformMat3(const char* name, const glm::mat3& value) = 0;
    virtual void SetUniformMat4(const char* name, const glm::mat4& value) = 0;

    // Drawing & Mipmap Commands
    virtual void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0) = 0;
    virtual void DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0, int32_t vertexOffset = 0, uint32_t firstInstance = 0) = 0;
    virtual void GenerateMipmaps(TextureHandle texture) = 0;

    // Synchronization2 + Unified Image Layouts
    virtual void Barrier(const TextureBarrierDesc& barrier) = 0;

    // GPU Timestamp Queries (VkQueryPool / GL_TIMESTAMP)
    virtual void WriteTimestamp(QueryHandle query) = 0;

    // Debug Utils (GL_KHR_debug / VK_EXT_debug_utils)
    virtual void BeginDebugLabel(const char* label) = 0;
    virtual void EndDebugLabel() = 0;
};

class ScopedDebugLabel {
public:
    ScopedDebugLabel(RHICommandList& cmd, const char* label) : m_cmd(cmd) {
        m_cmd.BeginDebugLabel(label);
    }
    ~ScopedDebugLabel() {
        m_cmd.EndDebugLabel();
    }
    ScopedDebugLabel(const ScopedDebugLabel&) = delete;
    ScopedDebugLabel& operator=(const ScopedDebugLabel&) = delete;

private:
    RHICommandList& m_cmd;
};

} // namespace rhi
