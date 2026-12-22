#include "VKCommandList.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "core/Log.h"
#include "VKConversions.h"
#include "VKDevice.h"

namespace rhi::vk {

namespace {

void EmitImageBarrier2(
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

VKCommandList::VKCommandList(VKDevice& device)
    : m_device(device) {
}

void VKCommandList::ResetCommandBufferState() {
    m_currentShader = {};
    m_viewportValid = false;
    m_scissorEnabled = false;
    m_scissorRect = {};
    m_activeRenderArea = {};
    m_inRenderingScope = false;
    m_renderingToSwapchain = false;
    m_heapsBound = false;
    m_depthState = {};
    m_blendState = {};
    m_rasterState = {};
    m_colorMask = {};
    m_topology = PrimitiveTopology::TriangleList;
    m_vertexLayout = {};
    m_vertexInputDirty = true;

    const uint32_t fallbackIdx = m_device.GetFallbackCombinedDescIndex();
    for (auto& slot : m_boundTextures) {
        slot = { {}, {}, fallbackIdx };
    }
    for (auto& slot : m_boundUbos) {
        slot = { {}, 0 };
    }
    m_userPushBytes.fill(0);
}

void VKCommandList::ApplyDefaultDynamicStates() {
    if (!m_recording) return;
    const auto& ext = m_device.Ext();

    // Core 1.3 dynamic states required by VK_EXT_shader_object
    vkCmdSetRasterizerDiscardEnable(m_cmd, VK_FALSE);
    vkCmdSetPrimitiveTopology(m_cmd, ToVKTopology(m_topology));
    vkCmdSetPrimitiveRestartEnable(m_cmd, VK_FALSE);
    vkCmdSetCullMode(m_cmd, ToVKCullMode(m_rasterState.cullMode));
    vkCmdSetFrontFace(m_cmd, ToVKFrontFace(m_rasterState.frontFace));
    vkCmdSetDepthTestEnable(m_cmd, m_depthState.testEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthWriteEnable(m_cmd, m_depthState.writeEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthCompareOp(m_cmd, ToVKCompareOp(m_depthState.compareOp));
    vkCmdSetDepthBoundsTestEnable(m_cmd, VK_FALSE);
    vkCmdSetStencilTestEnable(m_cmd, VK_FALSE);
    vkCmdSetDepthBiasEnable(m_cmd, m_rasterState.polygonOffsetEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthBias(m_cmd, m_rasterState.polygonOffsetUnits, 0.0f, m_rasterState.polygonOffsetFactor);

    // VK_EXT_extended_dynamic_state3 states required by VK_EXT_shader_object
    if (ext.cmdSetPolygonMode) ext.cmdSetPolygonMode(m_cmd, VK_POLYGON_MODE_FILL);
    if (ext.cmdSetRasterizationSamples) ext.cmdSetRasterizationSamples(m_cmd, VK_SAMPLE_COUNT_1_BIT);
    if (ext.cmdSetSampleMask) {
        const VkSampleMask sampleMask = 0x1u;
        ext.cmdSetSampleMask(m_cmd, VK_SAMPLE_COUNT_1_BIT, &sampleMask);
    }
    if (ext.cmdSetAlphaToCoverageEnable) ext.cmdSetAlphaToCoverageEnable(m_cmd, VK_FALSE);
    if (ext.cmdSetAlphaToOneEnable && m_device.SupportsAlphaToOne()) ext.cmdSetAlphaToOneEnable(m_cmd, VK_FALSE);
    if (ext.cmdSetLogicOpEnable && m_device.SupportsLogicOp()) ext.cmdSetLogicOpEnable(m_cmd, VK_FALSE);
    if (ext.cmdSetDepthClampEnable && m_device.SupportsDepthClamp()) {
        ext.cmdSetDepthClampEnable(m_cmd, m_depthState.depthClampEnable ? VK_TRUE : VK_FALSE);
    }

    if (ext.cmdSetColorBlendEnable) {
        const VkBool32 blendEnable = m_blendState.enable ? VK_TRUE : VK_FALSE;
        ext.cmdSetColorBlendEnable(m_cmd, 0, 1, &blendEnable);
    }
    if (ext.cmdSetColorBlendEquation) {
        VkColorBlendEquationEXT eq{};
        eq.srcColorBlendFactor = ToVKBlendFactor(m_blendState.srcColor);
        eq.dstColorBlendFactor = ToVKBlendFactor(m_blendState.dstColor);
        eq.colorBlendOp = VK_BLEND_OP_ADD;
        eq.srcAlphaBlendFactor = ToVKBlendFactor(m_blendState.srcAlpha);
        eq.dstAlphaBlendFactor = ToVKBlendFactor(m_blendState.dstAlpha);
        eq.alphaBlendOp = VK_BLEND_OP_ADD;
        ext.cmdSetColorBlendEquation(m_cmd, 0, 1, &eq);
    }
    if (ext.cmdSetColorWriteMask) {
        VkColorComponentFlags mask = 0;
        if (m_colorMask.r) mask |= VK_COLOR_COMPONENT_R_BIT;
        if (m_colorMask.g) mask |= VK_COLOR_COMPONENT_G_BIT;
        if (m_colorMask.b) mask |= VK_COLOR_COMPONENT_B_BIT;
        if (m_colorMask.a) mask |= VK_COLOR_COMPONENT_A_BIT;
        ext.cmdSetColorWriteMask(m_cmd, 0, 1, &mask);
    }

    // Bind Resource Heap + Sampler Heap once at the start of the command buffer (SIGGRAPH 2026 slide 84)
    m_device.GetDescriptorHeap().BindHeaps(m_cmd);
    m_heapsBound = true;
}

void VKCommandList::Begin() {
    if (m_device.IsInFrame() && !m_device.HasActiveSwapchainFrame()) {
        m_recording = false;
        m_cmd = VK_NULL_HANDLE;
        return;
    }

    m_cmd = m_device.GetActiveCommandBuffer();
    if (!m_device.IsInFrame()) {
        vkResetCommandBuffer(m_cmd, 0);
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(m_cmd, &beginInfo) != VK_SUCCESS) {
        LOG_ERROR("[Vulkan] vkBeginCommandBuffer failed");
        m_recording = false;
        return;
    }

    m_recording = true;
    ResetCommandBufferState();
    ApplyDefaultDynamicStates();
}

void VKCommandList::End() {
    if (!m_recording) return;

    if (m_inRenderingScope) {
        EndRendering();
    }

    // Transition swapchain image to VK_IMAGE_LAYOUT_PRESENT_SRC_KHR before QueueSubmit2/Present
    if (m_device.IsInFrame() && m_device.HasActiveSwapchainFrame()) {
        VkImage scImg = m_device.GetCurrentSwapchainImage();
        VkImageLayout& scLayout = m_device.GetCurrentSwapchainLayout();
        if (scImg != VK_NULL_HANDLE && scLayout != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
            EmitImageBarrier2(
                m_cmd,
                scImg,
                VK_IMAGE_ASPECT_COLOR_BIT,
                scLayout,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                VK_ACCESS_2_NONE
            );
            scLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        }
    }

    vkEndCommandBuffer(m_cmd);
    m_recording = false;
}

void VKCommandList::BeginRendering(const RenderingInfo& info) {
    if (!m_recording) return;
    if (m_inRenderingScope) {
        LOG_ERROR("[Vulkan] BeginRendering called while a rendering scope is already active");
        EndRendering();
    }

    std::vector<VkRenderingAttachmentInfo> vkColorAtts;
    VkRenderingAttachmentInfo vkDepthAtt{};
    bool hasDepth = false;

    uint32_t areaW = info.renderArea.width;
    uint32_t areaH = info.renderArea.height;
    m_renderingToSwapchain = info.targetSwapchain;

    if (info.targetSwapchain) {
        if (!m_device.HasActiveSwapchainFrame()) return;

        const VkExtent2D ext = m_device.GetSwapchainExtent();
        areaW = ext.width;
        areaH = ext.height;

        VkImage scImg = m_device.GetCurrentSwapchainImage();
        VkImageLayout& scLayout = m_device.GetCurrentSwapchainLayout();
        if (scLayout != VK_IMAGE_LAYOUT_GENERAL) {
            EmitImageBarrier2(
                m_cmd,
                scImg,
                VK_IMAGE_ASPECT_COLOR_BIT,
                scLayout,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
            );
            scLayout = VK_IMAGE_LAYOUT_GENERAL;
        }

        VkRenderingAttachmentInfo colorAtt{};
        colorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtt.imageView = m_device.GetCurrentSwapchainImageView();
        colorAtt.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        if (!info.colorAttachments.empty()) {
            const auto& src = info.colorAttachments[0];
            colorAtt.loadOp = ToVKLoadOp(src.loadOp);
            colorAtt.storeOp = ToVKStoreOp(src.storeOp);
            colorAtt.clearValue.color.float32[0] = src.clearColor.r;
            colorAtt.clearValue.color.float32[1] = src.clearColor.g;
            colorAtt.clearValue.color.float32[2] = src.clearColor.b;
            colorAtt.clearValue.color.float32[3] = src.clearColor.a;
        } else {
            colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        vkColorAtts.push_back(colorAtt);

        if (info.hasDepthAttachment && m_device.GetSwapchainDepthImageView() != VK_NULL_HANDLE) {
            VkImageLayout& dLayout = m_device.GetSwapchainDepthLayout();
            if (dLayout != VK_IMAGE_LAYOUT_GENERAL) {
                EmitImageBarrier2(
                    m_cmd,
                    m_device.GetSwapchainDepthImage(),
                    VK_IMAGE_ASPECT_DEPTH_BIT,
                    dLayout,
                    VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                );
                dLayout = VK_IMAGE_LAYOUT_GENERAL;
            }
            vkDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            vkDepthAtt.imageView = m_device.GetSwapchainDepthImageView();
            vkDepthAtt.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            vkDepthAtt.loadOp = ToVKLoadOp(info.depthAttachment.loadOp);
            vkDepthAtt.storeOp = ToVKStoreOp(info.depthAttachment.storeOp);
            vkDepthAtt.clearValue.depthStencil.depth = info.depthAttachment.clearDepth;
            vkDepthAtt.clearValue.depthStencil.stencil = 0;
            hasDepth = true;
        }
    } else {
        for (const auto& att : info.colorAttachments) {
            VkImageView view = VK_NULL_HANDLE;
            if (att.view.IsValid()) {
                if (const VKTextureViewRecord* vr = m_device.GetTextureView(att.view)) {
                    view = vr->view;
                }
            } else if (att.texture.IsValid()) {
                if (VKTextureRecord* tr = m_device.GetTextureMutable(att.texture)) {
                    view = m_device.GetOrCreateAttachmentView(*tr, att.mipLevel, att.layerOrSlice, att.bindLayer);
                    if (areaW == 0) areaW = std::max(tr->desc.width >> att.mipLevel, 1u);
                    if (areaH == 0) areaH = std::max(tr->desc.height >> att.mipLevel, 1u);
                }
            }
            if (view == VK_NULL_HANDLE) continue;

            VkRenderingAttachmentInfo vkAtt{};
            vkAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            vkAtt.imageView = view;
            vkAtt.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            vkAtt.loadOp = ToVKLoadOp(att.loadOp);
            vkAtt.storeOp = ToVKStoreOp(att.storeOp);
            vkAtt.clearValue.color.float32[0] = att.clearColor.r;
            vkAtt.clearValue.color.float32[1] = att.clearColor.g;
            vkAtt.clearValue.color.float32[2] = att.clearColor.b;
            vkAtt.clearValue.color.float32[3] = att.clearColor.a;
            vkColorAtts.push_back(vkAtt);
        }

        if (info.hasDepthAttachment) {
            VkImageView depthView = VK_NULL_HANDLE;
            if (info.depthAttachment.view.IsValid()) {
                if (const VKTextureViewRecord* vr = m_device.GetTextureView(info.depthAttachment.view)) {
                    depthView = vr->view;
                }
            } else if (info.depthAttachment.texture.IsValid()) {
                if (VKTextureRecord* tr = m_device.GetTextureMutable(info.depthAttachment.texture)) {
                    depthView = m_device.GetOrCreateAttachmentView(*tr, info.depthAttachment.mipLevel, info.depthAttachment.layerOrSlice, info.depthAttachment.bindLayer);
                    if (areaW == 0) areaW = std::max(tr->desc.width >> info.depthAttachment.mipLevel, 1u);
                    if (areaH == 0) areaH = std::max(tr->desc.height >> info.depthAttachment.mipLevel, 1u);
                }
            }
            if (depthView != VK_NULL_HANDLE) {
                vkDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                vkDepthAtt.imageView = depthView;
                vkDepthAtt.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                vkDepthAtt.loadOp = ToVKLoadOp(info.depthAttachment.loadOp);
                vkDepthAtt.storeOp = ToVKStoreOp(info.depthAttachment.storeOp);
                vkDepthAtt.clearValue.depthStencil.depth = info.depthAttachment.clearDepth;
                vkDepthAtt.clearValue.depthStencil.stencil = 0;
                hasDepth = true;
            }
        }
    }

    m_activeRenderArea = {
        info.targetSwapchain ? 0 : info.renderArea.x,
        info.targetSwapchain ? 0 : info.renderArea.y,
        std::max(areaW, 1u),
        std::max(areaH, 1u)
    };

    VkRenderingInfo vkInfo{};
    vkInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    vkInfo.renderArea.offset = { m_activeRenderArea.x, m_activeRenderArea.y };
    vkInfo.renderArea.extent = { m_activeRenderArea.width, m_activeRenderArea.height };
    vkInfo.layerCount = 1;
    vkInfo.colorAttachmentCount = static_cast<uint32_t>(vkColorAtts.size());
    vkInfo.pColorAttachments = vkColorAtts.empty() ? nullptr : vkColorAtts.data();
    vkInfo.pDepthAttachment = hasDepth ? &vkDepthAtt : nullptr;

    vkCmdBeginRendering(m_cmd, &vkInfo);
    m_inRenderingScope = true;

    SetViewport(ViewportState{
        static_cast<float>(m_activeRenderArea.x),
        static_cast<float>(m_activeRenderArea.y),
        static_cast<float>(m_activeRenderArea.width),
        static_cast<float>(m_activeRenderArea.height),
        0.0f,
        1.0f
    });
    SetRasterState(m_rasterState);
    SetScissor(false);
}

void VKCommandList::EndRendering() {
    if (!m_recording || !m_inRenderingScope) return;
    vkCmdEndRendering(m_cmd);
    m_inRenderingScope = false;
}

void VKCommandList::ClearAttachments(bool clearColor, const ClearColorValue& color, bool clearDepth, float depth) {
    if (!m_recording || !m_inRenderingScope) return;
    VkClearAttachment atts[2]{};
    uint32_t count = 0;
    if (clearColor) {
        atts[count].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        atts[count].colorAttachment = 0;
        atts[count].clearValue.color.float32[0] = color.r;
        atts[count].clearValue.color.float32[1] = color.g;
        atts[count].clearValue.color.float32[2] = color.b;
        atts[count].clearValue.color.float32[3] = color.a;
        ++count;
    }
    if (clearDepth) {
        atts[count].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        atts[count].clearValue.depthStencil.depth = depth;
        atts[count].clearValue.depthStencil.stencil = 0;
        ++count;
    }
    if (count == 0) return;

    VkClearRect rect{};
    rect.rect.offset = { m_activeRenderArea.x, m_activeRenderArea.y };
    rect.rect.extent = { m_activeRenderArea.width, m_activeRenderArea.height };
    rect.baseArrayLayer = 0;
    rect.layerCount = 1;
    vkCmdClearAttachments(m_cmd, count, atts, 1, &rect);
}

void VKCommandList::BindShader(ShaderHandle shader) {
    if (!m_recording) return;
    if (m_currentShader == shader) return;

    const VKShaderRecord* rec = m_device.GetShader(shader);
    if (!rec || !m_device.Ext().cmdBindShaders) return;

    // Bind all 5 graphics stages explicitly (VK_EXT_shader_object requires unused stages set to VK_NULL_HANDLE)
    const VkShaderStageFlagBits stages[5] = {
        VK_SHADER_STAGE_VERTEX_BIT,
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
        VK_SHADER_STAGE_GEOMETRY_BIT,
        VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    const VkShaderEXT shaders[5] = {
        rec->program.vertexShader,
        VK_NULL_HANDLE,
        VK_NULL_HANDLE,
        VK_NULL_HANDLE,
        rec->program.fragmentShader,
    };
    m_device.Ext().cmdBindShaders(m_cmd, 5, stages, shaders);
    m_currentShader = shader;
}

void VKCommandList::SetViewport(const ViewportState& viewport) {
    m_viewport = viewport;
    m_viewportValid = true;
    if (!m_recording) return;

    VkViewport vp{};
    vp.x = viewport.x;
    vp.width = std::max(viewport.width, 1.0f);
    if (m_renderingToSwapchain) {
        // Negative viewport height on Swapchain maps OpenGL NDC Y-up (+1) to top of window (row 0).
        const float targetH = (m_activeRenderArea.height > 0)
            ? static_cast<float>(m_activeRenderArea.height)
            : (viewport.y + viewport.height);
        vp.y = targetH - viewport.y;
        vp.height = -std::max(viewport.height, 1.0f);
    } else {
        // Positive viewport height on offscreen targets maps NDC y=-1 (screenUV.y=0) to row 0,
        // matching Vulkan texture sampling (uv.y=0 -> row 0) and OpenGL LUT/offscreen round-trips!
        vp.y = viewport.y;
        vp.height = std::max(viewport.height, 1.0f);
    }
    vp.minDepth = viewport.minDepth;
    vp.maxDepth = viewport.maxDepth;
    vkCmdSetViewportWithCount(m_cmd, 1, &vp);
}

ViewportState VKCommandList::GetViewport() const {
    if (m_viewportValid) return m_viewport;
    const VkExtent2D ext = m_device.GetSwapchainExtent();
    return ViewportState{ 0.0f, 0.0f, static_cast<float>(ext.width), static_cast<float>(ext.height), 0.0f, 1.0f };
}

void VKCommandList::SetScissor(bool enable, const Rect2D& rect) {
    m_scissorEnabled = enable;
    m_scissorRect = rect;
    if (!m_recording) return;

    VkRect2D sc{};
    if (enable) {
        sc.offset = { std::max(rect.x, 0), std::max(rect.y, 0) };
        sc.extent = { std::max(rect.width, 1u), std::max(rect.height, 1u) };
    } else {
        sc.offset = { std::max(m_activeRenderArea.x, 0), std::max(m_activeRenderArea.y, 0) };
        sc.extent = { std::max(m_activeRenderArea.width, 1u), std::max(m_activeRenderArea.height, 1u) };
    }
    vkCmdSetScissorWithCount(m_cmd, 1, &sc);
}

void VKCommandList::SetDepthState(const DepthState& state) {
    m_depthState = state;
    if (!m_recording) return;
    vkCmdSetDepthTestEnable(m_cmd, state.testEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthWriteEnable(m_cmd, state.writeEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthCompareOp(m_cmd, ToVKCompareOp(state.compareOp));
    if (m_device.Ext().cmdSetDepthClampEnable && m_device.SupportsDepthClamp()) {
        m_device.Ext().cmdSetDepthClampEnable(m_cmd, state.depthClampEnable ? VK_TRUE : VK_FALSE);
    }
}

void VKCommandList::SetBlendState(const BlendState& state) {
    m_blendState = state;
    if (!m_recording) return;
    if (m_device.Ext().cmdSetColorBlendEnable) {
        const VkBool32 en = state.enable ? VK_TRUE : VK_FALSE;
        m_device.Ext().cmdSetColorBlendEnable(m_cmd, 0, 1, &en);
    }
    if (m_device.Ext().cmdSetColorBlendEquation) {
        VkColorBlendEquationEXT eq{};
        eq.srcColorBlendFactor = ToVKBlendFactor(state.srcColor);
        eq.dstColorBlendFactor = ToVKBlendFactor(state.dstColor);
        eq.colorBlendOp = VK_BLEND_OP_ADD;
        eq.srcAlphaBlendFactor = ToVKBlendFactor(state.srcAlpha);
        eq.dstAlphaBlendFactor = ToVKBlendFactor(state.dstAlpha);
        eq.alphaBlendOp = VK_BLEND_OP_ADD;
        m_device.Ext().cmdSetColorBlendEquation(m_cmd, 0, 1, &eq);
    }
}

void VKCommandList::SetRasterState(const RasterState& state) {
    m_rasterState = state;
    if (!m_recording) return;
    vkCmdSetCullMode(m_cmd, ToVKCullMode(state.cullMode));
    VkFrontFace vkFront = ToVKFrontFace(state.frontFace);
    if (!m_renderingToSwapchain) {
        vkFront = (vkFront == VK_FRONT_FACE_COUNTER_CLOCKWISE)
            ? VK_FRONT_FACE_CLOCKWISE
            : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    }
    vkCmdSetFrontFace(m_cmd, vkFront);
    vkCmdSetDepthBiasEnable(m_cmd, state.polygonOffsetEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthBias(m_cmd, state.polygonOffsetUnits, 0.0f, state.polygonOffsetFactor);
}

void VKCommandList::SetColorWriteMask(const ColorWriteMask& mask) {
    m_colorMask = mask;
    if (!m_recording || !m_device.Ext().cmdSetColorWriteMask) return;
    VkColorComponentFlags flags = 0;
    if (mask.r) flags |= VK_COLOR_COMPONENT_R_BIT;
    if (mask.g) flags |= VK_COLOR_COMPONENT_G_BIT;
    if (mask.b) flags |= VK_COLOR_COMPONENT_B_BIT;
    if (mask.a) flags |= VK_COLOR_COMPONENT_A_BIT;
    m_device.Ext().cmdSetColorWriteMask(m_cmd, 0, 1, &flags);
}

void VKCommandList::SetPrimitiveTopology(PrimitiveTopology topology) {
    m_topology = topology;
    if (!m_recording) return;
    vkCmdSetPrimitiveTopology(m_cmd, ToVKTopology(topology));
}

void VKCommandList::SetVertexInput(const VertexInputDesc& layout) {
    m_vertexLayout = layout;
    m_vertexInputDirty = true;
}

void VKCommandList::BindVertexBuffer(uint32_t binding, BufferHandle buffer, std::size_t offset) {
    if (!m_recording) return;
    if (!buffer.IsValid()) {
        // Fullscreen triangle / vertex-less draw: clear vertex input layout
        if (!m_vertexLayout.bindings.empty() || !m_vertexLayout.attributes.empty()) {
            m_vertexLayout.bindings.clear();
            m_vertexLayout.attributes.clear();
            m_vertexInputDirty = true;
        }
        return;
    }
    const VKBufferRecord* rec = m_device.GetBuffer(buffer);
    if (!rec) return;
    const VkDeviceSize vkOffset = static_cast<VkDeviceSize>(offset);
    vkCmdBindVertexBuffers2(m_cmd, binding, 1, &rec->buffer, &vkOffset, nullptr, nullptr);
}

void VKCommandList::BindIndexBuffer(BufferHandle buffer, std::size_t offset, IndexType indexType) {
    if (!m_recording) return;
    const VKBufferRecord* rec = m_device.GetBuffer(buffer);
    if (!rec) return;
    vkCmdBindIndexBuffer2(m_cmd, rec->buffer, static_cast<VkDeviceSize>(offset), VK_WHOLE_SIZE, ToVKIndexType(indexType));
}

void VKCommandList::BindTexture(uint32_t slot, TextureHandle texture, SamplerHandle sampler) {
    if (slot >= kMaxTextureSlots) return;
    const VKTextureRecord* texRec = m_device.GetTexture(texture);
    if (!texRec || texRec->defaultCombinedDescIndex == UINT32_MAX) {
        m_boundTextures[slot] = { {}, {}, m_device.GetFallbackCombinedDescIndex() };
        return;
    }

    uint32_t combinedIdx = texRec->defaultCombinedDescIndex;
    if (sampler.IsValid()) {
        if (const VKSamplerRecord* sampRec = m_device.GetSampler(sampler)) {
            combinedIdx = m_device.GetDescriptorHeap().GetOrCreateOverrideCombinedSlot(
                texture.Pack(),
                sampler.Pack(),
                texRec->defaultViewInfo,
                sampRec->samplerInfo
            );
        }
    }
    m_boundTextures[slot] = { texture, sampler, combinedIdx };
}

void VKCommandList::BindTextureView(uint32_t slot, TextureViewHandle view, SamplerHandle /*sampler*/) {
    if (slot >= kMaxTextureSlots) return;
    const VKTextureViewRecord* viewRec = m_device.GetTextureView(view);
    if (!viewRec || viewRec->combinedDescIndex == UINT32_MAX) {
        m_boundTextures[slot] = { {}, {}, m_device.GetFallbackCombinedDescIndex() };
        return;
    }
    m_boundTextures[slot] = { viewRec->desc.texture, {}, viewRec->combinedDescIndex };
}

void VKCommandList::UnbindTexture(uint32_t slot) {
    if (slot >= kMaxTextureSlots) return;
    m_boundTextures[slot] = { {}, {}, m_device.GetFallbackCombinedDescIndex() };
}

void VKCommandList::BindUniformBuffer(uint32_t slot, BufferHandle buffer, std::size_t /*offset*/, std::size_t /*size*/) {
    if (slot >= kMaxUboSlots) return;
    const VKBufferRecord* rec = m_device.GetBuffer(buffer);
    if (!rec || rec->currentDescIndex == UINT32_MAX) {
        m_boundUbos[slot] = { {}, 0 };
        return;
    }
    m_boundUbos[slot] = { buffer, rec->currentDescIndex };
}

void VKCommandList::PushConstants(ShaderStage /*stages*/, const void* data, std::size_t size, std::size_t offset) {
    if (!data || size == 0 || offset + size > kMaxPushDataBytes) return;
    std::memcpy(m_userPushBytes.data() + offset, data, size);
}

void VKCommandList::FlushDrawStateAndPushData() {
    if (!m_heapsBound) {
        m_device.GetDescriptorHeap().BindHeaps(m_cmd);
        m_heapsBound = true;
    }

    if (m_vertexInputDirty && m_device.Ext().cmdSetVertexInput) {
        std::vector<VkVertexInputBindingDescription2EXT> bindings;
        bindings.reserve(m_vertexLayout.bindings.size());
        for (const auto& b : m_vertexLayout.bindings) {
            VkVertexInputBindingDescription2EXT vb{};
            vb.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT;
            vb.binding = b.binding;
            vb.stride = b.stride;
            vb.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            vb.divisor = 1;
            bindings.push_back(vb);
        }

        std::vector<VkVertexInputAttributeDescription2EXT> attrs;
        attrs.reserve(m_vertexLayout.attributes.size());
        for (const auto& a : m_vertexLayout.attributes) {
            VkVertexInputAttributeDescription2EXT va{};
            va.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT;
            va.location = a.location;
            va.binding = a.binding;
            va.format = ToVKVertexFormat(a.format);
            va.offset = a.offset;
            attrs.push_back(va);
        }

        m_device.Ext().cmdSetVertexInput(
            m_cmd,
            static_cast<uint32_t>(bindings.size()),
            bindings.empty() ? nullptr : bindings.data(),
            static_cast<uint32_t>(attrs.size()),
            attrs.empty() ? nullptr : attrs.data()
        );
        m_vertexInputDirty = false;
    }

    const VKShaderRecord* shaderRec = m_device.GetShader(m_currentShader);
    if (!shaderRec || !m_device.Ext().cmdPushData) return;

    const VKShaderProgramObject& prog = shaderRec->program;
    if (prog.totalPushDataSize == 0) return;

    std::array<uint8_t, kMaxPushDataBytes> pushPayload{};
    if (prog.userPushConstantSize > 0) {
        const std::size_t copyBytes = std::min<std::size_t>(prog.userPushConstantSize, kMaxPushDataBytes);
        std::memcpy(pushPayload.data(), m_userPushBytes.data(), copyBytes);
    }

    for (const VKShaderPushBinding& pb : prog.pushBindings) {
        uint32_t heapIndex = 0;
        if (pb.kind == VKShaderPushBinding::Kind::UniformBuffer) {
            if (pb.binding < kMaxUboSlots) heapIndex = m_boundUbos[pb.binding].bufferDescIndex;
        } else {
            if (pb.binding < kMaxTextureSlots) heapIndex = m_boundTextures[pb.binding].combinedDescIndex;
        }
        if (pb.pushOffset + sizeof(uint32_t) <= kMaxPushDataBytes) {
            std::memcpy(pushPayload.data() + pb.pushOffset, &heapIndex, sizeof(uint32_t));
        }
    }

    VkPushDataInfoEXT pushInfo{};
    pushInfo.sType = VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT;
    pushInfo.offset = 0;
    pushInfo.data.address = pushPayload.data();
    pushInfo.data.size = prog.totalPushDataSize;
    m_device.Ext().cmdPushData(m_cmd, &pushInfo);
}

void VKCommandList::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    if (!m_recording || !m_inRenderingScope) return;
    FlushDrawStateAndPushData();
    vkCmdDraw(m_cmd, vertexCount, instanceCount, firstVertex, firstInstance);
}

void VKCommandList::DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
    if (!m_recording || !m_inRenderingScope) return;
    FlushDrawStateAndPushData();
    vkCmdDrawIndexed(m_cmd, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void VKCommandList::GenerateMipmaps(TextureHandle texture) {
    if (m_recording && !m_inRenderingScope) {
        if (VKTextureRecord* rec = m_device.GetTextureMutable(texture)) {
            m_device.RecordMipmapGeneration(m_cmd, *rec);
            return;
        }
    }
    m_device.GenerateMipmaps(texture);
}

void VKCommandList::Barrier(const TextureBarrierDesc& barrier) {
    if (!m_recording || !barrier.texture.IsValid()) return;
    VKTextureRecord* tex = m_device.GetTextureMutable(barrier.texture);
    if (!tex) return;

    const VkImageLayout oldLayout = (barrier.oldLayout == TextureLayout::Undefined)
        ? tex->currentLayout
        : ToVKImageLayout(barrier.oldLayout);
    const VkImageLayout newLayout = ToVKImageLayout(barrier.newLayout);

    EmitImageBarrier2(
        m_cmd,
        tex->image,
        GetImageAspect(tex->desc.format),
        oldLayout,
        newLayout,
        ToVKPipelineStage2(barrier.srcStage),
        ToVKAccessFlags2(barrier.srcAccess),
        ToVKPipelineStage2(barrier.dstStage),
        ToVKAccessFlags2(barrier.dstAccess)
    );
    tex->currentLayout = newLayout;
}

void VKCommandList::WriteTimestamp(QueryHandle query) {
    if (!m_recording || m_device.GetTimestampQueryPool() == VK_NULL_HANDLE) return;
    VKQueryRecord* rec = m_device.GetQueryMutable(query);
    if (!rec) return;
    vkCmdWriteTimestamp2(m_cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_device.GetTimestampQueryPool(), rec->queryIndex);
    rec->submittedTimeline = m_device.GetNextSubmitTimelineValue();
}

void VKCommandList::BeginDebugLabel(const char* label) {
    if (!m_recording || !label || *label == '\0' || !m_device.Ext().cmdBeginDebugLabel) return;
    VkDebugUtilsLabelEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    info.pLabelName = label;
    info.color[0] = 0.25f;
    info.color[1] = 0.65f;
    info.color[2] = 0.95f;
    info.color[3] = 1.0f;
    m_device.Ext().cmdBeginDebugLabel(m_cmd, &info);
}

void VKCommandList::EndDebugLabel() {
    if (!m_recording || !m_device.Ext().cmdEndDebugLabel) return;
    m_device.Ext().cmdEndDebugLabel(m_cmd);
}

void VKCommandList::DrawImGuiToSwapchain() {
    if (!m_recording || !m_device.IsInFrame() || !m_device.HasActiveSwapchainFrame()) return;
    const auto& cb = m_device.GetImGuiRenderCallback();
    if (!cb) return;

    if (m_inRenderingScope) {
        EndRendering();
    }

    VkImage scImg = m_device.GetCurrentSwapchainImage();
    VkImageLayout& scLayout = m_device.GetCurrentSwapchainLayout();
    const bool alreadyRendered = (scLayout == VK_IMAGE_LAYOUT_GENERAL);

    if (!alreadyRendered) {
        EmitImageBarrier2(
            m_cmd,
            scImg,
            VK_IMAGE_ASPECT_COLOR_BIT,
            scLayout,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
        );
        scLayout = VK_IMAGE_LAYOUT_GENERAL;
    } else {
        EmitImageBarrier2(
            m_cmd,
            scImg,
            VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
        );
    }

    const VkExtent2D ext = m_device.GetSwapchainExtent();

    VkRenderingAttachmentInfo colorAtt{};
    colorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAtt.imageView = m_device.GetCurrentSwapchainImageView();
    colorAtt.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    colorAtt.loadOp = alreadyRendered ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAtt.clearValue.color = { { 0.08f, 0.10f, 0.14f, 1.0f } };

    VkRenderingInfo renderInfo{};
    renderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderInfo.renderArea.offset = { 0, 0 };
    renderInfo.renderArea.extent = ext;
    renderInfo.layerCount = 1;
    renderInfo.colorAttachmentCount = 1;
    renderInfo.pColorAttachments = &colorAtt;

    BeginDebugLabel("Editor/ImGui");
    vkCmdBeginRendering(m_cmd, &renderInfo);
    cb(m_cmd);
    vkCmdEndRendering(m_cmd);
    EndDebugLabel();

    // ImGui's internal VkPipeline can overwrite dynamic state & descriptor bindings; invalidate our tracker
    m_currentShader = {};
    m_heapsBound = false;
    m_vertexInputDirty = true;
}

} // namespace rhi::vk
