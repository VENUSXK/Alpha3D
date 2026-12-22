#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rhi/RHITypes.h"

namespace rhi {

enum class ReflectedDescriptorType : uint8_t {
    UniformBuffer = 0,
    StorageBuffer,
    CombinedImageSampler,
    SampledImage,
    StorageImage,
    Sampler,
};

struct ReflectedBinding {
    std::string name;
    ReflectedDescriptorType type = ReflectedDescriptorType::CombinedImageSampler;
    uint32_t set = 0;       // Vulkan descriptorSet ("space" in Slang reflection JSON)
    uint32_t binding = 0;   // Vulkan binding / OpenGL slot ("index" in Slang reflection JSON)
    uint32_t count = 1;
    uint32_t byteSize = 0;  // ConstantBuffer element byte size when type == UniformBuffer
    ShaderStage stageMask = ShaderStage::None;
};

// Parsed reflection metadata emitted by `slangc -reflection-json`.
// Drives slot validation in M3 and generates VkDescriptorSetAndBindingMappingEXT in M4 Vulkan 1.4.
struct ShaderReflection {
    bool valid = false;
    uint32_t pushConstantOffset = 0;
    uint32_t pushConstantSize = 0;
    ShaderStage pushConstantStages = ShaderStage::None;
    std::vector<ReflectedBinding> bindings;

    const ReflectedBinding* FindBinding(const char* name) const;
    const ReflectedBinding* FindBinding(uint32_t set, uint32_t binding) const;
};

bool LoadShaderReflectionFromJsonFiles(
    const std::string& vertJsonPath,
    const std::string& fragJsonPath,
    ShaderReflection& outReflection
);

} // namespace rhi
