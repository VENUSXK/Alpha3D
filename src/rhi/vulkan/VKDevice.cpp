#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#define VMA_IMPLEMENTATION
#include "VKDevice.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <GLFW/glfw3.h>
#include <VkBootstrap.h>

#include "core/Log.h"
#include "VKConversions.h"

namespace rhi::vk {

namespace {

VKDevice* g_activeVKDevice = nullptr;

uint32_t CalculateMipCount(uint32_t width, uint32_t height, uint32_t depth = 1) {
    uint32_t maxDim = std::max({ width, height, depth, 1u });
    uint32_t levels = 1;
    while (maxDim > 1) {
        maxDim >>= 1;
        ++levels;
    }
    return levels;
}

// IEEE-754 half-float (uint16_t) -> float32 conversion for ReadTextureData on RGBA16F/RG16F textures
float HalfToFloat(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0;

    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            exp = 1;
            while ((mant & 0x0400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x03FFu;
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }

    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(float));
    return out;
}

uint16_t FloatToHalf(float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(float));
    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    int exp = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = bits & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return sign;
        mant |= 0x00800000u;
        const int shift = 14 - exp;
        return static_cast<uint16_t>(sign | (mant >> shift));
    }
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessengerCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* /*userData*/
) {
    const char* msg = (data && data->pMessage) ? data->pMessage : "<null>";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        LOG_ERROR("[Vulkan Validation ERROR] {}", msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        LOG_WARN("[Vulkan Validation WARN] {}", msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT) {
        LOG_INFO("[Vulkan Validation INFO] {}", msg);
    }
    return VK_FALSE;
}

void RecordImageBarrier(
    VkCommandBuffer cmd,
    VkImage image,
    VkImageAspectFlags aspect,
    VkImageLayout oldLayout,
    VkImageLayout newLayout,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2 srcAccess,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2 dstAccess,
    uint32_t baseMip = 0,
    uint32_t mipCount = VK_REMAINING_MIP_LEVELS,
    uint32_t baseLayer = 0,
    uint32_t layerCount = VK_REMAINING_ARRAY_LAYERS
) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.baseMipLevel = baseMip;
    barrier.subresourceRange.levelCount = mipCount;
    barrier.subresourceRange.baseArrayLayer = baseLayer;
    barrier.subresourceRange.layerCount = layerCount;

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

VKDevice* GetVKDevice() {
    return g_activeVKDevice;
}

VKDevice::VKDevice(GLFWwindow* window, bool enableValidation)
    : m_window(window), m_validationEnabled(enableValidation) {
    m_buffers.emplace_back();
    m_textures.emplace_back();
    m_textureViews.emplace_back();
    m_samplers.emplace_back();
    m_shaders.emplace_back();
    m_queries.emplace_back();

    if (!InitInstanceAndDevice(enableValidation)) return;
    LoadExtensionFunctions();
    if (!InitAllocator()) return;

    int fbW = 0, fbH = 0;
    if (m_window) {
        glfwGetFramebufferSize(m_window, &fbW, &fbH);
    }
    const uint32_t initW = static_cast<uint32_t>(std::max(fbW, 1));
    const uint32_t initH = static_cast<uint32_t>(std::max(fbH, 1));
    if (!CreateSwapchain(initW, initH)) return;
    if (!CreateFrameSlotsAndSync()) return;
    if (!m_descriptorHeap.Init(*this)) return;
    m_shaderCache.Init(*this);
    m_commandList = std::make_unique<VKCommandList>(*this);
    if (!CreateFallbackResources()) return;

    m_caps.backend = BackendType::Vulkan;
    m_caps.supportsShaderObjects = true;
    m_caps.supportsDescriptorHeap = true;
    m_caps.supportsUnifiedImageLayouts = true;
    m_caps.supportsDynamicRenderingLocalRead = true;

    g_activeVKDevice = this;
    m_initialized = true;
    LOG_INFO("[Vulkan 1.4] Device initialized cleanly (DynamicRendering + ShaderObjects + DescriptorHeap + UnifiedImageLayouts + Sync2)");
}

VKDevice::~VKDevice() {
    if (g_activeVKDevice == this) {
        g_activeVKDevice = nullptr;
    }
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
    FlushDeferredDestroys(UINT64_MAX);

    if (m_fallbackTexture) {
        DestroyTexture(m_fallbackTexture);
        m_fallbackTexture = {};
    }

    for (uint32_t i = 1; i < m_shaders.size(); ++i) {
        if (m_shaders[i].alive) DestroyShader(ShaderHandle{ i, m_shaders[i].generation });
    }
    for (uint32_t i = 1; i < m_textureViews.size(); ++i) {
        if (m_textureViews[i].alive) DestroyTextureView(TextureViewHandle{ i, m_textureViews[i].generation });
    }
    for (uint32_t i = 1; i < m_textures.size(); ++i) {
        if (m_textures[i].alive) DestroyTexture(TextureHandle{ i, m_textures[i].generation });
    }
    for (uint32_t i = 1; i < m_buffers.size(); ++i) {
        if (m_buffers[i].alive) DestroyBuffer(BufferHandle{ i, m_buffers[i].generation });
    }

    m_shaderCache.Shutdown();
    m_descriptorHeap.Shutdown();

    if (m_timestampQueryPool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(m_device, m_timestampQueryPool, nullptr);
        m_timestampQueryPool = VK_NULL_HANDLE;
    }
    if (m_immediateFence != VK_NULL_HANDLE) {
        vkDestroyFence(m_device, m_immediateFence, nullptr);
        m_immediateFence = VK_NULL_HANDLE;
    }
    if (m_immediatePool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(m_device, m_immediatePool, nullptr);
        m_immediatePool = VK_NULL_HANDLE;
    }
    if (m_timelineSemaphore != VK_NULL_HANDLE) {
        vkDestroySemaphore(m_device, m_timelineSemaphore, nullptr);
        m_timelineSemaphore = VK_NULL_HANDLE;
    }

    for (auto& slot : m_frames) {
        if (slot.dynamicUboBuffer != VK_NULL_HANDLE && m_allocator != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, slot.dynamicUboBuffer, slot.dynamicUboAlloc);
            slot.dynamicUboBuffer = VK_NULL_HANDLE;
            slot.dynamicUboAlloc = VK_NULL_HANDLE;
        }
        if (slot.imageAvailableSemaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(m_device, slot.imageAvailableSemaphore, nullptr);
            slot.imageAvailableSemaphore = VK_NULL_HANDLE;
        }
        if (slot.commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, slot.commandPool, nullptr);
            slot.commandPool = VK_NULL_HANDLE;
        }
    }

    DestroySwapchain();

    if (m_allocator != VK_NULL_HANDLE) {
        vmaDestroyAllocator(m_allocator);
        m_allocator = VK_NULL_HANDLE;
    }
    if (m_device != VK_NULL_HANDLE) {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    if (m_debugMessenger != VK_NULL_HANDLE) {
        auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT")
        );
        if (destroyMessenger) {
            destroyMessenger(m_instance, m_debugMessenger, nullptr);
        }
        m_debugMessenger = VK_NULL_HANDLE;
    }
    if (m_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
}

