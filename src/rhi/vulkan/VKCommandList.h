#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vulkan/vulkan.h>

#include "rhi/RHICommandList.h"

namespace rhi::vk {

class VKDevice;

class VKCommandList final : public RHICommandList {
public:
    static constexpr uint32_t kMaxTextureSlots = 32;
    static constexpr uint32_t kMaxUboSlots = 16;
    static constexpr std::size_t kMaxPushDataBytes = 256;

    explicit VKCommandList(VKDevice& device);
    ~VKCommandList() override = default;

    VkCommandBuffer GetCurrentVkCommandBuffer() const { return m_cmd; }
    bool IsRecording() const { return m_recording; }
    bool IsInRenderingScope() const { return m_inRenderingScope; }

    void Begin() override;
    void End() override;

    void BeginRendering(const RenderingInfo& info) override;
    void EndRendering() override;
    void ClearAttachments(bool clearColor, const ClearColorValue& color, bool clearDepth, float depth = 1.0f) override;

    void BindShader(ShaderHandle shader) override;
    void SetViewport(const ViewportState& viewport) override;
    ViewportState GetViewport() const override;
    void SetScissor(bool enable, const Rect2D& rect = {}) override;
    void SetDepthState(const DepthState& state) override;
    void SetBlendState(const BlendState& state) override;
    void SetRasterState(const RasterState& state) override;
    void SetColorWriteMask(const ColorWriteMask& mask) override;
    void SetPrimitiveTopology(PrimitiveTopology topology) override;
    void SetVertexInput(const VertexInputDesc& layout) override;
    void BindVertexBuffer(uint32_t binding, BufferHandle buffer, std::size_t offset = 0) override;
    void BindIndexBuffer(BufferHandle buffer, std::size_t offset = 0, IndexType indexType = IndexType::Uint32) override;

    void BindTexture(uint32_t slot, TextureHandle texture, SamplerHandle sampler = {}) override;
    void BindTextureView(uint32_t slot, TextureViewHandle view, SamplerHandle sampler = {}) override;
    void UnbindTexture(uint32_t slot) override;
    void BindUniformBuffer(uint32_t slot, BufferHandle buffer, std::size_t offset = 0, std::size_t size = 0) override;
    void PushConstants(ShaderStage stages, const void* data, std::size_t size, std::size_t offset = 0) override;

    void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0) override;
    void DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0, int32_t vertexOffset = 0, uint32_t firstInstance = 0) override;
    void GenerateMipmaps(TextureHandle texture) override;

    void Barrier(const TextureBarrierDesc& barrier) override;

    void WriteTimestamp(QueryHandle query) override;

    void BeginDebugLabel(const char* label) override;
    void EndDebugLabel() override;

    // Called by Editor when rendering ImGui onto the active swapchain image via Dynamic Rendering
    void DrawImGuiToSwapchain();

private:
    void ResetCommandBufferState();
    void ApplyDefaultDynamicStates();
    void FlushDrawStateAndPushData();

    VKDevice& m_device;
    VkCommandBuffer m_cmd = VK_NULL_HANDLE;
    bool m_recording = false;
    bool m_inRenderingScope = false;
    bool m_renderingToSwapchain = false;
    bool m_heapsBound = false;

    ShaderHandle m_currentShader{};
    ViewportState m_viewport{};
    bool m_viewportValid = false;
    bool m_scissorEnabled = false;
    Rect2D m_scissorRect{};
    Rect2D m_activeRenderArea{};

    DepthState m_depthState{};
    BlendState m_blendState{};
    RasterState m_rasterState{};
    ColorWriteMask m_colorMask{};
    PrimitiveTopology m_topology = PrimitiveTopology::TriangleList;
    VertexInputDesc m_vertexLayout{};
    bool m_vertexInputDirty = true;

    struct BoundTextureSlot {
        TextureHandle texture{};
        SamplerHandle sampler{};
        uint32_t combinedDescIndex = 0;
    };
    struct BoundUboSlot {
        BufferHandle buffer{};
        uint32_t bufferDescIndex = 0;
    };

    std::array<BoundTextureSlot, kMaxTextureSlots> m_boundTextures{};
    std::array<BoundUboSlot, kMaxUboSlots> m_boundUbos{};
    std::array<uint8_t, kMaxPushDataBytes> m_userPushBytes{};
};

} // namespace rhi::vk
