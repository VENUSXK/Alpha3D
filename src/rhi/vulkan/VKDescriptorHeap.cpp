#include "VKDescriptorHeap.h"

#include <algorithm>
#include <cstring>

#include "core/Log.h"
#include "VKConversions.h"
#include "VKDevice.h"

namespace rhi::vk {

bool VKDescriptorHeap::Init(VKDevice& device) {
    m_device = &device;

    VkPhysicalDeviceDescriptorHeapPropertiesEXT heapProps{};
    heapProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT;

    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &heapProps;
    vkGetPhysicalDeviceProperties2(device.GetPhysicalDevice(), &props2);

    const VkDeviceSize queriedImgSize = device.Ext().getDescriptorSize
        ? device.Ext().getDescriptorSize(device.GetPhysicalDevice(), VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
        : heapProps.imageDescriptorSize;
    const VkDeviceSize queriedBufSize = device.Ext().getDescriptorSize
        ? device.Ext().getDescriptorSize(device.GetPhysicalDevice(), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
        : heapProps.bufferDescriptorSize;
    const VkDeviceSize queriedSampSize = device.Ext().getDescriptorSize
        ? device.Ext().getDescriptorSize(device.GetPhysicalDevice(), VK_DESCRIPTOR_TYPE_SAMPLER)
        : heapProps.samplerDescriptorSize;

    m_imageDescSize = std::max(heapProps.imageDescriptorSize, queriedImgSize);
    m_bufferDescSize = std::max(heapProps.bufferDescriptorSize, queriedBufSize);
    m_samplerDescSize = std::max(heapProps.samplerDescriptorSize, queriedSampSize);

    m_imageStride = AlignUp(m_imageDescSize, std::max<VkDeviceSize>(heapProps.imageDescriptorAlignment, 1));
    m_bufferStride = AlignUp(m_bufferDescSize, std::max<VkDeviceSize>(heapProps.bufferDescriptorAlignment, 1));
    m_samplerStride = AlignUp(m_samplerDescSize, std::max<VkDeviceSize>(heapProps.samplerDescriptorAlignment, 1));
    m_maxPushDataSize = heapProps.maxPushDataSize;

    m_resourceReservedSize = heapProps.minResourceHeapReservedRange;
    m_samplerReservedSize = heapProps.minSamplerHeapReservedRange;

    // Sampler Heap Layout: [0..reserved) | [samplerRegion)
    m_samplerRegionOffset = AlignUp(m_samplerReservedSize, std::max<VkDeviceSize>(heapProps.samplerDescriptorAlignment, 1));
    m_maxCombinedSlots = kMaxCombinedSlots;
    if (heapProps.maxSamplerHeapSize > m_samplerRegionOffset && m_samplerStride > 0) {
        const VkDeviceSize availSamplerBytes = heapProps.maxSamplerHeapSize - m_samplerRegionOffset;
        const uint32_t maxFit = static_cast<uint32_t>(availSamplerBytes / m_samplerStride);
        m_maxCombinedSlots = std::min(m_maxCombinedSlots, maxFit);
    }
    m_samplerHeapTotalSize = AlignUp(
        m_samplerRegionOffset + m_samplerStride * m_maxCombinedSlots,
        std::max<VkDeviceSize>(heapProps.samplerHeapAlignment, 256)
    );
    if (heapProps.maxSamplerHeapSize > 0 && m_samplerHeapTotalSize > heapProps.maxSamplerHeapSize) {
        m_samplerHeapTotalSize = heapProps.maxSamplerHeapSize;
    }

    // Resource Heap Layout: [0..reserved) | [imageRegion) | [bufferRegion)
    m_imageRegionOffset = AlignUp(m_resourceReservedSize, std::max<VkDeviceSize>(heapProps.imageDescriptorAlignment, 1));
    const VkDeviceSize imageRegionEnd = m_imageRegionOffset + m_imageStride * m_maxCombinedSlots;
    m_bufferRegionOffset = AlignUp(imageRegionEnd, std::max<VkDeviceSize>(heapProps.bufferDescriptorAlignment, 1));
    m_resourceHeapTotalSize = AlignUp(
        m_bufferRegionOffset + m_bufferStride * kTotalBufferSlots,
        std::max<VkDeviceSize>(heapProps.resourceHeapAlignment, 256)
    );

    if (heapProps.maxResourceHeapSize > 0 && m_resourceHeapTotalSize > heapProps.maxResourceHeapSize) {
        LOG_ERROR("[Vulkan] Requested Resource Heap size {} exceeds device limit {}", m_resourceHeapTotalSize, heapProps.maxResourceHeapSize);
        return false;
    }
    if (heapProps.maxSamplerHeapSize > 0 && m_samplerHeapTotalSize > heapProps.maxSamplerHeapSize) {
        LOG_ERROR("[Vulkan] Requested Sampler Heap size {} exceeds device limit {}", m_samplerHeapTotalSize, heapProps.maxSamplerHeapSize);
        return false;
    }

    auto createHeapBuffer = [&](
        VkDeviceSize size,
        VkDeviceSize alignment,
        const char* debugName,
        VkBuffer& outBuf,
        VmaAllocation& outAlloc,
        VkDeviceAddress& outAddr,
        uint8_t*& outMapped
    ) -> bool {
        VkBufferUsageFlags2CreateInfo usage2{};
        usage2.sType = VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO;
        usage2.usage = VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT;

        VkBufferCreateInfo bufInfo{};
        bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufInfo.pNext = &usage2;
        bufInfo.size = size;
        bufInfo.usage = 0; // Superseded by VkBufferUsageFlags2CreateInfo
        bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo vmaInfo{};
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO;
        vmaInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VmaAllocationInfo outInfo{};
        const VkDeviceSize reqAlign = std::max<VkDeviceSize>(alignment, 256);
        if (vmaCreateBufferWithAlignment(device.GetAllocator(), &bufInfo, &vmaInfo, reqAlign, &outBuf, &outAlloc, &outInfo) != VK_SUCCESS) {
            LOG_ERROR("[Vulkan] Failed to allocate {} ({} bytes, align {})", debugName, size, reqAlign);
            return false;
        }

        VkBufferDeviceAddressInfo bdaInfo{};
        bdaInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        bdaInfo.buffer = outBuf;
        outAddr = vkGetBufferDeviceAddress(device.GetLogicalDevice(), &bdaInfo);
        outMapped = static_cast<uint8_t*>(outInfo.pMappedData);
        std::memset(outMapped, 0, static_cast<std::size_t>(size));
        device.SetDebugObjectName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(outBuf), debugName);
        return true;
    };

    if (!createHeapBuffer(
            m_resourceHeapTotalSize,
            heapProps.resourceHeapAlignment,
            "VK_ResourceDescriptorHeap",
            m_resourceHeapBuffer,
            m_resourceHeapAlloc,
            m_resourceHeapGpuAddr,
            m_resourceHeapMapped)) {
        return false;
    }
    if (!createHeapBuffer(
            m_samplerHeapTotalSize,
            heapProps.samplerHeapAlignment,
            "VK_SamplerDescriptorHeap",
            m_samplerHeapBuffer,
            m_samplerHeapAlloc,
            m_samplerHeapGpuAddr,
            m_samplerHeapMapped)) {
        return false;
    }

    LOG_INFO(
        "[Vulkan DescriptorHeap] Initialized: ResourceHeap={} KiB (imgStride={}, bufStride={}), SamplerHeap={} KiB (sampStride={}), maxPushData={} B",
        m_resourceHeapTotalSize / 1024,
        m_imageStride,
        m_bufferStride,
        m_samplerHeapTotalSize / 1024,
        m_samplerStride,
        m_maxPushDataSize
    );
    return true;
}

void VKDescriptorHeap::Shutdown() {
    if (!m_device || !m_device->GetAllocator()) return;
    if (m_resourceHeapBuffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_device->GetAllocator(), m_resourceHeapBuffer, m_resourceHeapAlloc);
        m_resourceHeapBuffer = VK_NULL_HANDLE;
        m_resourceHeapAlloc = VK_NULL_HANDLE;
    }
    if (m_samplerHeapBuffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_device->GetAllocator(), m_samplerHeapBuffer, m_samplerHeapAlloc);
        m_samplerHeapBuffer = VK_NULL_HANDLE;
        m_samplerHeapAlloc = VK_NULL_HANDLE;
    }
    m_resourceHeapMapped = nullptr;
    m_samplerHeapMapped = nullptr;
    m_overridePairCache.clear();
    m_freeCombinedSlots.clear();
    m_freeStaticBufferSlots.clear();
    m_device = nullptr;
}