bool VKDevice::InitInstanceAndDevice(bool enableValidation) {
    if (!m_window) {
        LOG_ERROR("[Vulkan] Cannot initialize VKDevice without a valid GLFWwindow");
        return false;
    }

    vkb::InstanceBuilder instanceBuilder;
    instanceBuilder
        .set_app_name("Alpha3D")
        .set_engine_name("A3 GraphicEngine")
        .require_api_version(1, 4, 0)
        .enable_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    if (enableValidation) {
        instanceBuilder
            .request_validation_layers(true)
            .set_debug_callback(DebugMessengerCallback)
            .add_debug_messenger_severity(
                VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT
            );
    }

    auto instRet = instanceBuilder.build();
    if (!instRet) {
        LOG_ERROR("[Vulkan] Failed to create VkInstance (1.4.0): {}", instRet.error().message());
        return false;
    }
    vkb::Instance vkbInst = instRet.value();
    m_instance = vkbInst.instance;
    m_debugMessenger = vkbInst.debug_messenger;

    if (glfwCreateWindowSurface(m_instance, m_window, nullptr, &m_surface) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] glfwCreateWindowSurface failed");
        return false;
    }

    // SIGGRAPH 2026 required extensions (slides 12 & 16)
    const std::array<const char*, 5> requiredExtensions = {
        VK_EXT_SHADER_OBJECT_EXTENSION_NAME,
        VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME,
        VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME,
        VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME,
        VK_KHR_UNIFIED_IMAGE_LAYOUTS_EXTENSION_NAME,
    };

    VkPhysicalDeviceFeatures features10{};
    features10.depthClamp = VK_TRUE;
    features10.samplerAnisotropy = VK_TRUE;
    features10.imageCubeArray = VK_TRUE;
    features10.fillModeNonSolid = VK_TRUE;
    features10.shaderInt64 = VK_TRUE;

    VkPhysicalDeviceVulkan11Features features11{};
    features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    features11.shaderDrawParameters = VK_TRUE;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.bufferDeviceAddress = VK_TRUE;
    features12.timelineSemaphore = VK_TRUE;
    features12.scalarBlockLayout = VK_TRUE;
    features12.hostQueryReset = VK_TRUE;

    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;

    VkPhysicalDeviceVulkan14Features features14{};
    features14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
    features14.dynamicRenderingLocalRead = VK_TRUE;
    features14.maintenance5 = VK_TRUE;
    features14.maintenance6 = VK_TRUE;

    VkPhysicalDeviceShaderObjectFeaturesEXT shaderObjectFeatures{};
    shaderObjectFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_FEATURES_EXT;
    shaderObjectFeatures.shaderObject = VK_TRUE;

    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vertexInputFeatures{};
    vertexInputFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT;
    vertexInputFeatures.vertexInputDynamicState = VK_TRUE;

    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3Features{};
    eds3Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
    eds3Features.extendedDynamicState3PolygonMode = VK_TRUE;
    eds3Features.extendedDynamicState3RasterizationSamples = VK_TRUE;
    eds3Features.extendedDynamicState3SampleMask = VK_TRUE;
    eds3Features.extendedDynamicState3AlphaToCoverageEnable = VK_TRUE;
    eds3Features.extendedDynamicState3ColorBlendEnable = VK_TRUE;
    eds3Features.extendedDynamicState3ColorBlendEquation = VK_TRUE;
    eds3Features.extendedDynamicState3ColorWriteMask = VK_TRUE;
    eds3Features.extendedDynamicState3DepthClampEnable = VK_TRUE;

    VkPhysicalDeviceDescriptorHeapFeaturesEXT descriptorHeapFeatures{};
    descriptorHeapFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT;
    descriptorHeapFeatures.descriptorHeap = VK_TRUE;

    VkPhysicalDeviceUnifiedImageLayoutsFeaturesKHR unifiedLayoutsFeatures{};
    unifiedLayoutsFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFIED_IMAGE_LAYOUTS_FEATURES_KHR;
    unifiedLayoutsFeatures.unifiedImageLayouts = VK_TRUE;

    vkb::PhysicalDeviceSelector selector{ vkbInst };
    selector
        .set_surface(m_surface)
        .set_minimum_version(1, 4)
        .prefer_gpu_device_type(vkb::PreferredDeviceType::discrete)
        .add_required_extensions(requiredExtensions.size(), requiredExtensions.data())
        .set_required_features(features10)
        .set_required_features_11(features11)
        .set_required_features_12(features12)
        .set_required_features_13(features13)
        .set_required_features_14(features14)
        .add_required_extension_features(shaderObjectFeatures)
        .add_required_extension_features(vertexInputFeatures)
        .add_required_extension_features(eds3Features)
        .add_required_extension_features(descriptorHeapFeatures)
        .add_required_extension_features(unifiedLayoutsFeatures);

    auto physRet = selector.select();
    if (!physRet) {
        LOG_ERROR("[Vulkan] Physical device selection failed (requires Vulkan 1.4 + VK_EXT_shader_object + VK_EXT_descriptor_heap + VK_KHR_unified_image_layouts + VK_EXT_extended_dynamic_state3 + VK_EXT_vertex_input_dynamic_state): {}", physRet.error().message());
        return false;
    }

    vkb::PhysicalDevice vkbPhys = physRet.value();
    m_physicalDevice = vkbPhys.physical_device;

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(m_physicalDevice, &props);
    m_minUboAlignment = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
    m_timestampPeriodNs = static_cast<double>(props.limits.timestampPeriod);
    m_supportsDepthClamp = (vkbPhys.features.depthClamp == VK_TRUE);
    m_supportsAlphaToOne = (vkbPhys.features.alphaToOne == VK_TRUE);
    m_supportsLogicOp = (vkbPhys.features.logicOp == VK_TRUE);

    LOG_INFO(
        "[Vulkan] Selected GPU: {} (API {}.{}.{}, minUboAlign={})",
        props.deviceName,
        VK_API_VERSION_MAJOR(props.apiVersion),
        VK_API_VERSION_MINOR(props.apiVersion),
        VK_API_VERSION_PATCH(props.apiVersion),
        m_minUboAlignment
    );

    auto devRet = vkb::DeviceBuilder{ vkbPhys }.build();
    if (!devRet) {
        LOG_ERROR("[Vulkan] Failed to create logical VkDevice: {}", devRet.error().message());
        return false;
    }
    vkb::Device vkbDev = devRet.value();
    m_device = vkbDev.device;

    auto gQueueRet = vkbDev.get_queue(vkb::QueueType::graphics);
    auto pQueueRet = vkbDev.get_queue(vkb::QueueType::present);
    auto gFamRet = vkbDev.get_queue_index(vkb::QueueType::graphics);
    auto pFamRet = vkbDev.get_queue_index(vkb::QueueType::present);
    if (!gQueueRet || !pQueueRet || !gFamRet || !pFamRet) {
        LOG_ERROR("[Vulkan] Failed to fetch graphics/present queues");
        return false;
    }

    m_graphicsQueue = gQueueRet.value();
    m_presentQueue = pQueueRet.value();
    m_graphicsQueueFamily = gFamRet.value();
    m_presentQueueFamily = pFamRet.value();
    return true;
}

void VKDevice::LoadExtensionFunctions() {
    auto loadInst = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(vkGetInstanceProcAddr(m_instance, name));
    };
    auto loadDev = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(vkGetDeviceProcAddr(m_device, name));
    };

    loadDev(m_ext.setObjectName, "vkSetDebugUtilsObjectNameEXT");
    loadDev(m_ext.cmdBeginDebugLabel, "vkCmdBeginDebugUtilsLabelEXT");
    loadDev(m_ext.cmdEndDebugLabel, "vkCmdEndDebugUtilsLabelEXT");

    loadDev(m_ext.createShaders, "vkCreateShadersEXT");
    loadDev(m_ext.destroyShader, "vkDestroyShaderEXT");
    loadDev(m_ext.getShaderBinaryData, "vkGetShaderBinaryDataEXT");
    loadDev(m_ext.cmdBindShaders, "vkCmdBindShadersEXT");

    loadDev(m_ext.cmdSetVertexInput, "vkCmdSetVertexInputEXT");

    loadDev(m_ext.cmdSetPolygonMode, "vkCmdSetPolygonModeEXT");
    loadDev(m_ext.cmdSetRasterizationSamples, "vkCmdSetRasterizationSamplesEXT");
    loadDev(m_ext.cmdSetSampleMask, "vkCmdSetSampleMaskEXT");
    loadDev(m_ext.cmdSetAlphaToCoverageEnable, "vkCmdSetAlphaToCoverageEnableEXT");
    loadDev(m_ext.cmdSetAlphaToOneEnable, "vkCmdSetAlphaToOneEnableEXT");
    loadDev(m_ext.cmdSetLogicOpEnable, "vkCmdSetLogicOpEnableEXT");
    loadDev(m_ext.cmdSetColorBlendEnable, "vkCmdSetColorBlendEnableEXT");
    loadDev(m_ext.cmdSetColorBlendEquation, "vkCmdSetColorBlendEquationEXT");
    loadDev(m_ext.cmdSetColorWriteMask, "vkCmdSetColorWriteMaskEXT");
    loadDev(m_ext.cmdSetDepthClampEnable, "vkCmdSetDepthClampEnableEXT");

    loadInst(m_ext.getDescriptorSize, "vkGetPhysicalDeviceDescriptorSizeEXT");
    loadDev(m_ext.writeSamplerDescriptors, "vkWriteSamplerDescriptorsEXT");
    loadDev(m_ext.writeResourceDescriptors, "vkWriteResourceDescriptorsEXT");
    loadDev(m_ext.cmdBindSamplerHeap, "vkCmdBindSamplerHeapEXT");
    loadDev(m_ext.cmdBindResourceHeap, "vkCmdBindResourceHeapEXT");
    loadDev(m_ext.cmdPushData, "vkCmdPushDataEXT");
}

bool VKDevice::InitAllocator() {
    VmaAllocatorCreateInfo allocInfo{};
    allocInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT
                    | VMA_ALLOCATOR_CREATE_KHR_MAINTENANCE4_BIT
                    | VMA_ALLOCATOR_CREATE_KHR_MAINTENANCE5_BIT;
    allocInfo.vulkanApiVersion = VK_API_VERSION_1_4;
    allocInfo.physicalDevice = m_physicalDevice;
    allocInfo.device = m_device;
    allocInfo.instance = m_instance;
    if (vmaCreateAllocator(&allocInfo, &m_allocator) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vmaCreateAllocator failed");
        return false;
    }
    return true;
}

