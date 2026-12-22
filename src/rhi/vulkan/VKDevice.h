#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>
#include <vma/vk_mem_alloc.h>

#include "rhi/RHIDevice.h"
#include "VKCommandList.h"
#include "VKDescriptorHeap.h"
#include "VKShaderCache.h"

struct GLFWwindow;

namespace rhi::vk {

// Dynamic function pointer table for Vulkan 1.4 EXT extensions (SIGGRAPH 2026 baseline)
struct VKExtDispatch {
    // VK_EXT_debug_utils
    PFN_vkSetDebugUtilsObjectNameEXT setObjectName = nullptr;
    PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginDebugLabel = nullptr;
    PFN_vkCmdEndDebugUtilsLabelEXT cmdEndDebugLabel = nullptr;

    // VK_EXT_shader_object
    PFN_vkCreateShadersEXT createShaders = nullptr;
    PFN_vkDestroyShaderEXT destroyShader = nullptr;
    PFN_vkGetShaderBinaryDataEXT getShaderBinaryData = nullptr;
    PFN_vkCmdBindShadersEXT cmdBindShaders = nullptr;

    // VK_EXT_vertex_input_dynamic_state
    PFN_vkCmdSetVertexInputEXT cmdSetVertexInput = nullptr;

    // VK_EXT_extended_dynamic_state3
    PFN_vkCmdSetPolygonModeEXT cmdSetPolygonMode = nullptr;
    PFN_vkCmdSetRasterizationSamplesEXT cmdSetRasterizationSamples = nullptr;
    PFN_vkCmdSetSampleMaskEXT cmdSetSampleMask = nullptr;
    PFN_vkCmdSetAlphaToCoverageEnableEXT cmdSetAlphaToCoverageEnable = nullptr;
    PFN_vkCmdSetAlphaToOneEnableEXT cmdSetAlphaToOneEnable = nullptr;
    PFN_vkCmdSetLogicOpEnableEXT cmdSetLogicOpEnable = nullptr;
    PFN_vkCmdSetColorBlendEnableEXT cmdSetColorBlendEnable = nullptr;
    PFN_vkCmdSetColorBlendEquationEXT cmdSetColorBlendEquation = nullptr;
    PFN_vkCmdSetColorWriteMaskEXT cmdSetColorWriteMask = nullptr;
    PFN_vkCmdSetDepthClampEnableEXT cmdSetDepthClampEnable = nullptr;

    // VK_EXT_descriptor_heap
    PFN_vkGetPhysicalDeviceDescriptorSizeEXT getDescriptorSize = nullptr;
    PFN_vkWriteSamplerDescriptorsEXT writeSamplerDescriptors = nullptr;
    PFN_vkWriteResourceDescriptorsEXT writeResourceDescriptors = nullptr;
    PFN_vkCmdBindSamplerHeapEXT cmdBindSamplerHeap = nullptr;
    PFN_vkCmdBindResourceHeapEXT cmdBindResourceHeap = nullptr;
    PFN_vkCmdPushDataEXT cmdPushData = nullptr;
};

struct VKBufferRecord {
    uint32_t generation = 0;
    bool alive = false;
    BufferDesc desc{};
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkDeviceAddress gpuAddress = 0;
    void* mapped = nullptr;
    uint32_t staticDescIndex = UINT32_MAX;
    uint32_t currentDescIndex = UINT32_MAX;
};

struct VKTextureRecord {
    uint32_t generation = 0;
    bool alive = false;
    TextureDesc desc{};
    VkFormat vkFormat = VK_FORMAT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView defaultView = VK_NULL_HANDLE;
    VkImageViewCreateInfo defaultViewInfo{};
    VkSamplerCreateInfo defaultSamplerInfo{};
    uint32_t defaultCombinedDescIndex = UINT32_MAX;
    VkImageLayout currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Cached per-(mip, layer) 2D attachment views for Dynamic Rendering of layered/3D/cubemap/mip targets
    std::unordered_map<uint64_t, VkImageView> attachmentViewCache;
};

struct VKTextureViewRecord {
    uint32_t generation = 0;
    bool alive = false;
    TextureViewDesc desc{};
    VkImageView view = VK_NULL_HANDLE;
    VkImageViewCreateInfo viewInfo{};
    uint32_t combinedDescIndex = UINT32_MAX;
};

struct VKSamplerRecord {
    uint32_t generation = 0;
    bool alive = false;
    SamplerDesc desc{};
    VkSamplerCreateInfo samplerInfo{};
};

struct VKShaderRecord {
    uint32_t generation = 0;
    bool alive = false;
    VKShaderProgramObject program{};
};

struct VKQueryRecord {
    uint32_t generation = 0;
    bool alive = false;
    uint32_t queryIndex = UINT32_MAX;
    uint64_t submittedTimeline = 0;
};

struct VKFrameSlot {
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkSemaphore imageAvailableSemaphore = VK_NULL_HANDLE;
    uint64_t timelineValue = 0;

