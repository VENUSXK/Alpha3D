#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "rhi/RHIResources.h"
#include "rhi/ShaderReflection.h"

namespace rhi::vk {

class VKDevice;
class VKDescriptorHeap;

struct VKShaderPushBinding {
    enum class Kind : uint8_t {
        UniformBuffer = 0,
        CombinedImageSampler,
    };
    Kind kind = Kind::UniformBuffer;
    uint32_t binding = 0;     // Shader slot (Set 0 binding for UBO, Set 1 binding for Texture)
    uint32_t pushOffset = 0;  // Byte offset inside vkCmdPushDataEXT payload
};

struct VKShaderProgramObject {
    VkShaderEXT vertexShader = VK_NULL_HANDLE;
    VkShaderEXT fragmentShader = VK_NULL_HANDLE;
    ShaderReflection reflection{};
    uint32_t userPushConstantSize = 0;
    uint32_t totalPushDataSize = 0;
    std::vector<VKShaderPushBinding> pushBindings;
};

// Manages VK_EXT_shader_object creation (linked VS+FS with VK_SHADER_CREATE_DESCRIPTOR_HEAP_BIT_EXT | VK_SHADER_CREATE_LINK_STAGE_BIT_EXT)
// and disk binary caching via vkGetShaderBinaryDataEXT (SIGGRAPH 2026 slides 54-63).
class VKShaderCache {
public:
    void Init(VKDevice& device, const std::string& cacheDir = "generated/shader_cache/vk");
    void Shutdown();

    bool CreateLinkedShaderProgram(
        const ShaderProgramDesc& desc,
        const VKDescriptorHeap& heap,
        VKShaderProgramObject& outProgram
    );

    void DestroyShaderProgram(VKShaderProgramObject& program);

private:
    uint64_t ComputeBinaryCacheKey(
        const std::vector<uint8_t>& vertSpv,
        const std::vector<uint8_t>& fragSpv,
        const std::vector<VkDescriptorSetAndBindingMappingEXT>& mappings,
        bool linkStages
    ) const;

    bool TryLoadCachedBinary(uint64_t key, std::vector<uint8_t>& outVertBin, std::vector<uint8_t>& outFragBin) const;
    void SaveCachedBinary(uint64_t key, VkShaderEXT vertShader, VkShaderEXT fragShader) const;

    VKDevice* m_device = nullptr;
    std::string m_cacheDir;
    uint8_t m_binaryUUID[VK_UUID_SIZE] = {};
    uint32_t m_binaryVersion = 0;
};

} // namespace rhi::vk