bool VKDevice::CreateSwapchain(uint32_t width, uint32_t height) {
    VkSurfaceFormatKHR desiredFormat{};
    desiredFormat.format = VK_FORMAT_B8G8R8A8_UNORM;
    desiredFormat.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;

    vkb::SwapchainBuilder builder{ m_physicalDevice, m_device, m_surface, m_graphicsQueueFamily, m_presentQueueFamily };
    auto scRet = builder
        .set_desired_format(desiredFormat)
        .add_fallback_format({ VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR })
        .set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
        .add_fallback_present_mode(VK_PRESENT_MODE_IMMEDIATE_KHR)
        .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR)
        .set_desired_extent(width, height)
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        .build();

    if (!scRet) {
        LOG_ERROR("[Vulkan] Failed to create swapchain: {}", scRet.error().message());
        return false;
    }

    vkb::Swapchain vkbSc = scRet.value();
    m_swapchain = vkbSc.swapchain;
    m_swapchainFormat = vkbSc.image_format;
    m_swapchainExtent = vkbSc.extent;
    m_swapchainImages = vkbSc.get_images().value();
    m_swapchainImageViews = vkbSc.get_image_views().value();
    m_swapchainLayouts.assign(m_swapchainImages.size(), VK_IMAGE_LAYOUT_UNDEFINED);

    m_renderFinishedSemaphores.resize(m_swapchainImages.size(), VK_NULL_HANDLE);
    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (std::size_t i = 0; i < m_swapchainImages.size(); ++i) {
        if (vkCreateSemaphore(m_device, &semInfo, nullptr, &m_renderFinishedSemaphores[i]) != VK_SUCCESS) {
            LOG_ERROR("[Vulkan] Failed to create swapchain renderFinished semaphore");
            return false;
        }
        const std::string imgName = "SwapchainImage_" + std::to_string(i);
        SetDebugObjectName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(m_swapchainImages[i]), imgName.c_str());
        SetDebugObjectName(VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<uint64_t>(m_swapchainImageViews[i]), imgName.c_str());
    }

    // Create paired swapchain depth attachment (D32_SFLOAT)
    VkImageCreateInfo depthImgInfo{};
    depthImgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    depthImgInfo.imageType = VK_IMAGE_TYPE_2D;
    depthImgInfo.format = VK_FORMAT_D32_SFLOAT;
    depthImgInfo.extent = { std::max(m_swapchainExtent.width, 1u), std::max(m_swapchainExtent.height, 1u), 1 };
    depthImgInfo.mipLevels = 1;
    depthImgInfo.arrayLayers = 1;
    depthImgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    depthImgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    depthImgInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    depthImgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    depthImgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo depthAllocInfo{};
    depthAllocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(m_allocator, &depthImgInfo, &depthAllocInfo, &m_swapchainDepthImage, &m_swapchainDepthAlloc, nullptr) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] Failed to create swapchain depth image");
        return false;
    }

    VkImageViewCreateInfo depthViewInfo{};
    depthViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    depthViewInfo.image = m_swapchainDepthImage;
    depthViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    depthViewInfo.format = VK_FORMAT_D32_SFLOAT;
    depthViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depthViewInfo.subresourceRange.baseMipLevel = 0;
    depthViewInfo.subresourceRange.levelCount = 1;
    depthViewInfo.subresourceRange.baseArrayLayer = 0;
    depthViewInfo.subresourceRange.layerCount = 1;
    if (vkCreateImageView(m_device, &depthViewInfo, nullptr, &m_swapchainDepthView) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] Failed to create swapchain depth view");
        return false;
    }
    m_swapchainDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    SetDebugObjectName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(m_swapchainDepthImage), "SwapchainDepth");

    LOG_INFO("[Vulkan] Swapchain created: {}x{}, {} images, format={}", m_swapchainExtent.width, m_swapchainExtent.height, m_swapchainImages.size(), static_cast<int>(m_swapchainFormat));
    return true;
}

void VKDevice::DestroySwapchain() {
    if (m_swapchainDepthView != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device, m_swapchainDepthView, nullptr);
        m_swapchainDepthView = VK_NULL_HANDLE;
    }
    if (m_swapchainDepthImage != VK_NULL_HANDLE) {
        vmaDestroyImage(m_allocator, m_swapchainDepthImage, m_swapchainDepthAlloc);
        m_swapchainDepthImage = VK_NULL_HANDLE;
        m_swapchainDepthAlloc = VK_NULL_HANDLE;
    }
    for (VkSemaphore sem : m_renderFinishedSemaphores) {
        if (sem != VK_NULL_HANDLE) vkDestroySemaphore(m_device, sem, nullptr);
    }
    m_renderFinishedSemaphores.clear();

    for (VkImageView view : m_swapchainImageViews) {
        if (view != VK_NULL_HANDLE) vkDestroyImageView(m_device, view, nullptr);
    }
    m_swapchainImageViews.clear();
    m_swapchainImages.clear();
    m_swapchainLayouts.clear();

    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

void VKDevice::RecreateSwapchain() {
    if (!m_window) return;
    int w = 0, h = 0;
    glfwGetFramebufferSize(m_window, &w, &h);
    if (w <= 0 || h <= 0) {
        return; // Window minimized; wait until restored
    }
    vkDeviceWaitIdle(m_device);
    DestroySwapchain();
    CreateSwapchain(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    m_swapchainNeedsResize = false;
}

bool VKDevice::CreateFrameSlotsAndSync() {
    // Timeline semaphore for Frames-in-Flight = 2 + setup submissions (SIGGRAPH 2026 slide 102)
    VkSemaphoreTypeCreateInfo timelineType{};
    timelineType.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    timelineType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    timelineType.initialValue = 0;

    VkSemaphoreCreateInfo timelineInfo{};
    timelineInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    timelineInfo.pNext = &timelineType;
    if (vkCreateSemaphore(m_device, &timelineInfo, nullptr, &m_timelineSemaphore) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] Failed to create timeline semaphore");
        return false;
    }
    SetDebugObjectName(VK_OBJECT_TYPE_SEMAPHORE, reinterpret_cast<uint64_t>(m_timelineSemaphore), "MainTimelineSemaphore");

    VkSemaphoreCreateInfo binarySemInfo{};
    binarySemInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        VKFrameSlot& slot = m_frames[i];

        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_graphicsQueueFamily;
        if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &slot.commandPool) != VK_SUCCESS) {
            return false;
        }

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = slot.commandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(m_device, &allocInfo, &slot.commandBuffer) != VK_SUCCESS) {
            return false;
        }

        if (vkCreateSemaphore(m_device, &binarySemInfo, nullptr, &slot.imageAvailableSemaphore) != VK_SUCCESS) {
            return false;
        }

        // Per-frame linear Host-Visible Coherent buffer for dynamic UBO ring updates
        VkBufferCreateInfo uboInfo{};
        uboInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        uboInfo.size = kDynamicUboBytesPerFrame;
        uboInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        uboInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo vmaInfo{};
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO;
        vmaInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo outInfo{};
        if (vmaCreateBuffer(m_allocator, &uboInfo, &vmaInfo, &slot.dynamicUboBuffer, &slot.dynamicUboAlloc, &outInfo) != VK_SUCCESS) {
            LOG_ERROR("[Vulkan] Failed to create per-frame dynamic UBO ring buffer");
            return false;
        }

        VkBufferDeviceAddressInfo bdaInfo{};
        bdaInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        bdaInfo.buffer = slot.dynamicUboBuffer;
        slot.dynamicUboGpuAddr = vkGetBufferDeviceAddress(m_device, &bdaInfo);
        slot.dynamicUboMapped = static_cast<uint8_t*>(outInfo.pMappedData);
        slot.dynamicUboSize = kDynamicUboBytesPerFrame;
        slot.dynamicUboCursor = 0;

        const std::string name = "FrameDynamicUBO_" + std::to_string(i);
        SetDebugObjectName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(slot.dynamicUboBuffer), name.c_str());
    }

    // Immediate & Setup command pool
    VkCommandPoolCreateInfo immPoolInfo{};
    immPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    immPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    immPoolInfo.queueFamilyIndex = m_graphicsQueueFamily;
    if (vkCreateCommandPool(m_device, &immPoolInfo, nullptr, &m_immediatePool) != VK_SUCCESS) {
        return false;
    }

    VkCommandBufferAllocateInfo immAlloc{};
    immAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    immAlloc.commandPool = m_immediatePool;
    immAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    immAlloc.commandBufferCount = 2;
    VkCommandBuffer bufs[2] = {};
    if (vkAllocateCommandBuffers(m_device, &immAlloc, bufs) != VK_SUCCESS) {
        return false;
    }
    m_immediateCmdBuf = bufs[0];
    m_setupCmdBuf = bufs[1];

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(m_device, &fenceInfo, nullptr, &m_immediateFence) != VK_SUCCESS) {
        return false;
    }

    // Timestamp query pool
    VkQueryPoolCreateInfo qpInfo{};
    qpInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qpInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qpInfo.queryCount = kMaxTimestampQueries;
    if (vkCreateQueryPool(m_device, &qpInfo, nullptr, &m_timestampQueryPool) == VK_SUCCESS) {
        vkResetQueryPool(m_device, m_timestampQueryPool, 0, kMaxTimestampQueries);
    }

    return true;
}

bool VKDevice::CreateFallbackResources() {
    TextureDesc desc{};
    desc.type = TextureType::Tex2D;
    desc.format = Format::RGBA8_UNORM;
    desc.width = 1;
    desc.height = 1;
    desc.mipLevels = 1;
    desc.usage = TextureUsage::Sampled | TextureUsage::TransferDst;
    desc.debugName = "VK_FallbackWhite1x1";
    m_fallbackTexture = CreateTexture(desc);
    const uint8_t white[4] = { 255, 255, 255, 255 };
    UploadTextureData(m_fallbackTexture, 0, 0, 0, 0, 1, 1, 1, PixelDataFormat::RGBA8_UBYTE, white);

    if (const VKTextureRecord* rec = GetTexture(m_fallbackTexture)) {
        m_fallbackCombinedDescIndex = rec->defaultCombinedDescIndex;
    }
    return m_fallbackTexture.IsValid();
}

void VKDevice::SetDebugObjectName(VkObjectType type, uint64_t handle, const char* name) const {
    if (!m_ext.setObjectName || !name || *name == '\0' || handle == 0) return;
    VkDebugUtilsObjectNameInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    m_ext.setObjectName(m_device, &info);
}

void VKDevice::ImmediateSubmit(const std::function<void(VkCommandBuffer)>& recordFn) {
    vkResetCommandBuffer(m_immediateCmdBuf, 0);
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(m_immediateCmdBuf, &beginInfo);

    recordFn(m_immediateCmdBuf);

    vkEndCommandBuffer(m_immediateCmdBuf);

    VkCommandBufferSubmitInfo cmdSubmit{};
    cmdSubmit.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmdSubmit.commandBuffer = m_immediateCmdBuf;

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &cmdSubmit;

    vkResetFences(m_device, 1, &m_immediateFence);
    vkQueueSubmit2(m_graphicsQueue, 1, &submitInfo, m_immediateFence);
    vkWaitForFences(m_device, 1, &m_immediateFence, VK_TRUE, UINT64_MAX);
}

