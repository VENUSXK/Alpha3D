#include "rendergraph/RenderGraphDebugPreview.h"

#include <algorithm>

#include "rendergraph/RenderGraph.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

namespace rg {

namespace {

bool IsDepthFormat(rhi::Format fmt) {
    return fmt == rhi::Format::D24_UNORM || fmt == rhi::Format::D32F;
}

bool IsHDRFloatFormat(rhi::Format fmt) {
    return fmt == rhi::Format::RG16F ||
           fmt == rhi::Format::RGB16F ||
           fmt == rhi::Format::RGBA16F ||
           fmt == rhi::Format::RGBA32F;
}

int FormatChannelCount(rhi::Format fmt) {
    switch (fmt) {
        case rhi::Format::D24_UNORM:
        case rhi::Format::D32F:
            return 1;
        case rhi::Format::RG16F:
            return 2;
        case rhi::Format::RGB8_UNORM:
        case rhi::Format::RGB16F:
            return 3;
        default:
            return 4;
    }
}

int TextureTypeToShaderSource(rhi::TextureType type) {
    switch (type) {
        case rhi::TextureType::Tex2D:        return 0;
        case rhi::TextureType::Tex2DArray:   return 1;
        case rhi::TextureType::Tex3D:        return 2;
        case rhi::TextureType::TexCube:      return 3;
        case rhi::TextureType::TexCubeArray: return 4;
    }
    return 0;
}

} // namespace

RenderGraphDebugPreview::~RenderGraphDebugPreview() {
    Shutdown();
}

void RenderGraphDebugPreview::Shutdown() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_previewShader)     device.DestroyShader(m_previewShader);
        if (m_rawLinearSampler)  device.DestroySampler(m_rawLinearSampler);
        if (m_rawNearestSampler) device.DestroySampler(m_rawNearestSampler);
        if (m_dummy2D)           device.DestroyTexture(m_dummy2D);
        if (m_dummy2DArray)      device.DestroyTexture(m_dummy2DArray);
        if (m_dummy3D)           device.DestroyTexture(m_dummy3D);
        if (m_dummyCube)         device.DestroyTexture(m_dummyCube);
        if (m_dummyCubeArray)    device.DestroyTexture(m_dummyCubeArray);
    }
    m_previewShader = {};
    m_rawLinearSampler = {};
    m_rawNearestSampler = {};
    m_dummy2D = {};
    m_dummy2DArray = {};
    m_dummy3D = {};
    m_dummyCube = {};
    m_dummyCubeArray = {};
}

