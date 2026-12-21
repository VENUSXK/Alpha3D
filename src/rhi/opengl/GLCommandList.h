#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/opengl.h"
#include "rhi/RHICommandList.h"

namespace rhi::gl {

class GLDevice;

class GLCommandList final : public RHICommandList {
public:
    explicit GLCommandList(GLDevice& device);
    ~GLCommandList() override = default;

    void Begin() override;
    void End() override;

    void BeginRendering(const RenderingInfo& info) override;
    void EndRendering() override;
    void ClearAttachments(bool clearColor, const ClearColorValue& color, bool clearDepth, float depth) override;

    void BindShader(ShaderHandle shader) override;
    void SetViewport(const ViewportState& viewport) override;
    ViewportState GetViewport() const override;
    void SetScissor(bool enable, const Rect2D& rect) override;
    void SetDepthState(const DepthState& state) override;
    void SetBlendState(const BlendState& state) override;
    void SetRasterState(const RasterState& state) override;
    void SetColorWriteMask(const ColorWriteMask& mask) override;
    void SetPrimitiveTopology(PrimitiveTopology topology) override;
    void SetVertexInput(const VertexInputDesc& layout) override;
    void BindVertexBuffer(uint32_t binding, BufferHandle buffer, std::size_t offset) override;
    void BindIndexBuffer(BufferHandle buffer, std::size_t offset, IndexType indexType) override;

    void BindTexture(uint32_t slot, TextureHandle texture, SamplerHandle sampler) override;
    void BindTextureView(uint32_t slot, TextureViewHandle view, SamplerHandle sampler) override;
    void UnbindTexture(uint32_t slot) override;
    void BindUniformBuffer(uint32_t slot, BufferHandle buffer, std::size_t offset, std::size_t size) override;
    void PushConstants(ShaderStage stages, const void* data, std::size_t size, std::size_t offset) override;

    void SetUniformBool(const char* name, bool value) override;
    void SetUniformInt(const char* name, int value) override;
    void SetUniformFloat(const char* name, float value) override;
    void SetUniformVec2(const char* name, const glm::vec2& value) override;
    void SetUniformVec3(const char* name, const glm::vec3& value) override;
    void SetUniformVec4(const char* name, const glm::vec4& value) override;
    void SetUniformMat3(const char* name, const glm::mat3& value) override;
    void SetUniformMat4(const char* name, const glm::mat4& value) override;

    void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override;
    void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override;
    void GenerateMipmaps(TextureHandle texture) override;

    void Barrier(const TextureBarrierDesc& barrier) override;
    void WriteTimestamp(QueryHandle query) override;

    void BeginDebugLabel(const char* label) override;
    void EndDebugLabel() override;

    void InvalidateStateCache();

private:
    GLDevice& m_device;

    bool m_cacheValid = false;
    bool m_inRenderingScope = false;
    GLuint m_currentFbo = 0;

    ShaderHandle m_currentShader{};
    GLuint m_currentProgramId = 0;

    ViewportState m_viewport{};
    bool m_viewportValid = false;

    bool m_scissorEnabled = false;
    Rect2D m_scissorRect{};

    DepthState m_depthState{};
    BlendState m_blendState{};
    RasterState m_rasterState{};
    ColorWriteMask m_colorMask{};
    PrimitiveTopology m_topology = PrimitiveTopology::TriangleList;

    VertexInputDesc m_vertexLayout{};
    BufferHandle m_boundVbo{};
    std::size_t m_boundVboOffset = 0;
    BufferHandle m_boundEbo{};
    std::size_t m_boundEboOffset = 0;
    IndexType m_boundIndexType = IndexType::Uint32;
    GLuint m_boundVao = 0;

    static constexpr uint32_t kMaxTextureSlots = 32;
    std::array<GLuint, kMaxTextureSlots> m_boundSamplers{};
};

} // namespace rhi::gl
