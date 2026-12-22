#include "VKShaderCache.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/Log.h"
#include "VKConversions.h"
#include "VKDescriptorHeap.h"
#include "VKDevice.h"

namespace rhi::vk {

namespace {

bool ReadBinaryFile(const std::string& path, std::vector<uint8_t>& outBytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;
    const std::streamsize size = file.tellg();
    if (size <= 0) return false;
    outBytes.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    return static_cast<bool>(file.read(reinterpret_cast<char*>(outBytes.data()), size));
}

// 64-bit FNV-1a streaming hash
uint64_t HashBytes(uint64_t seed, const void* data, std::size_t bytes) {
    uint64_t h = seed;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

constexpr uint32_t kBinaryCacheMagic = 0x564B534Fu; // "VKSO"

} // namespace

void VKShaderCache::Init(VKDevice& device, const std::string& cacheDir) {
    m_device = &device;
    m_cacheDir = cacheDir;

    VkPhysicalDeviceShaderObjectPropertiesEXT soProps{};
    soProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &soProps;
    vkGetPhysicalDeviceProperties2(device.GetPhysicalDevice(), &props2);

    std::memcpy(m_binaryUUID, soProps.shaderBinaryUUID, VK_UUID_SIZE);
    m_binaryVersion = soProps.shaderBinaryVersion;

    std::error_code ec;
    std::filesystem::create_directories(m_cacheDir, ec);
}

void VKShaderCache::Shutdown() {
    m_device = nullptr;
}

uint64_t VKShaderCache::ComputeBinaryCacheKey(
    const std::vector<uint8_t>& vertSpv,
    const std::vector<uint8_t>& fragSpv,
    const std::vector<VkDescriptorSetAndBindingMappingEXT>& mappings,
    bool linkStages
) const {
    uint64_t h = 14695981039346656037ULL;
    h = HashBytes(h, m_binaryUUID, VK_UUID_SIZE);
    h = HashBytes(h, &m_binaryVersion, sizeof(m_binaryVersion));
    const uint8_t linkFlag = linkStages ? 1 : 0;
    h = HashBytes(h, &linkFlag, sizeof(linkFlag));
    h = HashBytes(h, vertSpv.data(), vertSpv.size());
    h = HashBytes(h, fragSpv.data(), fragSpv.size());
    for (const auto& m : mappings) {
        h = HashBytes(h, &m.descriptorSet, sizeof(m.descriptorSet));
        h = HashBytes(h, &m.firstBinding, sizeof(m.firstBinding));
        h = HashBytes(h, &m.bindingCount, sizeof(m.bindingCount));
        h = HashBytes(h, &m.resourceMask, sizeof(m.resourceMask));
        h = HashBytes(h, &m.source, sizeof(m.source));
        h = HashBytes(h, &m.sourceData.pushIndex.heapOffset, sizeof(uint32_t));
        h = HashBytes(h, &m.sourceData.pushIndex.pushOffset, sizeof(uint32_t));
        h = HashBytes(h, &m.sourceData.pushIndex.heapIndexStride, sizeof(uint32_t));
        h = HashBytes(h, &m.sourceData.pushIndex.useCombinedImageSamplerIndex, sizeof(VkBool32));
        h = HashBytes(h, &m.sourceData.pushIndex.samplerHeapOffset, sizeof(uint32_t));
        h = HashBytes(h, &m.sourceData.pushIndex.samplerPushOffset, sizeof(uint32_t));
        h = HashBytes(h, &m.sourceData.pushIndex.samplerHeapIndexStride, sizeof(uint32_t));
    }
    return h;
}

bool VKShaderCache::TryLoadCachedBinary(uint64_t key, std::vector<uint8_t>& outVertBin, std::vector<uint8_t>& outFragBin) const {
    std::ostringstream oss;
    oss << m_cacheDir << "/" << std::hex << key << ".vkso";
    std::ifstream file(oss.str(), std::ios::binary);
    if (!file.is_open()) return false;

    uint32_t magic = 0;
    uint64_t vertSize = 0;
    uint64_t fragSize = 0;
    file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    file.read(reinterpret_cast<char*>(&vertSize), sizeof(vertSize));
    file.read(reinterpret_cast<char*>(&fragSize), sizeof(fragSize));
    if (!file || magic != kBinaryCacheMagic || vertSize == 0 || fragSize == 0) return false;

    outVertBin.resize(static_cast<std::size_t>(vertSize));
    outFragBin.resize(static_cast<std::size_t>(fragSize));
    file.read(reinterpret_cast<char*>(outVertBin.data()), static_cast<std::streamsize>(vertSize));
    file.read(reinterpret_cast<char*>(outFragBin.data()), static_cast<std::streamsize>(fragSize));
    return static_cast<bool>(file);
}

void VKShaderCache::SaveCachedBinary(uint64_t key, VkShaderEXT vertShader, VkShaderEXT fragShader) const {
    if (!m_device || !m_device->Ext().getShaderBinaryData) return;

    auto fetchBin = [&](VkShaderEXT shader, std::vector<uint8_t>& outBytes) -> bool {
        size_t size = 0;
        if (m_device->Ext().getShaderBinaryData(m_device->GetLogicalDevice(), shader, &size, nullptr) != VK_SUCCESS || size == 0) {
            return false;
        }
        outBytes.resize(size);
        return m_device->Ext().getShaderBinaryData(m_device->GetLogicalDevice(), shader, &size, outBytes.data()) == VK_SUCCESS;
    };

    std::vector<uint8_t> vertBin;
    std::vector<uint8_t> fragBin;
    if (!fetchBin(vertShader, vertBin) || !fetchBin(fragShader, fragBin)) return;

    std::ostringstream oss;
    oss << m_cacheDir << "/" << std::hex << key << ".vkso";
    std::ofstream file(oss.str(), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return;

    const uint64_t vertSize = vertBin.size();
    const uint64_t fragSize = fragBin.size();
    file.write(reinterpret_cast<const char*>(&kBinaryCacheMagic), sizeof(kBinaryCacheMagic));
    file.write(reinterpret_cast<const char*>(&vertSize), sizeof(vertSize));
    file.write(reinterpret_cast<const char*>(&fragSize), sizeof(fragSize));
    file.write(reinterpret_cast<const char*>(vertBin.data()), static_cast<std::streamsize>(vertSize));
    file.write(reinterpret_cast<const char*>(fragBin.data()), static_cast<std::streamsize>(fragSize));
}

bool VKShaderCache::CreateLinkedShaderProgram(
    const ShaderProgramDesc& desc,
    const VKDescriptorHeap& heap,
    VKShaderProgramObject& outProgram
) {
    if (!m_device || !m_device->Ext().createShaders) return false;

    std::vector<uint8_t> vertSpv = desc.vertexShader.bytecode;
    std::vector<uint8_t> fragSpv = desc.fragmentShader.bytecode;
    if (vertSpv.empty() && !ReadBinaryFile(desc.vertexShader.spirvPath, vertSpv)) {
        LOG_ERROR("[Vulkan ShaderObject] Failed to read vertex SPIR-V: {}", desc.vertexShader.spirvPath);
        return false;
    }
    if (fragSpv.empty() && !ReadBinaryFile(desc.fragmentShader.spirvPath, fragSpv)) {
        LOG_ERROR("[Vulkan ShaderObject] Failed to read fragment SPIR-V: {}", desc.fragmentShader.spirvPath);
        return false;
    }

    outProgram = VKShaderProgramObject{};
    if (!desc.vertexShader.reflectionJsonPath.empty() || !desc.fragmentShader.reflectionJsonPath.empty()) {
        LoadShaderReflectionFromJsonFiles(
            desc.vertexShader.reflectionJsonPath,
            desc.fragmentShader.reflectionJsonPath,
            outProgram.reflection
        );
    }

    // Pack VK_EXT_descriptor_heap push-index mappings right after user [[vk::push_constant]] payload.
    // Every binding uses VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT (4 bytes per slot),
    // fitting cleanly inside the 256-byte maxPushDataSize for even the heaviest 18-texture PBR shader!
    outProgram.userPushConstantSize = static_cast<uint32_t>(AlignUp(outProgram.reflection.pushConstantSize, 4));
    uint32_t pushCursor = outProgram.userPushConstantSize;

    std::vector<VkDescriptorSetAndBindingMappingEXT> mappings;
    mappings.reserve(outProgram.reflection.bindings.size());

    for (const ReflectedBinding& b : outProgram.reflection.bindings) {
        VkDescriptorSetAndBindingMappingEXT map{};
        map.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT;
        map.descriptorSet = b.set;
        map.firstBinding = b.binding;
        map.bindingCount = std::max(b.count, 1u);
        map.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;

        if (b.type == ReflectedDescriptorType::UniformBuffer) {
            map.resourceMask = VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT;
            map.sourceData.pushIndex.heapOffset = heap.GetBufferRegionOffset();
            map.sourceData.pushIndex.pushOffset = pushCursor;
            map.sourceData.pushIndex.heapIndexStride = heap.GetBufferDescriptorStride();
            map.sourceData.pushIndex.heapArrayStride = heap.GetBufferDescriptorStride();

            outProgram.pushBindings.push_back({ VKShaderPushBinding::Kind::UniformBuffer, b.binding, pushCursor });
            pushCursor += sizeof(uint32_t);
            mappings.push_back(map);
        } else if (b.type == ReflectedDescriptorType::CombinedImageSampler ||
                   b.type == ReflectedDescriptorType::SampledImage) {
            map.resourceMask = VK_SPIRV_RESOURCE_TYPE_COMBINED_SAMPLED_IMAGE_BIT_EXT |
                               VK_SPIRV_RESOURCE_TYPE_SAMPLED_IMAGE_BIT_EXT |
                               VK_SPIRV_RESOURCE_TYPE_SAMPLER_BIT_EXT;
            map.sourceData.pushIndex.heapOffset = heap.GetImageRegionOffset();
            map.sourceData.pushIndex.pushOffset = pushCursor;
            map.sourceData.pushIndex.heapIndexStride = heap.GetImageDescriptorStride();
            map.sourceData.pushIndex.heapArrayStride = heap.GetImageDescriptorStride();
            map.sourceData.pushIndex.useCombinedImageSamplerIndex = VK_FALSE;
            map.sourceData.pushIndex.samplerHeapOffset = heap.GetSamplerRegionOffset();
            map.sourceData.pushIndex.samplerPushOffset = pushCursor;
            map.sourceData.pushIndex.samplerHeapIndexStride = heap.GetSamplerDescriptorStride();
            map.sourceData.pushIndex.samplerHeapArrayStride = heap.GetSamplerDescriptorStride();

            outProgram.pushBindings.push_back({ VKShaderPushBinding::Kind::CombinedImageSampler, b.binding, pushCursor });
            pushCursor += sizeof(uint32_t);
            mappings.push_back(map);
        }
    }

    outProgram.totalPushDataSize = static_cast<uint32_t>(AlignUp(pushCursor, 4));
    if (outProgram.totalPushDataSize > heap.GetMaxPushDataSize()) {
        LOG_ERROR(
            "[Vulkan ShaderObject] Shader '{}' requires {} B push data > device maxPushDataSize ({} B)",
            desc.debugName ? desc.debugName : desc.vertexShader.spirvPath,
            outProgram.totalPushDataSize,
            heap.GetMaxPushDataSize()
        );
        return false;
    }

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo{};
    mappingInfo.sType = VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT;
    mappingInfo.mappingCount = static_cast<uint32_t>(mappings.size());
    mappingInfo.pMappings = mappings.empty() ? nullptr : mappings.data();

    const VkShaderCreateFlagsEXT flags =
        VK_SHADER_CREATE_DESCRIPTOR_HEAP_BIT_EXT |
        (desc.linkStages ? VK_SHADER_CREATE_LINK_STAGE_BIT_EXT : 0u);

    const uint64_t cacheKey = ComputeBinaryCacheKey(vertSpv, fragSpv, mappings, desc.linkStages);

    auto tryCreate = [&](bool useBinary, const std::vector<uint8_t>& vCode, const std::vector<uint8_t>& fCode) -> bool {
        VkShaderCreateInfoEXT cis[2]{};

        cis[0].sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
        cis[0].pNext = mappings.empty() ? nullptr : &mappingInfo;
        cis[0].flags = flags;
        cis[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        cis[0].nextStage = VK_SHADER_STAGE_FRAGMENT_BIT;
        cis[0].codeType = useBinary ? VK_SHADER_CODE_TYPE_BINARY_EXT : VK_SHADER_CODE_TYPE_SPIRV_EXT;
        cis[0].codeSize = vCode.size();
        cis[0].pCode = vCode.data();
        cis[0].pName = desc.vertexShader.entryPoint.c_str();

        cis[1].sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
        cis[1].pNext = mappings.empty() ? nullptr : &mappingInfo;
        cis[1].flags = flags;
        cis[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        cis[1].nextStage = 0;
        cis[1].codeType = useBinary ? VK_SHADER_CODE_TYPE_BINARY_EXT : VK_SHADER_CODE_TYPE_SPIRV_EXT;
        cis[1].codeSize = fCode.size();
        cis[1].pCode = fCode.data();
        cis[1].pName = desc.fragmentShader.entryPoint.c_str();

        VkShaderEXT shaders[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
        const VkResult res = m_device->Ext().createShaders(m_device->GetLogicalDevice(), 2, cis, nullptr, shaders);
        if (res != VK_SUCCESS) {
            for (VkShaderEXT s : shaders) {
                if (s != VK_NULL_HANDLE) m_device->Ext().destroyShader(m_device->GetLogicalDevice(), s, nullptr);
            }
            return false;
        }
        outProgram.vertexShader = shaders[0];
        outProgram.fragmentShader = shaders[1];
        return true;
    };

    bool loadedFromCache = false;
    std::vector<uint8_t> cachedVert;
    std::vector<uint8_t> cachedFrag;
    if (TryLoadCachedBinary(cacheKey, cachedVert, cachedFrag)) {
        loadedFromCache = tryCreate(true, cachedVert, cachedFrag);
    }

    if (!loadedFromCache) {
        if (!tryCreate(false, vertSpv, fragSpv)) {
            LOG_ERROR(
                "[Vulkan ShaderObject] vkCreateShadersEXT failed for '{}'",
                desc.debugName ? desc.debugName : desc.vertexShader.spirvPath
            );
            return false;
        }
        SaveCachedBinary(cacheKey, outProgram.vertexShader, outProgram.fragmentShader);
    }

    if (desc.debugName && *desc.debugName != '\0') {
        const std::string vsName = std::string(desc.debugName) + "_VS";
        const std::string fsName = std::string(desc.debugName) + "_FS";
        m_device->SetDebugObjectName(VK_OBJECT_TYPE_SHADER_EXT, reinterpret_cast<uint64_t>(outProgram.vertexShader), vsName.c_str());
        m_device->SetDebugObjectName(VK_OBJECT_TYPE_SHADER_EXT, reinterpret_cast<uint64_t>(outProgram.fragmentShader), fsName.c_str());
    }

    LOG_INFO(
        "[Vulkan ShaderObject] Ready '{}' ({}, {} mappings, {} B push data)",
        desc.debugName ? desc.debugName : desc.vertexShader.spirvPath,
        loadedFromCache ? "binary cache hit" : "compiled from SPIR-V",
        mappings.size(),
        outProgram.totalPushDataSize
    );
    return true;
}

void VKShaderCache::DestroyShaderProgram(VKShaderProgramObject& program) {
    if (!m_device || !m_device->Ext().destroyShader) return;
    if (program.vertexShader != VK_NULL_HANDLE) {
        m_device->Ext().destroyShader(m_device->GetLogicalDevice(), program.vertexShader, nullptr);
        program.vertexShader = VK_NULL_HANDLE;
    }
    if (program.fragmentShader != VK_NULL_HANDLE) {
        m_device->Ext().destroyShader(m_device->GetLogicalDevice(), program.fragmentShader, nullptr);
        program.fragmentShader = VK_NULL_HANDLE;
    }
    program.pushBindings.clear();
}

} // namespace rhi::vk