    // Per-frame linear Host-Visible Coherent buffer for dynamic UBO updates (zero CPU/GPU hazard!)
    VkBuffer dynamicUboBuffer = VK_NULL_HANDLE;
    VmaAllocation dynamicUboAlloc = VK_NULL_HANDLE;
    VkDeviceAddress dynamicUboGpuAddr = 0;
    uint8_t* dynamicUboMapped = nullptr;
    VkDeviceSize dynamicUboSize = 0;
    VkDeviceSize dynamicUboCursor = 0;
};

class VKDevice final : public RHIDevice {
public:
    static constexpr uint32_t kMaxTimestampQueries = 2048;
    static constexpr VkDeviceSize kDynamicUboBytesPerFrame = 8 * 1024 * 1024; // 8 MiB per frame

    VKDevice(GLFWwindow* window, bool enableValidation);
    ~VKDevice() override;

    bool IsInitialized() const { return m_initialized; }

    BackendType GetBackendType() const override { return BackendType::Vulkan; }
    const RHICapabilities& GetCapabilities() const override { return m_caps; }

    void BeginFrame() override;
    void EndFrame() override;
    uint32_t GetCurrentFrameIndex() const override { return m_frameIndex; }

    RHICommandList& GetImmediateCommandList() override { return *m_commandList; }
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

    // Swapchain & ImGui integration helpers
    void RequestSwapchainResize(uint32_t width, uint32_t height);
    void OnResize(uint32_t width, uint32_t height) override { RequestSwapchainResize(width, height); }
    void WaitIdle() override;
    bool HasActiveSwapchainFrame() const { return m_frameAcquired; }

    // Vulkan native accessors for internal modules & ImGui_ImplVulkan
    VkInstance GetInstance() const { return m_instance; }
    VkPhysicalDevice GetPhysicalDevice() const { return m_physicalDevice; }
    VkDevice GetLogicalDevice() const { return m_device; }
    VkQueue GetGraphicsQueue() const { return m_graphicsQueue; }
    uint32_t GetGraphicsQueueFamily() const { return m_graphicsQueueFamily; }
    VmaAllocator GetAllocator() const { return m_allocator; }
    const VKExtDispatch& Ext() const { return m_ext; }
    VKDescriptorHeap& GetDescriptorHeap() { return m_descriptorHeap; }
    const VKDescriptorHeap& GetDescriptorHeap() const { return m_descriptorHeap; }

    VkFormat GetSwapchainFormat() const { return m_swapchainFormat; }
    VkExtent2D GetSwapchainExtent() const { return m_swapchainExtent; }
    uint32_t GetSwapchainImageCount() const { return static_cast<uint32_t>(m_swapchainImages.size()); }
    VkImage GetCurrentSwapchainImage() const;
    VkImageView GetCurrentSwapchainImageView() const;
    VkImageView GetSwapchainDepthImageView() const { return m_swapchainDepthView; }
    VkImage GetSwapchainDepthImage() const { return m_swapchainDepthImage; }
    VkFormat GetSwapchainDepthFormat() const { return VK_FORMAT_D32_SFLOAT; }
    VkImageLayout& GetCurrentSwapchainLayout();
    VkImageLayout& GetSwapchainDepthLayout() { return m_swapchainDepthLayout; }

