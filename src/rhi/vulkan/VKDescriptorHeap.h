#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>
#include <vma/vk_mem_alloc.h>

#include "rhi/RHIResources.h"
#include "rhi/RHITypes.h"

namespace rhi::vk {

class VKDevice;

// Manages VK_EXT_descriptor_heap Resource Heap & Sampler Heap (SIGGRAPH 2026 slides 82-92).
// Layout:
//   Resource Heap:
//     [0 .. reservedRange)              -> Driver reserved range
//     [imageRegionOffset .. )           -> kMaxCombinedSlots image descriptors (indexed by combined slot)
//     [bufferRegionOffset .. )          -> kMaxBufferSlots UBO/SSBO descriptors (static + per-frame dynamic ring)
//   Sampler Heap:
//     [0 .. reservedRange)              -> Driver reserved range
//     [samplerRegionOffset .. )         -> kMaxCombinedSlots sampler descriptors (paired 1:1 with imageRegionOffset
//                                          via VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT + useCombinedImageSamplerIndex=VK_TRUE)
class VKDescriptorHeap {
public:
    static constexpr uint32_t kMaxCombinedSlots = 2048;
    static constexpr uint32_t kMaxStaticBufferSlots = 1024;
    static constexpr uint32_t kDynamicBufferSlotsPerFrame = 4096;
    static constexpr uint32_t kMaxFramesInFlight = 2;
    static constexpr uint32_t kTotalBufferSlots = kMaxStaticBufferSlots + kDynamicBufferSlotsPerFrame * kMaxFramesInFlight;

    bool Init(VKDevice& device);
    void Shutdown();

    void BindHeaps(VkCommandBuffer cmd) const;
    void ResetDynamicBufferDescriptors(uint32_t frameIndex);

    // Allocates / frees a paired (Image, Sampler) slot index usable with useCombinedImageSamplerIndex = VK_TRUE.
    uint32_t AllocateCombinedSlot();
    void FreeCombinedSlot(uint32_t slot);

    void WriteImageDescriptor(uint32_t combinedSlot, const VkImageViewCreateInfo& viewInfo, VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL);
    void WriteSamplerDescriptor(uint32_t combinedSlot, const VkSamplerCreateInfo& samplerInfo);

    // Static buffer descriptor slot (for persistent UBO/SSBO)
    uint32_t AllocateStaticBufferSlot();
    void FreeStaticBufferSlot(uint32_t slot);
    void WriteBufferDescriptor(uint32_t bufferSlot, VkDeviceAddress gpuAddress, VkDeviceSize rangeBytes, VkDescriptorType type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);

    // Per-frame transient buffer descriptor slot (for dynamic UBO ring updates within a frame)
    uint32_t AllocateDynamicBufferSlot(uint32_t frameIndex, VkDeviceAddress gpuAddress, VkDeviceSize rangeBytes, VkDescriptorType type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);

    // Cached paired override slot for (TextureHandle + custom SamplerHandle)
    uint32_t GetOrCreateOverrideCombinedSlot(
        uint64_t texturePack,
        uint64_t samplerPack,
        const VkImageViewCreateInfo& viewInfo,
        const VkSamplerCreateInfo& samplerInfo
    );
    void EvictOverridesForTexture(uint64_t texturePack);
    void EvictOverridesForSampler(uint64_t samplerPack);

    // Heap offsets and strides required by VkDescriptorMappingSourcePushIndexEXT during shader creation
    uint32_t GetImageRegionOffset() const { return static_cast<uint32_t>(m_imageRegionOffset); }
    uint32_t GetImageDescriptorStride() const { return static_cast<uint32_t>(m_imageStride); }
    uint32_t GetSamplerRegionOffset() const { return static_cast<uint32_t>(m_samplerRegionOffset); }
    uint32_t GetSamplerDescriptorStride() const { return static_cast<uint32_t>(m_samplerStride); }
    uint32_t GetBufferRegionOffset() const { return static_cast<uint32_t>(m_bufferRegionOffset); }
    uint32_t GetBufferDescriptorStride() const { return static_cast<uint32_t>(m_bufferStride); }
    uint32_t GetMaxPushDataSize() const { return static_cast<uint32_t>(m_maxPushDataSize); }

private:
    struct PairKey {
        uint64_t texturePack = 0;
        uint64_t samplerPack = 0;
        bool operator==(const PairKey& o) const noexcept {
            return texturePack == o.texturePack && samplerPack == o.samplerPack;
        }
    };
    struct PairKeyHash {
        std::size_t operator()(const PairKey& k) const noexcept {
            return std::hash<uint64_t>{}(k.texturePack) ^ (std::hash<uint64_t>{}(k.samplerPack) << 1);
        }
    };

    VKDevice* m_device = nullptr;

    VkBuffer m_resourceHeapBuffer = VK_NULL_HANDLE;
    VmaAllocation m_resourceHeapAlloc = VK_NULL_HANDLE;
    VkDeviceAddress m_resourceHeapGpuAddr = 0;
    uint8_t* m_resourceHeapMapped = nullptr;
    VkDeviceSize m_resourceHeapTotalSize = 0;
    VkDeviceSize m_resourceReservedSize = 0;

    VkBuffer m_samplerHeapBuffer = VK_NULL_HANDLE;
    VmaAllocation m_samplerHeapAlloc = VK_NULL_HANDLE;
    VkDeviceAddress m_samplerHeapGpuAddr = 0;
    uint8_t* m_samplerHeapMapped = nullptr;
    VkDeviceSize m_samplerHeapTotalSize = 0;
    VkDeviceSize m_samplerReservedSize = 0;

    VkDeviceSize m_imageDescSize = 0;
    VkDeviceSize m_imageStride = 0;
    VkDeviceSize m_bufferDescSize = 0;
    VkDeviceSize m_bufferStride = 0;
    VkDeviceSize m_samplerDescSize = 0;
    VkDeviceSize m_samplerStride = 0;
    VkDeviceSize m_maxPushDataSize = 256;

    VkDeviceSize m_imageRegionOffset = 0;
    VkDeviceSize m_bufferRegionOffset = 0;
    VkDeviceSize m_samplerRegionOffset = 0;

    uint32_t m_maxCombinedSlots = kMaxCombinedSlots;
    uint32_t m_nextCombinedSlot = 0;
    std::vector<uint32_t> m_freeCombinedSlots;

    uint32_t m_nextStaticBufferSlot = 0;
    std::vector<uint32_t> m_freeStaticBufferSlots;

    uint32_t m_dynamicBufferCursor[kMaxFramesInFlight] = { 0, 0 };

    std::unordered_map<PairKey, uint32_t, PairKeyHash> m_overridePairCache;
};

} // namespace rhi::vk