void VKDescriptorHeap::BindHeaps(VkCommandBuffer cmd) const {
    if (!m_device || !m_device->Ext().cmdBindResourceHeap || !m_device->Ext().cmdBindSamplerHeap) return;

    VkBindHeapInfoEXT resBind{};
    resBind.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
    resBind.heapRange.address = m_resourceHeapGpuAddr;
    resBind.heapRange.size = m_resourceHeapTotalSize;
    resBind.reservedRangeOffset = 0;
    resBind.reservedRangeSize = m_resourceReservedSize;
    m_device->Ext().cmdBindResourceHeap(cmd, &resBind);

    VkBindHeapInfoEXT sampBind{};
    sampBind.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
    sampBind.heapRange.address = m_samplerHeapGpuAddr;
    sampBind.heapRange.size = m_samplerHeapTotalSize;
    sampBind.reservedRangeOffset = 0;
    sampBind.reservedRangeSize = m_samplerReservedSize;
    m_device->Ext().cmdBindSamplerHeap(cmd, &sampBind);
}

void VKDescriptorHeap::ResetDynamicBufferDescriptors(uint32_t frameIndex) {
    if (frameIndex < kMaxFramesInFlight) {
        m_dynamicBufferCursor[frameIndex] = 0;
    }
}

uint32_t VKDescriptorHeap::AllocateCombinedSlot() {
    if (!m_freeCombinedSlots.empty()) {
        const uint32_t slot = m_freeCombinedSlots.back();
        m_freeCombinedSlots.pop_back();
        return slot;
    }
    if (m_nextCombinedSlot >= m_maxCombinedSlots) {
        LOG_ERROR("[Vulkan DescriptorHeap] Exhausted combined image/sampler slots (max={})", m_maxCombinedSlots);
        return 0;
    }
    return m_nextCombinedSlot++;
}