    bool IsInFrame() const { return m_inFrame; }
    VkCommandBuffer GetActiveCommandBuffer() const;
    VkQueryPool GetTimestampQueryPool() const { return m_timestampQueryPool; }
    uint64_t GetNextSubmitTimelineValue() const { return m_timelineCounter + 1; }
    bool SupportsDepthClamp() const { return m_supportsDepthClamp; }
    bool SupportsAlphaToOne() const { return m_supportsAlphaToOne; }
    bool SupportsLogicOp() const { return m_supportsLogicOp; }

    // Debug naming helper (VK_EXT_debug_utils)
    void SetDebugObjectName(VkObjectType type, uint64_t handle, const char* name) const;

    // Immediate one-shot command submission for staging uploads / readbacks / setup passes
    void ImmediateSubmit(const std::function<void(VkCommandBuffer)>& recordFn);

    // Record getters
    const VKBufferRecord* GetBuffer(BufferHandle handle) const;
    VKBufferRecord* GetBufferMutable(BufferHandle handle);
    const VKTextureRecord* GetTexture(TextureHandle handle) const;
    VKTextureRecord* GetTextureMutable(TextureHandle handle);
    const VKTextureViewRecord* GetTextureView(TextureViewHandle handle) const;
    const VKSamplerRecord* GetSampler(SamplerHandle handle) const;
    const VKShaderRecord* GetShader(ShaderHandle handle) const;
    const VKQueryRecord* GetQuery(QueryHandle handle) const;
    VKQueryRecord* GetQueryMutable(QueryHandle handle);

    VkImageView GetOrCreateAttachmentView(VKTextureRecord& tex, uint32_t mipLevel, uint32_t layerOrSlice, bool layered);
    uint32_t GetFallbackCombinedDescIndex() const { return m_fallbackCombinedDescIndex; }

    // Helper for Editor (ImGui_ImplVulkan Dynamic Rendering)
    void SetImGuiRenderCallback(std::function<void(VkCommandBuffer)> cb) { m_imguiRenderCallback = std::move(cb); }
    const std::function<void(VkCommandBuffer)>& GetImGuiRenderCallback() const { return m_imguiRenderCallback; }

    // Records mipmap blit chain + Sync2 barriers directly into an active command buffer
    void RecordMipmapGeneration(VkCommandBuffer cmd, VKTextureRecord& tex);

private:
    struct DeferredDestroy {
        uint64_t readyTimeline = 0;
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation bufferAlloc = VK_NULL_HANDLE;
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation imageAlloc = VK_NULL_HANDLE;
        std::vector<VkImageView> imageViews;
        VkShaderEXT vertexShader = VK_NULL_HANDLE;
        VkShaderEXT fragmentShader = VK_NULL_HANDLE;
        uint32_t freeCombinedSlot = UINT32_MAX;
        uint32_t freeStaticBufferSlot = UINT32_MAX;
        uint64_t evictTexturePack = 0;
    };

    void FlushDeferredDestroys(uint64_t completedTimeline);
    bool ShouldDeferDestroy() const;

    bool InitInstanceAndDevice(bool enableValidation);
    bool InitAllocator();
    bool CreateSwapchain(uint32_t width, uint32_t height);
    void DestroySwapchain();
    void RecreateSwapchain();
    bool CreateFrameSlotsAndSync();
    bool CreateFallbackResources();
    void LoadExtensionFunctions();