void RenderGraphDebugPreview::EnsureResourcesInitialized() {
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!m_previewShader) {
        rhi::ShaderProgramDesc desc{};
        desc.vertexShader.stage = rhi::ShaderStage::Vertex;
        desc.vertexShader.filePath = "shaders/post_process/full_screen.vert";
        desc.fragmentShader.stage = rhi::ShaderStage::Fragment;
        desc.fragmentShader.filePath = "shaders/post_process/rg_debug_preview.frag";
        desc.linkStages = true;
        desc.debugName = "RenderGraph_DebugPreview";
        m_previewShader = device.CreateShaderProgram(desc);
    }

    if (!m_rawLinearSampler) {
        rhi::SamplerDesc s{};
        s.minFilter = rhi::FilterMode::Linear;
        s.magFilter = rhi::FilterMode::Linear;
        s.mipmapMode = rhi::MipmapMode::Linear;
        s.addressU = rhi::AddressMode::ClampToEdge;
        s.addressV = rhi::AddressMode::ClampToEdge;
        s.addressW = rhi::AddressMode::ClampToEdge;
        s.compareEnable = false;
        s.debugName = "RGPreview_RawLinearSampler";
        m_rawLinearSampler = device.CreateSampler(s);
    }

    if (!m_rawNearestSampler) {
        rhi::SamplerDesc s{};
        s.minFilter = rhi::FilterMode::Nearest;
        s.magFilter = rhi::FilterMode::Nearest;
        s.mipmapMode = rhi::MipmapMode::None;
        s.addressU = rhi::AddressMode::ClampToEdge;
        s.addressV = rhi::AddressMode::ClampToEdge;
        s.addressW = rhi::AddressMode::ClampToEdge;
        s.compareEnable = false;
        s.debugName = "RGPreview_RawNearestSampler";
        m_rawNearestSampler = device.CreateSampler(s);
    }

    auto makeDummy = [&](rhi::TextureType type, uint32_t layers, const char* name) {
        rhi::TextureDesc d{};
        d.type = type;
        d.format = rhi::Format::RGBA8_UNORM;
        d.width = 1;
        d.height = 1;
        d.depthOrLayers = layers;
        d.mipLevels = 1;
        d.usage = rhi::TextureUsage::Sampled;
        d.debugName = name;
        return device.CreateTexture(d);
    };

    if (!m_dummy2D)        m_dummy2D        = makeDummy(rhi::TextureType::Tex2D, 1, "RGPreview_Dummy2D");
    if (!m_dummy2DArray)   m_dummy2DArray   = makeDummy(rhi::TextureType::Tex2DArray, 1, "RGPreview_Dummy2DArray");
    if (!m_dummy3D)        m_dummy3D        = makeDummy(rhi::TextureType::Tex3D, 1, "RGPreview_Dummy3D");
    if (!m_dummyCube)      m_dummyCube      = makeDummy(rhi::TextureType::TexCube, 6, "RGPreview_DummyCube");
    if (!m_dummyCubeArray) m_dummyCubeArray = makeDummy(rhi::TextureType::TexCubeArray, 6, "RGPreview_DummyCubeArray");
}