void VKDescriptorHeap::FreeCombinedSlot(uint32_t slot) {
    if (slot < kMaxCombinedSlots) {
        m_freeCombinedSlots.push_back(slot);
    }
}

void VKDescriptorHeap::WriteImageDescriptor(uint32_t combinedSlot, const VkImageViewCreateInfo& viewInfo, VkImageLayout layout) {
    if (!m_device || !m_device->Ext().writeResourceDescriptors || combinedSlot >= kMaxCombinedSlots) return;

    VkImageDescriptorInfoEXT imgDesc{};
    imgDesc.sType = VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT;
    imgDesc.pView = &viewInfo;
    imgDesc.layout = layout;

    VkResourceDescriptorInfoEXT resInfo{};
    resInfo.sType = VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT;
    resInfo.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    resInfo.data.pImage = &imgDesc;

    VkHostAddressRangeEXT dst{};
    dst.address = m_resourceHeapMapped + m_imageRegionOffset + static_cast<VkDeviceSize>(combinedSlot) * m_imageStride;
    dst.size = static_cast<size_t>(m_imageDescSize);

    const VkResult res = m_device->Ext().writeResourceDescriptors(m_device->GetLogicalDevice(), 1, &resInfo, &dst);
    if (res != VK_SUCCESS) {
        LOG_ERROR("[Vulkan DescriptorHeap] vkWriteResourceDescriptorsEXT (image) failed: {}", static_cast<int>(res));
    }
}

void VKDescriptorHeap::WriteSamplerDescriptor(uint32_t combinedSlot, const VkSamplerCreateInfo& samplerInfo) {
    if (!m_device || !m_device->Ext().writeSamplerDescriptors || combinedSlot >= kMaxCombinedSlots) return;

    VkHostAddressRangeEXT dst{};
    dst.address = m_samplerHeapMapped + m_samplerRegionOffset + static_cast<VkDeviceSize>(combinedSlot) * m_samplerStride;
    dst.size = static_cast<size_t>(m_samplerDescSize);

    const VkResult res = m_device->Ext().writeSamplerDescriptors(m_device->GetLogicalDevice(), 1, &samplerInfo, &dst);
    if (res != VK_SUCCESS) {
        LOG_ERROR("[Vulkan DescriptorHeap] vkWriteSamplerDescriptorsEXT failed: {}", static_cast<int>(res));
    }
}