void VKDevice::RequestSwapchainResize(uint32_t width, uint32_t height) {
    m_pendingWidth = width;
    m_pendingHeight = height;
    m_swapchainNeedsResize = true;
}

void VKDevice::WaitIdle() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
    FlushDeferredDestroys(UINT64_MAX);
}

bool VKDevice::ShouldDeferDestroy() const {
    return m_inFrame || (m_commandList && m_commandList->IsRecording());
}

void VKDevice::FlushDeferredDestroys(uint64_t completedTimeline) {
    if (m_deferredDestroys.empty() || m_device == VK_NULL_HANDLE) return;
    std::vector<DeferredDestroy> remaining;
    remaining.reserve(m_deferredDestroys.size());
    for (auto& item : m_deferredDestroys) {
        if (item.readyTimeline > completedTimeline) {
            remaining.push_back(std::move(item));
            continue;
        }
        if (item.evictTexturePack != 0) {
            m_descriptorHeap.EvictOverridesForTexture(item.evictTexturePack);
        }
        if (item.freeCombinedSlot != UINT32_MAX) {
            m_descriptorHeap.FreeCombinedSlot(item.freeCombinedSlot);
        }
        if (item.freeStaticBufferSlot != UINT32_MAX) {
            m_descriptorHeap.FreeStaticBufferSlot(item.freeStaticBufferSlot);
        }
        for (VkImageView v : item.imageViews) {
            if (v != VK_NULL_HANDLE) vkDestroyImageView(m_device, v, nullptr);
        }
        if (item.image != VK_NULL_HANDLE) {
            vmaDestroyImage(m_allocator, item.image, item.imageAlloc);
        }
        if (item.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, item.buffer, item.bufferAlloc);
        }
        if (m_ext.destroyShader) {
            if (item.vertexShader != VK_NULL_HANDLE) m_ext.destroyShader(m_device, item.vertexShader, nullptr);
            if (item.fragmentShader != VK_NULL_HANDLE) m_ext.destroyShader(m_device, item.fragmentShader, nullptr);
        }
    }
    m_deferredDestroys = std::move(remaining);
}

VkImage VKDevice::GetCurrentSwapchainImage() const {
    return (m_swapchainImageIndex < m_swapchainImages.size()) ? m_swapchainImages[m_swapchainImageIndex] : VK_NULL_HANDLE;
}

VkImageView VKDevice::GetCurrentSwapchainImageView() const {
    return (m_swapchainImageIndex < m_swapchainImageViews.size()) ? m_swapchainImageViews[m_swapchainImageIndex] : VK_NULL_HANDLE;
}

VkImageLayout& VKDevice::GetCurrentSwapchainLayout() {
    return m_swapchainLayouts[m_swapchainImageIndex];
}

VkCommandBuffer VKDevice::GetActiveCommandBuffer() const {
    return m_inFrame ? m_frames[m_frameIndex].commandBuffer : m_setupCmdBuf;
}

void VKDevice::BeginFrame() {
    m_frameAcquired = false;

    int fbW = 0, fbH = 0;
    if (m_window) glfwGetFramebufferSize(m_window, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0) {
        m_inFrame = false;
        return;
    }

    if (m_swapchainNeedsResize ||
        static_cast<uint32_t>(fbW) != m_swapchainExtent.width ||
        static_cast<uint32_t>(fbH) != m_swapchainExtent.height) {
        RecreateSwapchain();
    }

    VKFrameSlot& slot = m_frames[m_frameIndex];
    if (slot.timelineValue > 0) {
        VkSemaphoreWaitInfo waitInfo{};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        waitInfo.semaphoreCount = 1;
        waitInfo.pSemaphores = &m_timelineSemaphore;
        waitInfo.pValues = &slot.timelineValue;
        vkWaitSemaphores(m_device, &waitInfo, UINT64_MAX);
        FlushDeferredDestroys(slot.timelineValue);
    }

    vkResetCommandPool(m_device, slot.commandPool, 0);
    slot.dynamicUboCursor = 0;
    m_descriptorHeap.ResetDynamicBufferDescriptors(m_frameIndex);

    const VkResult acq = vkAcquireNextImageKHR(
        m_device,
        m_swapchain,
        UINT64_MAX,
        slot.imageAvailableSemaphore,
        VK_NULL_HANDLE,
        &m_swapchainImageIndex
    );

    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        RecreateSwapchain();
        m_inFrame = false;
        return;
    }
    if (acq == VK_SUBOPTIMAL_KHR) {
        m_swapchainNeedsResize = true;
    } else if (acq != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vkAcquireNextImageKHR failed: {}", static_cast<int>(acq));
        m_inFrame = false;
        return;
    }

    m_inFrame = true;
    m_frameAcquired = true;
}