void RenderGraphDebugPreview::AddPass(
    RenderGraph& graph,
    const RGDebugPreviewState& state,
    uint32_t swapchainWidth,
    uint32_t swapchainHeight
) {
    if (state.selectedTextureName.empty() || swapchainWidth == 0 || swapchainHeight == 0) {
        return;
    }

    const RGTextureHandle targetTex = graph.FindTexture(state.selectedTextureName);
    const RGTextureDesc* targetDescPtr = graph.GetTextureDesc(targetTex);
    if (!targetTex.IsValid() || !targetDescPtr) {
        return;
    }

    EnsureResourcesInitialized();

    const RGTextureDesc targetDesc = *targetDescPtr;
    const RGDebugPreviewState capturedState = state;
    const int sourceType = TextureTypeToShaderSource(targetDesc.type);
    const bool isDepth = IsDepthFormat(targetDesc.format);
    const bool applyHDRTonemap = capturedState.tonemapHDR && IsHDRFloatFormat(targetDesc.format);
    const int channelCount = FormatChannelCount(targetDesc.format);

    const uint32_t totalSlices = (targetDesc.type == rhi::TextureType::TexCubeArray)
        ? std::max(targetDesc.depthOrLayers / 6u, 1u)
        : std::max(targetDesc.depthOrLayers, 1u);
    const int clampedSlice = std::clamp(capturedState.layerOrSlice, 0, static_cast<int>(totalSlices) - 1);
    const int clampedFace = std::clamp(capturedState.cubeFace, 0, 5);
    const int maxMip = static_cast<int>(std::max(targetDesc.mipLevels, 1u)) - 1;
    const float clampedMip = static_cast<float>(std::clamp(capturedState.mipLevel, 0, maxMip));

    graph.AddPass(
        "RenderGraph/DebugPreview",
        [&](RenderGraphBuilder& builder) {
            builder.Read(targetTex);
            builder.SetSwapchainTarget(
                swapchainWidth,
                swapchainHeight,
                capturedState.fullscreen ? rhi::LoadOp::Clear : rhi::LoadOp::Load,
                { 0.0f, 0.0f, 0.0f, 1.0f },
                false
            );
        },
        [=](const RenderGraphContext& ctx) {
            rhi::RHICommandList& cmd = ctx.GetCommandList();
            const rhi::TextureHandle texRhi = ctx.GetTexture(targetTex);
            if (!texRhi.IsValid()) return;

            float vpX = 0.0f;
            float vpY = 0.0f;
            float vpW = static_cast<float>(swapchainWidth);
            float vpH = static_cast<float>(swapchainHeight);

            if (!capturedState.fullscreen) {
                const float scale = std::clamp(capturedState.pipScale, 0.15f, 0.85f);
                const float texAspect = static_cast<float>(std::max(targetDesc.width, 1u)) /
                                        static_cast<float>(std::max(targetDesc.height, 1u));
                vpW = std::floor(static_cast<float>(swapchainWidth) * scale);
                vpH = std::floor(vpW / std::clamp(texAspect, 0.25f, 4.0f));
                const float maxH = std::floor(static_cast<float>(swapchainHeight) * 0.65f);
                if (vpH > maxH) {
                    vpH = maxH;
                    vpW = std::floor(vpH * std::clamp(texAspect, 0.25f, 4.0f));
                }
                const float margin = 16.0f;
                vpX = std::max(static_cast<float>(swapchainWidth) - vpW - margin, 0.0f);
                vpY = margin;
                cmd.SetViewport({ vpX, vpY, std::max(vpW, 1.0f), std::max(vpH, 1.0f) });
            }

            cmd.SetDepthState({ false, false, rhi::CompareOp::Less, false });
            cmd.SetBlendState({ false });
            cmd.SetRasterState({ rhi::CullMode::None, rhi::FrontFace::CounterClockwise, false, 0.0f, 0.0f });
            cmd.SetColorWriteMask({ true, true, true, true });
            cmd.SetScissor(false);
            cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
            cmd.BindVertexBuffer(0, {});

            cmd.BindShader(m_previewShader);
            cmd.SetUniformInt("uTex2D", 0);
            cmd.SetUniformInt("uTex2DArray", 1);
            cmd.SetUniformInt("uTex3D", 2);
            cmd.SetUniformInt("uTexCube", 3);
            cmd.SetUniformInt("uTexCubeArray", 4);

            cmd.SetUniformInt("uSourceType", sourceType);
            cmd.SetUniformInt("uLayerOrSlice", clampedSlice);
            cmd.SetUniformInt("uDepthOrLayers", static_cast<int>(totalSlices));
            cmd.SetUniformInt("uCubeFace", clampedFace);
            cmd.SetUniformFloat("uMipLevel", clampedMip);
            cmd.SetUniformInt("uChannelMode", capturedState.channelMode);
            cmd.SetUniformInt("uChannelCount", channelCount);
            cmd.SetUniformBool("uIsDepth", isDepth);
            cmd.SetUniformBool("uRemapDepth", capturedState.remapDepth);
            cmd.SetUniformFloat("uDepthPower", capturedState.depthPower);
            cmd.SetUniformBool("uTonemapHDR", applyHDRTonemap);
            cmd.SetUniformFloat("uExposure", capturedState.exposure);
            cmd.SetUniformBool("uDrawBorder", !capturedState.fullscreen);
            cmd.SetUniformVec2("uViewportSize", glm::vec2(vpW, vpH));

            cmd.BindTexture(0, m_dummy2D, m_rawNearestSampler);
            cmd.BindTexture(1, m_dummy2DArray, m_rawNearestSampler);
            cmd.BindTexture(2, m_dummy3D, m_rawNearestSampler);
            cmd.BindTexture(3, m_dummyCube, m_rawNearestSampler);
            cmd.BindTexture(4, m_dummyCubeArray, m_rawNearestSampler);

            const rhi::SamplerHandle activeSampler = isDepth ? m_rawNearestSampler : m_rawLinearSampler;
            cmd.BindTexture(static_cast<uint32_t>(sourceType), texRhi, activeSampler);
            cmd.Draw(3);

            // Unbind raw sampler override so textures retain their default sampler in subsequent frames
            cmd.BindTexture(static_cast<uint32_t>(sourceType), m_dummy2D);
            if (!capturedState.fullscreen) {
                cmd.SetViewport({ 0.0f, 0.0f, static_cast<float>(swapchainWidth), static_cast<float>(swapchainHeight) });
            }
        }
    );
}

} // namespace rg