    GLFWwindow* m_window = nullptr;
    bool m_initialized = false;
    bool m_validationEnabled = false;
    RHICapabilities m_caps{};

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;
    uint32_t m_graphicsQueueFamily = 0;
    uint32_t m_presentQueueFamily = 0;

    VmaAllocator m_allocator = VK_NULL_HANDLE;
    VKExtDispatch m_ext{};
    VkDeviceSize m_minUboAlignment = 256;
    double m_timestampPeriodNs = 1.0;
    bool m_hasTimestampOrigin = false;
    uint64_t m_timestampOrigin = 0;
    bool m_supportsDepthClamp = false;
    bool m_supportsAlphaToOne = false;
    bool m_supportsLogicOp = false;

    // Swapchain state (frames-in-flight index separated from swapchain image index, SIGGRAPH 2026 slide 115)
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D m_swapchainExtent{ 0, 0 };
    std::vector<VkImage> m_swapchainImages;
    std::vector<VkImageView> m_swapchainImageViews;
    std::vector<VkImageLayout> m_swapchainLayouts;
    std::vector<VkSemaphore> m_renderFinishedSemaphores; // Per swapchain image!

    // Internal depth buffer paired with Swapchain (for passes targeting swapchain with depth)
    VkImage m_swapchainDepthImage = VK_NULL_HANDLE;
    VmaAllocation m_swapchainDepthAlloc = VK_NULL_HANDLE;
    VkImageView m_swapchainDepthView = VK_NULL_HANDLE;
    VkImageLayout m_swapchainDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    bool m_swapchainNeedsResize = false;
    uint32_t m_pendingWidth = 0;
    uint32_t m_pendingHeight = 0;

    // Frames-in-flight = 2 + Timeline Semaphore (SIGGRAPH 2026 slides 102, 113-118)
    std::array<VKFrameSlot, kMaxFramesInFlight> m_frames{};
    uint32_t m_frameIndex = 0;
    uint32_t m_swapchainImageIndex = 0;
    bool m_inFrame = false;
    bool m_frameAcquired = false;
    VkSemaphore m_timelineSemaphore = VK_NULL_HANDLE;
    uint64_t m_timelineCounter = 0;

    // Dedicated immediate/setup command pool + fence (for Load() / UploadTextureData / ReadTextureData)
    VkCommandPool m_immediatePool = VK_NULL_HANDLE;
    VkCommandBuffer m_immediateCmdBuf = VK_NULL_HANDLE;
    VkCommandBuffer m_setupCmdBuf = VK_NULL_HANDLE;
    VkFence m_immediateFence = VK_NULL_HANDLE;

    VkQueryPool m_timestampQueryPool = VK_NULL_HANDLE;
    uint32_t m_nextTimestampQuery = 0;

    VKDescriptorHeap m_descriptorHeap{};
    VKShaderCache m_shaderCache{};
    std::unique_ptr<VKCommandList> m_commandList;

    // 1x1 fallback white RGBA8 texture so unbound texture slots never read invalid descriptor memory
    TextureHandle m_fallbackTexture{};
    uint32_t m_fallbackCombinedDescIndex = 0;

    std::vector<VKBufferRecord> m_buffers;
    std::vector<uint32_t> m_freeBuffers;

    std::vector<VKTextureRecord> m_textures;
    std::vector<uint32_t> m_freeTextures;

    std::vector<VKTextureViewRecord> m_textureViews;
    std::vector<uint32_t> m_freeTextureViews;

    std::vector<VKSamplerRecord> m_samplers;
    std::vector<uint32_t> m_freeSamplers;

    std::vector<VKShaderRecord> m_shaders;
    std::vector<uint32_t> m_freeShaders;

    std::vector<VKQueryRecord> m_queries;
    std::vector<uint32_t> m_freeQueries;

    std::vector<DeferredDestroy> m_deferredDestroys;

    std::function<void(VkCommandBuffer)> m_imguiRenderCallback;
};

VKDevice* GetVKDevice();

} // namespace rhi::vk