void VKDevice::Submit(RHICommandList& /*cmd*/) {
    if (m_inFrame) {
        if (!m_frameAcquired) return;

        VKFrameSlot& slot = m_frames[m_frameIndex];
        const uint64_t signalValue = ++m_timelineCounter;
        slot.timelineValue = signalValue;

        VkSemaphoreSubmitInfo waitSem{};
        waitSem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waitSem.semaphore = slot.imageAvailableSemaphore;
        waitSem.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

        VkSemaphoreSubmitInfo signalSems[2]{};
        signalSems[0].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalSems[0].semaphore = m_renderFinishedSemaphores[m_swapchainImageIndex];
        signalSems[0].stageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;

        signalSems[1].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalSems[1].semaphore = m_timelineSemaphore;
        signalSems[1].value = signalValue;
        signalSems[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        VkCommandBufferSubmitInfo cmdSubmit{};
        cmdSubmit.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdSubmit.commandBuffer = slot.commandBuffer;

        VkSubmitInfo2 submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.waitSemaphoreInfoCount = 1;
        submitInfo.pWaitSemaphoreInfos = &waitSem;
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos = &cmdSubmit;
        submitInfo.signalSemaphoreInfoCount = 2;
        submitInfo.pSignalSemaphoreInfos = signalSems;

        const VkResult res = vkQueueSubmit2(m_graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
        if (res != VK_SUCCESS) {
            LOG_ERROR("[Vulkan] vkQueueSubmit2 (frame) failed: {}", static_cast<int>(res));
        }
    } else {
        // One-time setup command buffer submission (e.g., initial Scene::Load / LUT bake)
        const uint64_t signalValue = ++m_timelineCounter;

        VkSemaphoreSubmitInfo signalSem{};
        signalSem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalSem.semaphore = m_timelineSemaphore;
        signalSem.value = signalValue;
        signalSem.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        VkCommandBufferSubmitInfo cmdSubmit{};
        cmdSubmit.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdSubmit.commandBuffer = m_setupCmdBuf;

        VkSubmitInfo2 submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos = &cmdSubmit;
        submitInfo.signalSemaphoreInfoCount = 1;
        submitInfo.pSignalSemaphoreInfos = &signalSem;

        if (vkQueueSubmit2(m_graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS) {
            VkSemaphoreWaitInfo waitInfo{};
            waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
            waitInfo.semaphoreCount = 1;
            waitInfo.pSemaphores = &m_timelineSemaphore;
            waitInfo.pValues = &signalValue;
            vkWaitSemaphores(m_device, &waitInfo, UINT64_MAX);
        }
        m_frames[m_frameIndex].dynamicUboCursor = 0;
        m_descriptorHeap.ResetDynamicBufferDescriptors(m_frameIndex);
        FlushDeferredDestroys(signalValue);
    }
}

void VKDevice::EndFrame() {
    if (!m_inFrame || !m_frameAcquired) {
        m_inFrame = false;
        m_frameAcquired = false;
        return;
    }

    VkSemaphore waitSem = m_renderFinishedSemaphores[m_swapchainImageIndex];
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &waitSem;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &m_swapchain;
    presentInfo.pImageIndices = &m_swapchainImageIndex;

    const VkResult res = vkQueuePresentKHR(m_presentQueue, &presentInfo);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        m_swapchainNeedsResize = true;
    } else if (res != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vkQueuePresentKHR failed: {}", static_cast<int>(res));
    }

    m_inFrame = false;
    m_frameAcquired = false;
    m_frameIndex = (m_frameIndex + 1u) % kMaxFramesInFlight;
}

BufferHandle VKDevice::CreateBuffer(const BufferDesc& desc) {
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (HasFlag(desc.usage, BufferUsage::Vertex))      usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (HasFlag(desc.usage, BufferUsage::Index))       usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (HasFlag(desc.usage, BufferUsage::Uniform))     usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (HasFlag(desc.usage, BufferUsage::Storage))     usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (HasFlag(desc.usage, BufferUsage::TransferSrc)) usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    const VkDeviceSize allocSize = std::max<VkDeviceSize>(desc.size, 16);

    VkBufferCreateInfo bufInfo{};
    bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufInfo.size = allocSize;
    bufInfo.usage = usage;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo vmaInfo{};
    if (desc.memoryUsage == MemoryUsage::HostVisible || desc.memoryUsage == MemoryUsage::Staging) {
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO;
        vmaInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    } else {
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    }

    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VmaAllocationInfo outInfo{};
    if (vmaCreateBuffer(m_allocator, &bufInfo, &vmaInfo, &buffer, &allocation, &outInfo) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vmaCreateBuffer failed ({} bytes)", allocSize);
        return {};
    }

    VkBufferDeviceAddressInfo bdaInfo{};
    bdaInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    bdaInfo.buffer = buffer;
    const VkDeviceAddress gpuAddr = vkGetBufferDeviceAddress(m_device, &bdaInfo);

    if (desc.initialData && desc.size > 0) {
        if (outInfo.pMappedData) {
            std::memcpy(outInfo.pMappedData, desc.initialData, desc.size);
        } else {
            // Upload via temporary staging buffer
            VkBufferCreateInfo stgInfo{};
            stgInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            stgInfo.size = desc.size;
            stgInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            VmaAllocationCreateInfo stgVma{};
            stgVma.usage = VMA_MEMORY_USAGE_AUTO;
            stgVma.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VkBuffer stgBuf = VK_NULL_HANDLE;
            VmaAllocation stgAlloc = VK_NULL_HANDLE;
            VmaAllocationInfo stgOut{};
            if (vmaCreateBuffer(m_allocator, &stgInfo, &stgVma, &stgBuf, &stgAlloc, &stgOut) == VK_SUCCESS) {
                std::memcpy(stgOut.pMappedData, desc.initialData, desc.size);
                ImmediateSubmit([&](VkCommandBuffer cmd) {
                    VkBufferCopy2 region{};
                    region.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2;
                    region.size = desc.size;
                    VkCopyBufferInfo2 copyInfo{};
                    copyInfo.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2;
                    copyInfo.srcBuffer = stgBuf;
                    copyInfo.dstBuffer = buffer;
                    copyInfo.regionCount = 1;
                    copyInfo.pRegions = &region;
                    vkCmdCopyBuffer2(cmd, &copyInfo);
                });
                vmaDestroyBuffer(m_allocator, stgBuf, stgAlloc);
            }
        }
    }

    SetDebugObjectName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(buffer), desc.debugName);

    uint32_t slot = 0;
    if (!m_freeBuffers.empty()) {
        slot = m_freeBuffers.back();
        m_freeBuffers.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_buffers.size());
        m_buffers.emplace_back();
    }

    VKBufferRecord& rec = m_buffers[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.desc = desc;
    rec.buffer = buffer;
    rec.allocation = allocation;
    rec.gpuAddress = gpuAddr;
    rec.mapped = outInfo.pMappedData;
    rec.staticDescIndex = UINT32_MAX;
    rec.currentDescIndex = UINT32_MAX;

    if (HasFlag(desc.usage, BufferUsage::Uniform) || HasFlag(desc.usage, BufferUsage::Storage)) {
        const VkDescriptorType vkType = HasFlag(desc.usage, BufferUsage::Uniform)
            ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        rec.staticDescIndex = m_descriptorHeap.AllocateStaticBufferSlot();
        m_descriptorHeap.WriteBufferDescriptor(rec.staticDescIndex, gpuAddr, allocSize, vkType);
        rec.currentDescIndex = rec.staticDescIndex;
    }

    return BufferHandle{ slot, rec.generation };
}

void VKDevice::DestroyBuffer(BufferHandle handle) {
    if (!handle.IsValid() || handle.index >= m_buffers.size()) return;
    VKBufferRecord& rec = m_buffers[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    if (ShouldDeferDestroy()) {
        DeferredDestroy d{};
        d.readyTimeline = m_timelineCounter + 1;
        d.buffer = rec.buffer;
        d.bufferAlloc = rec.allocation;
        d.freeStaticBufferSlot = rec.staticDescIndex;
        m_deferredDestroys.push_back(std::move(d));
    } else {
        if (rec.staticDescIndex != UINT32_MAX) {
            m_descriptorHeap.FreeStaticBufferSlot(rec.staticDescIndex);
        }
        if (rec.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, rec.buffer, rec.allocation);
        }
    }
    rec.buffer = VK_NULL_HANDLE;
    rec.allocation = VK_NULL_HANDLE;
    rec.mapped = nullptr;
    rec.gpuAddress = 0;
    rec.staticDescIndex = UINT32_MAX;
    rec.currentDescIndex = UINT32_MAX;
    rec.alive = false;
    m_freeBuffers.push_back(handle.index);
}

void VKDevice::UpdateBuffer(BufferHandle handle, std::size_t offset, std::size_t size, const void* data) {
    VKBufferRecord* rec = GetBufferMutable(handle);
    if (!rec || !data || size == 0) return;

    // For Uniform Buffers updated dynamically during recording (e.g., SkyAtmosphere UBO updated multiple times per frame),
    // sub-allocate from the per-frame dynamic UBO ring buffer and write a fresh transient descriptor in Resource Heap!
    if (HasFlag(rec->desc.usage, BufferUsage::Uniform) && offset == 0) {
        VKFrameSlot& slot = m_frames[m_frameIndex];
        const VkDeviceSize alignedCursor = AlignUp(slot.dynamicUboCursor, m_minUboAlignment);
        if (alignedCursor + size <= slot.dynamicUboSize) {
            std::memcpy(slot.dynamicUboMapped + alignedCursor, data, size);
            const VkDeviceAddress sliceAddr = slot.dynamicUboGpuAddr + alignedCursor;
            slot.dynamicUboCursor = alignedCursor + size;

            rec->currentDescIndex = m_descriptorHeap.AllocateDynamicBufferSlot(
                m_frameIndex,
                sliceAddr,
                size,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
            );
            return;
        }
    }

    if (rec->mapped) {
        std::memcpy(static_cast<uint8_t*>(rec->mapped) + offset, data, size);
        return;
    }

    // Fallback staging copy for DeviceLocal buffers (e.g. Terrain FlattenArea VBO update)
    VkBufferCreateInfo stgInfo{};
    stgInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stgInfo.size = size;
    stgInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo stgVma{};
    stgVma.usage = VMA_MEMORY_USAGE_AUTO;
    stgVma.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer stgBuf = VK_NULL_HANDLE;
    VmaAllocation stgAlloc = VK_NULL_HANDLE;
    VmaAllocationInfo stgOut{};
    if (vmaCreateBuffer(m_allocator, &stgInfo, &stgVma, &stgBuf, &stgAlloc, &stgOut) == VK_SUCCESS) {
        std::memcpy(stgOut.pMappedData, data, size);
        ImmediateSubmit([&](VkCommandBuffer cmd) {
            VkBufferCopy2 region{};
            region.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2;
            region.dstOffset = offset;
            region.size = size;
            VkCopyBufferInfo2 copyInfo{};
            copyInfo.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2;
            copyInfo.srcBuffer = stgBuf;
            copyInfo.dstBuffer = rec->buffer;
            copyInfo.regionCount = 1;
            copyInfo.pRegions = &region;
            vkCmdCopyBuffer2(cmd, &copyInfo);
        });
        vmaDestroyBuffer(m_allocator, stgBuf, stgAlloc);
    }
}

TextureHandle VKDevice::CreateTexture(const TextureDesc& desc) {
    const uint32_t width = std::max(desc.width, 1u);
    const uint32_t height = std::max(desc.height, 1u);
    const uint32_t depth = (desc.type == TextureType::Tex3D) ? std::max(desc.depthOrLayers, 1u) : 1u;
    uint32_t arrayLayers = 1u;
    if (desc.type == TextureType::Tex2DArray)   arrayLayers = std::max(desc.depthOrLayers, 1u);
    if (desc.type == TextureType::TexCube)      arrayLayers = 6u;
    if (desc.type == TextureType::TexCubeArray) arrayLayers = std::max(desc.depthOrLayers, 6u);

    const uint32_t mipLevels = (desc.mipLevels == 0) ? CalculateMipCount(width, height, depth) : desc.mipLevels;
    const VkFormat vkFormat = ToVKFormat(desc.format);
    const bool isDepth = IsDepthFormat(desc.format);

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (HasFlag(desc.usage, TextureUsage::Sampled)) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (HasFlag(desc.usage, TextureUsage::ColorAttachment) && !isDepth) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (HasFlag(desc.usage, TextureUsage::DepthStencilAttachment) || isDepth) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (HasFlag(desc.usage, TextureUsage::Storage) && !isDepth) usage |= VK_IMAGE_USAGE_STORAGE_BIT;

    VkImageCreateInfo imgInfo{};
    imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imgInfo.imageType = ToVKImageType(desc.type);
    imgInfo.format = vkFormat;
    imgInfo.extent = { width, height, depth };
    imgInfo.mipLevels = mipLevels;
    imgInfo.arrayLayers = arrayLayers;
    imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgInfo.usage = usage;
    imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (desc.type == TextureType::TexCube || desc.type == TextureType::TexCubeArray) {
        imgInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }
    if (desc.type == TextureType::Tex3D && HasFlag(desc.usage, TextureUsage::ColorAttachment)) {
        imgInfo.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    }

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    if (vmaCreateImage(m_allocator, &imgInfo, &allocInfo, &image, &allocation, nullptr) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vmaCreateImage failed ({}x{}x{}, fmt={})", width, height, depth, static_cast<int>(vkFormat));
        return {};
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image;
    viewInfo.viewType = ToVKImageViewType(desc.type);
    viewInfo.format = vkFormat;
    viewInfo.subresourceRange.aspectMask = GetImageAspect(desc.format);
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = mipLevels;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = arrayLayers;

    VkImageView defaultView = VK_NULL_HANDLE;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &defaultView) != VK_SUCCESS) {
        vmaDestroyImage(m_allocator, image, allocation);
        LOG_ERROR("[Vulkan] vkCreateImageView failed");
        return {};
    }

    SetDebugObjectName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(image), desc.debugName);
    SetDebugObjectName(VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<uint64_t>(defaultView), desc.debugName);

    // Transition immediately to VK_IMAGE_LAYOUT_GENERAL (VK_KHR_unified_image_layouts) so sampled reads are always valid
    ImmediateSubmit([&](VkCommandBuffer cmd) {
        RecordImageBarrier(
            cmd,
            image,
            GetImageAspect(desc.format),
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
        );
    });

    uint32_t slot = 0;
    if (!m_freeTextures.empty()) {
        slot = m_freeTextures.back();
        m_freeTextures.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_textures.size());
        m_textures.emplace_back();
    }

    VKTextureRecord& rec = m_textures[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.desc = desc;
    rec.desc.width = width;
    rec.desc.height = height;
    rec.desc.depthOrLayers = (desc.type == TextureType::Tex3D) ? depth : arrayLayers;
    rec.desc.mipLevels = mipLevels;
    rec.vkFormat = vkFormat;
    rec.image = image;
    rec.allocation = allocation;
    rec.defaultView = defaultView;
    rec.defaultViewInfo = viewInfo;
    rec.defaultSamplerInfo = ToVKSamplerCreateInfo(desc.defaultSampler, mipLevels);
    rec.currentLayout = VK_IMAGE_LAYOUT_GENERAL;
    rec.attachmentViewCache.clear();

    // Register combined (Image, DefaultSampler) descriptor pair in Descriptor Heaps
    if (HasFlag(desc.usage, TextureUsage::Sampled)) {
        rec.defaultCombinedDescIndex = m_descriptorHeap.AllocateCombinedSlot();
        m_descriptorHeap.WriteImageDescriptor(rec.defaultCombinedDescIndex, rec.defaultViewInfo, VK_IMAGE_LAYOUT_GENERAL);
        m_descriptorHeap.WriteSamplerDescriptor(rec.defaultCombinedDescIndex, rec.defaultSamplerInfo);
    } else {
        rec.defaultCombinedDescIndex = UINT32_MAX;
    }

    return TextureHandle{ slot, rec.generation };
}