uint32_t VKDescriptorHeap::AllocateStaticBufferSlot() {
    if (!m_freeStaticBufferSlots.empty()) {
        const uint32_t slot = m_freeStaticBufferSlots.back();
        m_freeStaticBufferSlots.pop_back();
        return slot;
    }
    if (m_nextStaticBufferSlot >= kMaxStaticBufferSlots) {
        LOG_ERROR("[Vulkan DescriptorHeap] Exhausted static buffer slots");
        return 0;
    }
    return m_nextStaticBufferSlot++;
}

void VKDescriptorHeap::FreeStaticBufferSlot(uint32_t slot) {
    if (slot < kMaxStaticBufferSlots) {
        m_freeStaticBufferSlots.push_back(slot);
    }
}

void VKDescriptorHeap::WriteBufferDescriptor(uint32_t bufferSlot, VkDeviceAddress gpuAddress, VkDeviceSize rangeBytes, VkDescriptorType type) {
    if (!m_device || !m_device->Ext().writeResourceDescriptors || bufferSlot >= kTotalBufferSlots) return;

    VkDeviceAddressRangeEXT addrRange{};
    addrRange.address = gpuAddress;
    addrRange.size = rangeBytes;

    VkResourceDescriptorInfoEXT resInfo{};
    resInfo.sType = VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT;
    resInfo.type = type;
    resInfo.data.pAddressRange = &addrRange;

    VkHostAddressRangeEXT dst{};
    dst.address = m_resourceHeapMapped + m_bufferRegionOffset + static_cast<VkDeviceSize>(bufferSlot) * m_bufferStride;
    dst.size = static_cast<size_t>(m_bufferDescSize);

    const VkResult res = m_device->Ext().writeResourceDescriptors(m_device->GetLogicalDevice(), 1, &resInfo, &dst);
    if (res != VK_SUCCESS) {
        LOG_ERROR("[Vulkan DescriptorHeap] vkWriteResourceDescriptorsEXT (buffer) failed: {}", static_cast<int>(res));
    }
}

uint32_t VKDescriptorHeap::AllocateDynamicBufferSlot(uint32_t frameIndex, VkDeviceAddress gpuAddress, VkDeviceSize rangeBytes, VkDescriptorType type) {
    const uint32_t f = frameIndex % kMaxFramesInFlight;
    const uint32_t localIdx = m_dynamicBufferCursor[f];
    if (localIdx >= kDynamicBufferSlotsPerFrame) {
        LOG_ERROR("[Vulkan DescriptorHeap] Exhausted per-frame dynamic buffer descriptor slots (max={})", kDynamicBufferSlotsPerFrame);
        return 0;
    }
    m_dynamicBufferCursor[f] = localIdx + 1;
    const uint32_t globalSlot = kMaxStaticBufferSlots + f * kDynamicBufferSlotsPerFrame + localIdx;
    WriteBufferDescriptor(globalSlot, gpuAddress, rangeBytes, type);
    return globalSlot;
}

uint32_t VKDescriptorHeap::GetOrCreateOverrideCombinedSlot(
    uint64_t texturePack,
    uint64_t samplerPack,
    const VkImageViewCreateInfo& viewInfo,
    const VkSamplerCreateInfo& samplerInfo
) {
    const PairKey key{ texturePack, samplerPack };
    auto it = m_overridePairCache.find(key);
    if (it != m_overridePairCache.end()) {
        return it->second;
    }
    const uint32_t slot = AllocateCombinedSlot();
    WriteImageDescriptor(slot, viewInfo, VK_IMAGE_LAYOUT_GENERAL);
    WriteSamplerDescriptor(slot, samplerInfo);
    m_overridePairCache.emplace(key, slot);
    return slot;
}

void VKDescriptorHeap::EvictOverridesForTexture(uint64_t texturePack) {
    for (auto it = m_overridePairCache.begin(); it != m_overridePairCache.end();) {
        if (it->first.texturePack == texturePack) {
            FreeCombinedSlot(it->second);
            it = m_overridePairCache.erase(it);
        } else {
            ++it;
        }
    }
}

void VKDescriptorHeap::EvictOverridesForSampler(uint64_t samplerPack) {
    for (auto it = m_overridePairCache.begin(); it != m_overridePairCache.end();) {
        if (it->first.samplerPack == samplerPack) {
            FreeCombinedSlot(it->second);
            it = m_overridePairCache.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace rhi::vk