void VKDevice::DestroyTexture(TextureHandle handle) {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return;
    VKTextureRecord& rec = m_textures[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    if (ShouldDeferDestroy()) {
        DeferredDestroy d{};
        d.readyTimeline = m_timelineCounter + 1;
        d.evictTexturePack = handle.Pack();
        d.freeCombinedSlot = rec.defaultCombinedDescIndex;
        d.image = rec.image;
        d.imageAlloc = rec.allocation;
        if (rec.defaultView != VK_NULL_HANDLE) d.imageViews.push_back(rec.defaultView);
        for (auto& kv : rec.attachmentViewCache) {
            if (kv.second != VK_NULL_HANDLE) d.imageViews.push_back(kv.second);
        }
        m_deferredDestroys.push_back(std::move(d));
    } else {
        m_descriptorHeap.EvictOverridesForTexture(handle.Pack());
        if (rec.defaultCombinedDescIndex != UINT32_MAX) {
            m_descriptorHeap.FreeCombinedSlot(rec.defaultCombinedDescIndex);
        }
        for (auto& kv : rec.attachmentViewCache) {
            if (kv.second != VK_NULL_HANDLE) vkDestroyImageView(m_device, kv.second, nullptr);
        }
        if (rec.defaultView != VK_NULL_HANDLE) vkDestroyImageView(m_device, rec.defaultView, nullptr);
        if (rec.image != VK_NULL_HANDLE) vmaDestroyImage(m_allocator, rec.image, rec.allocation);
    }
    rec.attachmentViewCache.clear();
    rec.defaultView = VK_NULL_HANDLE;
    rec.image = VK_NULL_HANDLE;
    rec.allocation = VK_NULL_HANDLE;
    rec.defaultCombinedDescIndex = UINT32_MAX;
    rec.alive = false;
    m_freeTextures.push_back(handle.index);
}

void VKDevice::UploadTextureData(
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
) {
    VKTextureRecord* rec = GetTextureMutable(handle);
    if (!rec || !pixels || width == 0 || height == 0 || depth == 0) return;

    const std::size_t pixelCount = static_cast<std::size_t>(width) * height * depth;
    std::vector<uint8_t> converted;
    const void* srcPtr = pixels;
    VkDeviceSize uploadBytes = 0;

    if (rec->vkFormat == VK_FORMAT_R8G8B8A8_UNORM) {
        uploadBytes = pixelCount * 4;
        if (dataFormat == PixelDataFormat::RGBA8_UBYTE) {
            srcPtr = pixels;
        } else if (dataFormat == PixelDataFormat::RGB8_UBYTE) {
            converted.resize(uploadBytes);
            const uint8_t* src = static_cast<const uint8_t*>(pixels);
            for (std::size_t i = 0; i < pixelCount; ++i) {
                converted[i * 4 + 0] = src[i * 3 + 0];
                converted[i * 4 + 1] = src[i * 3 + 1];
                converted[i * 4 + 2] = src[i * 3 + 2];
                converted[i * 4 + 3] = 255;
            }
            srcPtr = converted.data();
        } else if (dataFormat == PixelDataFormat::BGRA8_UBYTE) {
            converted.resize(uploadBytes);
            const uint8_t* src = static_cast<const uint8_t*>(pixels);
            for (std::size_t i = 0; i < pixelCount; ++i) {
                converted[i * 4 + 0] = src[i * 4 + 2];
                converted[i * 4 + 1] = src[i * 4 + 1];
                converted[i * 4 + 2] = src[i * 4 + 0];
                converted[i * 4 + 3] = src[i * 4 + 3];
            }
            srcPtr = converted.data();
        }
    } else if (rec->vkFormat == VK_FORMAT_R32G32B32A32_SFLOAT) {
        uploadBytes = pixelCount * 16;
        if (dataFormat == PixelDataFormat::RGBA32_FLOAT) {
            srcPtr = pixels;
        } else if (dataFormat == PixelDataFormat::RGB32_FLOAT) {
            converted.resize(uploadBytes);
            const float* src = static_cast<const float*>(pixels);
            float* dst = reinterpret_cast<float*>(converted.data());
            for (std::size_t i = 0; i < pixelCount; ++i) {
                dst[i * 4 + 0] = src[i * 3 + 0];
                dst[i * 4 + 1] = src[i * 3 + 1];
                dst[i * 4 + 2] = src[i * 3 + 2];
                dst[i * 4 + 3] = 1.0f;
            }
            srcPtr = converted.data();
        }
    } else if (rec->vkFormat == VK_FORMAT_R16G16B16A16_SFLOAT) {
        uploadBytes = pixelCount * 8;
        converted.resize(uploadBytes);
        uint16_t* dst = reinterpret_cast<uint16_t*>(converted.data());
        const float* src = static_cast<const float*>(pixels);
        const bool hasAlpha = (dataFormat == PixelDataFormat::RGBA32_FLOAT);
        const std::size_t stride = hasAlpha ? 4 : 3;
        for (std::size_t i = 0; i < pixelCount; ++i) {
            dst[i * 4 + 0] = FloatToHalf(src[i * stride + 0]);
            dst[i * 4 + 1] = FloatToHalf(src[i * stride + 1]);
            dst[i * 4 + 2] = FloatToHalf(src[i * stride + 2]);
            dst[i * 4 + 3] = FloatToHalf(hasAlpha ? src[i * stride + 3] : 1.0f);
        }
        srcPtr = converted.data();
    } else {
        uploadBytes = pixelCount * FormatBytesPerPixel(rec->desc.format);
    }

    VkBufferCreateInfo stgInfo{};
    stgInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stgInfo.size = uploadBytes;
    stgInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo stgVma{};
    stgVma.usage = VMA_MEMORY_USAGE_AUTO;
    stgVma.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VkBuffer stgBuf = VK_NULL_HANDLE;
    VmaAllocation stgAlloc = VK_NULL_HANDLE;
    VmaAllocationInfo stgOut{};
    if (vmaCreateBuffer(m_allocator, &stgInfo, &stgVma, &stgBuf, &stgAlloc, &stgOut) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] UploadTextureData failed creating staging buffer");
        return;
    }

    std::memcpy(stgOut.pMappedData, srcPtr, static_cast<std::size_t>(uploadBytes));

    ImmediateSubmit([&](VkCommandBuffer cmd) {
        VkBufferImageCopy2 region{};
        region.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
        region.imageSubresource.aspectMask = GetImageAspect(rec->desc.format);
        region.imageSubresource.mipLevel = mipLevel;
        region.imageSubresource.baseArrayLayer = (rec->desc.type == TextureType::Tex3D) ? 0u : z;
        region.imageSubresource.layerCount = (rec->desc.type == TextureType::Tex3D) ? 1u : depth;
        region.imageOffset = { static_cast<int32_t>(x), static_cast<int32_t>(y), (rec->desc.type == TextureType::Tex3D) ? static_cast<int32_t>(z) : 0 };
        region.imageExtent = { width, height, (rec->desc.type == TextureType::Tex3D) ? depth : 1u };

        VkCopyBufferToImageInfo2 copyInfo{};
        copyInfo.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2;
        copyInfo.srcBuffer = stgBuf;
        copyInfo.dstImage = rec->image;
        copyInfo.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        copyInfo.regionCount = 1;
        copyInfo.pRegions = &region;
        vkCmdCopyBufferToImage2(cmd, &copyInfo);

        RecordImageBarrier(
            cmd,
            rec->image,
            GetImageAspect(rec->desc.format),
            VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT
        );
    });

    vmaDestroyBuffer(m_allocator, stgBuf, stgAlloc);
}

bool VKDevice::ReadTextureData(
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
) {
    const VKTextureRecord* rec = GetTexture(handle);
    if (!rec || !outPixels || outByteSize == 0 || width == 0 || height == 0 || depth == 0) return false;

    // If called mid-setup (e.g. SkyAtmosphere::Load calling RenderTransmittanceLUT then SaveTransmittanceLUT),
    // flush pending setup commands so the GPU finishes rendering the LUT before staging readback.
    // Never interrupt an active BeginRendering scope!
    bool resumedSetupCmd = false;
    if (m_commandList && m_commandList->IsRecording() && !m_inFrame) {
        if (m_commandList->IsInRenderingScope()) {
            LOG_WARN("[Vulkan] ReadTextureData called inside active BeginRendering scope; skipping mid-pass flush");
            return false;
        }
        m_commandList->End();
        Submit(*m_commandList);
        resumedSetupCmd = true;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * height * depth;
    const VkDeviceSize rawBytes = pixelCount * FormatBytesPerPixel(rec->desc.format);

    VkBufferCreateInfo stgInfo{};
    stgInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    stgInfo.size = rawBytes;
    stgInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    VmaAllocationCreateInfo stgVma{};
    stgVma.usage = VMA_MEMORY_USAGE_AUTO;
    stgVma.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VkBuffer stgBuf = VK_NULL_HANDLE;
    VmaAllocation stgAlloc = VK_NULL_HANDLE;
    VmaAllocationInfo stgOut{};
    if (vmaCreateBuffer(m_allocator, &stgInfo, &stgVma, &stgBuf, &stgAlloc, &stgOut) != VK_SUCCESS) {
        return false;
    }

    ImmediateSubmit([&](VkCommandBuffer cmd) {
        RecordImageBarrier(
            cmd,
            rec->image,
            GetImageAspect(rec->desc.format),
            VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT
        );

        VkBufferImageCopy2 region{};
        region.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
        region.imageSubresource.aspectMask = GetImageAspect(rec->desc.format);
        region.imageSubresource.mipLevel = mipLevel;
        region.imageSubresource.baseArrayLayer = (rec->desc.type == TextureType::Tex3D) ? 0u : z;
        region.imageSubresource.layerCount = (rec->desc.type == TextureType::Tex3D) ? 1u : depth;
        region.imageOffset = { static_cast<int32_t>(x), static_cast<int32_t>(y), (rec->desc.type == TextureType::Tex3D) ? static_cast<int32_t>(z) : 0 };
        region.imageExtent = { width, height, (rec->desc.type == TextureType::Tex3D) ? depth : 1u };

        VkCopyImageToBufferInfo2 copyInfo{};
        copyInfo.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2;
        copyInfo.srcImage = rec->image;
        copyInfo.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        copyInfo.dstBuffer = stgBuf;
        copyInfo.regionCount = 1;
        copyInfo.pRegions = &region;
        vkCmdCopyImageToBuffer2(cmd, &copyInfo);
    });

    vmaInvalidateAllocation(m_allocator, stgAlloc, 0, rawBytes);

    if (rec->vkFormat == VK_FORMAT_R16G16B16A16_SFLOAT &&
        (dataFormat == PixelDataFormat::RGB32_FLOAT || dataFormat == PixelDataFormat::RGBA32_FLOAT)) {
        const uint16_t* src = static_cast<const uint16_t*>(stgOut.pMappedData);
        float* dst = static_cast<float*>(outPixels);
        const bool wantAlpha = (dataFormat == PixelDataFormat::RGBA32_FLOAT);
        const std::size_t dstStride = wantAlpha ? 4 : 3;
        const std::size_t maxPixels = std::min(pixelCount, outByteSize / (dstStride * sizeof(float)));
        for (std::size_t i = 0; i < maxPixels; ++i) {
            dst[i * dstStride + 0] = HalfToFloat(src[i * 4 + 0]);
            dst[i * dstStride + 1] = HalfToFloat(src[i * 4 + 1]);
            dst[i * dstStride + 2] = HalfToFloat(src[i * 4 + 2]);
            if (wantAlpha) dst[i * dstStride + 3] = HalfToFloat(src[i * 4 + 3]);
        }
    } else if (rec->vkFormat == VK_FORMAT_R8G8B8A8_UNORM && dataFormat == PixelDataFormat::RGB8_UBYTE) {
        const uint8_t* src = static_cast<const uint8_t*>(stgOut.pMappedData);
        uint8_t* dst = static_cast<uint8_t*>(outPixels);
        const std::size_t maxPixels = std::min(pixelCount, outByteSize / 3);
        for (std::size_t i = 0; i < maxPixels; ++i) {
            dst[i * 3 + 0] = src[i * 4 + 0];
            dst[i * 3 + 1] = src[i * 4 + 1];
            dst[i * 3 + 2] = src[i * 4 + 2];
        }
    } else {
        const std::size_t copyLen = std::min<std::size_t>(outByteSize, static_cast<std::size_t>(rawBytes));
        std::memcpy(outPixels, stgOut.pMappedData, copyLen);
    }

    vmaDestroyBuffer(m_allocator, stgBuf, stgAlloc);
    if (resumedSetupCmd && m_commandList) {
        m_commandList->Begin();
    }
    return true;
}

void VKDevice::RecordMipmapGeneration(VkCommandBuffer cmd, VKTextureRecord& tex) {
    if (tex.desc.mipLevels <= 1 || IsDepthFormat(tex.desc.format)) return;

    const uint32_t layerCount = (tex.desc.type == TextureType::Tex3D) ? 1u : tex.desc.depthOrLayers;
    int32_t mipW = static_cast<int32_t>(tex.desc.width);
    int32_t mipH = static_cast<int32_t>(tex.desc.height);
    int32_t mipD = (tex.desc.type == TextureType::Tex3D) ? static_cast<int32_t>(tex.desc.depthOrLayers) : 1;

    // Ensure all prior reads/writes across all mip levels (e.g. reused IBL_TempSkyCubemap across 24 slices)
    // complete before this mip chain blit starts.
    RecordImageBarrier(
        cmd, tex.image, VK_IMAGE_ASPECT_COLOR_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_BLIT_BIT,
        VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
        0, tex.desc.mipLevels, 0, layerCount
    );

    for (uint32_t level = 1; level < tex.desc.mipLevels; ++level) {
        if (level > 1) {
            RecordImageBarrier(
                cmd, tex.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                level - 1, 1, 0, layerCount
            );
        }

        const int32_t nextW = std::max(mipW / 2, 1);
        const int32_t nextH = std::max(mipH / 2, 1);
        const int32_t nextD = std::max(mipD / 2, 1);

        VkImageBlit2 blit{};
        blit.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
        blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, layerCount };
        blit.srcOffsets[0] = { 0, 0, 0 };
        blit.srcOffsets[1] = { mipW, mipH, mipD };
        blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, layerCount };
        blit.dstOffsets[0] = { 0, 0, 0 };
        blit.dstOffsets[1] = { nextW, nextH, nextD };

        VkBlitImageInfo2 blitInfo{};
        blitInfo.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
        blitInfo.srcImage = tex.image;
        blitInfo.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        blitInfo.dstImage = tex.image;
        blitInfo.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        blitInfo.regionCount = 1;
        blitInfo.pRegions = &blit;
        blitInfo.filter = VK_FILTER_LINEAR;
        vkCmdBlitImage2(cmd, &blitInfo);

        mipW = nextW;
        mipH = nextH;
        mipD = nextD;
    }

    RecordImageBarrier(
        cmd, tex.image, VK_IMAGE_ASPECT_COLOR_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, VK_ACCESS_2_SHADER_READ_BIT
    );
}

void VKDevice::GenerateMipmaps(TextureHandle handle) {
    VKTextureRecord* rec = GetTextureMutable(handle);
    if (!rec || rec->desc.mipLevels <= 1) return;
    ImmediateSubmit([&](VkCommandBuffer cmd) {
        RecordMipmapGeneration(cmd, *rec);
    });
}

void VKDevice::UpdateTextureSampler(TextureHandle handle, const SamplerDesc& samplerDesc) {
    VKTextureRecord* rec = GetTextureMutable(handle);
    if (!rec) return;
    rec->desc.defaultSampler = samplerDesc;
    rec->defaultSamplerInfo = ToVKSamplerCreateInfo(samplerDesc, rec->desc.mipLevels);
    if (rec->defaultCombinedDescIndex != UINT32_MAX) {
        m_descriptorHeap.WriteSamplerDescriptor(rec->defaultCombinedDescIndex, rec->defaultSamplerInfo);
    }
}

TextureViewHandle VKDevice::CreateTextureView(const TextureViewDesc& desc) {
    const VKTextureRecord* tex = GetTexture(desc.texture);
    if (!tex) return {};

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = tex->image;
    viewInfo.viewType = ToVKImageViewType(desc.viewType);
    viewInfo.format = tex->vkFormat;
    viewInfo.subresourceRange.aspectMask = GetImageAspect(tex->desc.format);
    viewInfo.subresourceRange.baseMipLevel = desc.baseMip;
    viewInfo.subresourceRange.levelCount = std::max(desc.mipCount, 1u);
    viewInfo.subresourceRange.baseArrayLayer = desc.baseLayer;
    viewInfo.subresourceRange.layerCount = std::max(desc.layerCount, 1u);

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
        return {};
    }
    SetDebugObjectName(VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<uint64_t>(view), desc.debugName);

    uint32_t slot = 0;
    if (!m_freeTextureViews.empty()) {
        slot = m_freeTextureViews.back();
        m_freeTextureViews.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_textureViews.size());
        m_textureViews.emplace_back();
    }

    VKTextureViewRecord& rec = m_textureViews[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.desc = desc;
    rec.view = view;
    rec.viewInfo = viewInfo;
    rec.combinedDescIndex = m_descriptorHeap.AllocateCombinedSlot();
    m_descriptorHeap.WriteImageDescriptor(rec.combinedDescIndex, viewInfo, VK_IMAGE_LAYOUT_GENERAL);
    m_descriptorHeap.WriteSamplerDescriptor(rec.combinedDescIndex, tex->defaultSamplerInfo);
    return TextureViewHandle{ slot, rec.generation };
}

void VKDevice::DestroyTextureView(TextureViewHandle handle) {
    if (!handle.IsValid() || handle.index >= m_textureViews.size()) return;
    VKTextureViewRecord& rec = m_textureViews[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    if (ShouldDeferDestroy()) {
        DeferredDestroy d{};
        d.readyTimeline = m_timelineCounter + 1;
        d.freeCombinedSlot = rec.combinedDescIndex;
        if (rec.view != VK_NULL_HANDLE) d.imageViews.push_back(rec.view);
        m_deferredDestroys.push_back(std::move(d));
    } else {
        if (rec.combinedDescIndex != UINT32_MAX) {
            m_descriptorHeap.FreeCombinedSlot(rec.combinedDescIndex);
        }
        if (rec.view != VK_NULL_HANDLE) {
            vkDestroyImageView(m_device, rec.view, nullptr);
        }
    }
    rec.view = VK_NULL_HANDLE;
    rec.combinedDescIndex = UINT32_MAX;
    rec.alive = false;
    m_freeTextureViews.push_back(handle.index);
}

SamplerHandle VKDevice::CreateSampler(const SamplerDesc& desc) {
    uint32_t slot = 0;
    if (!m_freeSamplers.empty()) {
        slot = m_freeSamplers.back();
        m_freeSamplers.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_samplers.size());
        m_samplers.emplace_back();
    }

    VKSamplerRecord& rec = m_samplers[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.desc = desc;
    rec.samplerInfo = ToVKSamplerCreateInfo(desc, 16);
    return SamplerHandle{ slot, rec.generation };
}

void VKDevice::DestroySampler(SamplerHandle handle) {
    if (!handle.IsValid() || handle.index >= m_samplers.size()) return;
    VKSamplerRecord& rec = m_samplers[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    m_descriptorHeap.EvictOverridesForSampler(handle.Pack());
    rec.alive = false;
    m_freeSamplers.push_back(handle.index);
}

ShaderHandle VKDevice::CreateShaderProgram(const ShaderProgramDesc& desc) {
    VKShaderProgramObject prog{};
    if (!m_shaderCache.CreateLinkedShaderProgram(desc, m_descriptorHeap, prog)) {
        return {};
    }

    uint32_t slot = 0;
    if (!m_freeShaders.empty()) {
        slot = m_freeShaders.back();
        m_freeShaders.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_shaders.size());
        m_shaders.emplace_back();
    }

    VKShaderRecord& rec = m_shaders[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.program = std::move(prog);
    return ShaderHandle{ slot, rec.generation };
}

void VKDevice::DestroyShader(ShaderHandle handle) {
    if (!handle.IsValid() || handle.index >= m_shaders.size()) return;
    VKShaderRecord& rec = m_shaders[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    if (ShouldDeferDestroy()) {
        DeferredDestroy d{};
        d.readyTimeline = m_timelineCounter + 1;
        d.vertexShader = rec.program.vertexShader;
        d.fragmentShader = rec.program.fragmentShader;
        rec.program.vertexShader = VK_NULL_HANDLE;
        rec.program.fragmentShader = VK_NULL_HANDLE;
        m_deferredDestroys.push_back(std::move(d));
    } else {
        m_shaderCache.DestroyShaderProgram(rec.program);
    }
    rec.alive = false;
    m_freeShaders.push_back(handle.index);
}

const ShaderReflection* VKDevice::GetShaderReflection(ShaderHandle handle) const {
    const VKShaderRecord* rec = GetShader(handle);
    return (rec && rec->program.reflection.valid) ? &rec->program.reflection : nullptr;
}

QueryHandle VKDevice::CreateTimestampQuery() {
    if (m_timestampQueryPool == VK_NULL_HANDLE || m_nextTimestampQuery >= kMaxTimestampQueries) {
        return {};
    }

    uint32_t slot = 0;
    if (!m_freeQueries.empty()) {
        slot = m_freeQueries.back();
        m_freeQueries.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_queries.size());
        m_queries.emplace_back();
    }

    VKQueryRecord& rec = m_queries[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.submittedTimeline = 0;
    if (rec.queryIndex == UINT32_MAX) {
        rec.queryIndex = m_nextTimestampQuery++;
    }
    return QueryHandle{ slot, rec.generation };
}

void VKDevice::DestroyTimestampQuery(QueryHandle handle) {
    if (!handle.IsValid() || handle.index >= m_queries.size()) return;
    VKQueryRecord& rec = m_queries[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    rec.alive = false;
    m_freeQueries.push_back(handle.index);
}

bool VKDevice::TryGetTimestampResult(QueryHandle handle, uint64_t& outNanoseconds) {
    VKQueryRecord* rec = GetQueryMutable(handle);
    if (!rec || m_timestampQueryPool == VK_NULL_HANDLE || rec->submittedTimeline == 0) {
        return false;
    }

    uint64_t completedTimeline = 0;
    if (vkGetSemaphoreCounterValue(m_device, m_timelineSemaphore, &completedTimeline) != VK_SUCCESS) {
        return false;
    }
    if (completedTimeline < rec->submittedTimeline) {
        return false;
    }

    uint64_t rawTimestamp = 0;
    const VkResult res = vkGetQueryPoolResults(
        m_device,
        m_timestampQueryPool,
        rec->queryIndex,
        1,
        sizeof(uint64_t),
        &rawTimestamp,
        sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT
    );
    if (res != VK_SUCCESS) return false;

    // Host-reset immediately now that the submitting command buffer has finished on the GPU,
    // preventing subsequent frames from reading stale available results before GPU reset runs.
    vkResetQueryPool(m_device, m_timestampQueryPool, rec->queryIndex, 1);
    rec->submittedTimeline = 0;

    if (std::abs(m_timestampPeriodNs - 1.0) < 1e-6) {
        outNanoseconds = rawTimestamp;
    } else {
        if (!m_hasTimestampOrigin) {
            m_timestampOrigin = (rawTimestamp > (1ULL << 40)) ? (rawTimestamp - (1ULL << 40)) : 0ULL;
            m_hasTimestampOrigin = true;
        }
        const uint64_t deltaTicks = (rawTimestamp >= m_timestampOrigin) ? (rawTimestamp - m_timestampOrigin) : 0ULL;
        outNanoseconds = static_cast<uint64_t>(static_cast<double>(deltaTicks) * m_timestampPeriodNs);
    }
    return true;
}

const VKBufferRecord* VKDevice::GetBuffer(BufferHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_buffers.size()) return nullptr;
    const VKBufferRecord& rec = m_buffers[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

VKBufferRecord* VKDevice::GetBufferMutable(BufferHandle handle) {
    if (!handle.IsValid() || handle.index >= m_buffers.size()) return nullptr;
    VKBufferRecord& rec = m_buffers[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const VKTextureRecord* VKDevice::GetTexture(TextureHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return nullptr;
    const VKTextureRecord& rec = m_textures[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

VKTextureRecord* VKDevice::GetTextureMutable(TextureHandle handle) {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return nullptr;
    VKTextureRecord& rec = m_textures[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const VKTextureViewRecord* VKDevice::GetTextureView(TextureViewHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_textureViews.size()) return nullptr;
    const VKTextureViewRecord& rec = m_textureViews[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const VKSamplerRecord* VKDevice::GetSampler(SamplerHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_samplers.size()) return nullptr;
    const VKSamplerRecord& rec = m_samplers[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const VKShaderRecord* VKDevice::GetShader(ShaderHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_shaders.size()) return nullptr;
    const VKShaderRecord& rec = m_shaders[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const VKQueryRecord* VKDevice::GetQuery(QueryHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_queries.size()) return nullptr;
    const VKQueryRecord& rec = m_queries[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

VKQueryRecord* VKDevice::GetQueryMutable(QueryHandle handle) {
    if (!handle.IsValid() || handle.index >= m_queries.size()) return nullptr;
    VKQueryRecord& rec = m_queries[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

VkImageView VKDevice::GetOrCreateAttachmentView(VKTextureRecord& tex, uint32_t mipLevel, uint32_t layerOrSlice, bool layered) {
    if (!layered && mipLevel == 0 && tex.desc.type == TextureType::Tex2D) {
        return tex.defaultView;
    }

    const uint64_t cacheKey = (static_cast<uint64_t>(mipLevel) << 32) | (static_cast<uint64_t>(layerOrSlice) << 1) | (layered ? 1ULL : 0ULL);
    auto it = tex.attachmentViewCache.find(cacheKey);
    if (it != tex.attachmentViewCache.end()) {
        return it->second;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = tex.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = tex.vkFormat;
    viewInfo.subresourceRange.aspectMask = GetImageAspect(tex.desc.format);
    viewInfo.subresourceRange.baseMipLevel = mipLevel;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = layered ? layerOrSlice : 0;
    viewInfo.subresourceRange.layerCount = 1;

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
        return tex.defaultView;
    }
    tex.attachmentViewCache.emplace(cacheKey, view);
    return view;
}

} // namespace rhi::vk
