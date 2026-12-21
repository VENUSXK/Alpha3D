#include "renderer/Capture.h"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <vector>

#include <stb_image_write.h>

#include "core/Log.h"
#include "renderer/Camera.h"
#include "renderer/PostProcess.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/Scene.h"
#include "utils/RenderProfiler.h"

Capture::~Capture() {
    if (m_outputTexture && rhi::HasDevice()) {
        rhi::GetDevice().DestroyTexture(m_outputTexture);
    }
    m_outputTexture = {};
}

bool Capture::EnsureTargets() {
    rhi::RHIDevice& device = rhi::GetDevice();
    const int maxTextureSize = static_cast<int>(device.GetCapabilities().maxTextureDimension2D);
    width = std::clamp(width, 1, maxTextureSize);
    height = std::clamp(height, 1, maxTextureSize);

    if (!hdrViewportInitialized) {
        hdrViewport.Init(static_cast<float>(width), static_cast<float>(height));
        hdrViewportInitialized = true;
    } else {
        hdrViewport.Resize(static_cast<float>(width), static_cast<float>(height));
    }

    if (m_outputTexture && allocatedWidth == width && allocatedHeight == height) {
        return true;
    }

    if (m_outputTexture) {
        device.DestroyTexture(m_outputTexture);
    }

    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGBA8_UNORM;
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);
    desc.mipLevels = 1;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    desc.debugName = "Capture_OutputRGBA8";
    m_outputTexture = device.CreateTexture(desc);

    if (!m_outputTexture) {
        status = "Capture output texture creation failed";
        LOG_ERROR("{}", status);
        return false;
    }

    allocatedWidth = width;
    allocatedHeight = height;
    return true;
}

bool Capture::SaveOutput() {
    std::filesystem::path directory = outputDirectory[0] ? std::filesystem::path(outputDirectory) : std::filesystem::path("captures");
    std::filesystem::path outputPath = directory / (fileName[0] ? fileName : "capture.png");
    if (outputPath.extension() != ".png") outputPath.replace_extension(".png");

    std::error_code error;
    std::filesystem::create_directories(outputPath.parent_path(), error);
    if (error) {
        status = "Failed to create capture directory: " + error.message();
        LOG_ERROR("{}", status);
        return false;
    }

    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    if (!rhi::GetDevice().ReadTextureData(
            m_outputTexture,
            0,
            0, 0, 0,
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            1,
            rhi::PixelDataFormat::RGBA8_UBYTE,
            pixels.size(),
            pixels.data()
        )) {
        status = "Failed to read back capture texture";
        LOG_ERROR("{}", status);
        return false;
    }

    const std::size_t rowSize = static_cast<std::size_t>(width) * 4;
    for (int y = 0; y < height / 2; ++y) {
        auto top = pixels.begin() + static_cast<std::size_t>(y) * rowSize;
        auto bottom = pixels.begin() + static_cast<std::size_t>(height - 1 - y) * rowSize;
        std::swap_ranges(top, top + rowSize, bottom);
    }

    if (!stbi_write_png(outputPath.string().c_str(), width, height, 4, pixels.data(), width * 4)) {
        status = "Failed to save capture: " + outputPath.string();
        LOG_ERROR("{}", status);
        return false;
    }

    status = "Saved: " + outputPath.string();
    LOG_INFO("{}", status);
    return true;
}

bool Capture::CaptureFrame(Scene& scene, Camera& camera, PostProcess& postProcess, RenderProfiler& profiler, int mainWidth, int mainHeight) {
    captureRequested = false;
    if (mainWidth <= 0 || mainHeight <= 0) {
        status = "Capture failed: invalid main viewport size";
        return false;
    }
    if (!EnsureTargets()) {
        return false;
    }

    camera.SetProjection(camera.GetFov(), static_cast<float>(width) / static_cast<float>(height));
    rhi::TextureHandle hdrForTonemap{};
    if (includeTAA && postProcess.enableTAA) {
        postProcess.ResetTAAHistory();
        const glm::mat4 unjitteredProjection = camera.GetProjection();
        const int framesToRun = std::max(taaFrames, 1);
        for (int f = 0; f < framesToRun; ++f) {
            glm::mat4 jitteredProjection = unjitteredProjection;
            const glm::vec2 jitterNDC = postProcess.GetTAAJitterNDC(width, height);
            jitteredProjection[2][0] += jitterNDC.x;
            jitteredProjection[2][1] += jitterNDC.y;
            camera.SetProjection(jitteredProjection);

            scene.Render(camera, profiler, hdrViewport);

            camera.SetProjection(unjitteredProjection);
            hdrForTonemap = postProcess.ResolveTAA(
                hdrViewport.GetColorTexture(),
                hdrViewport.GetDepthTexture(),
                unjitteredProjection,
                camera.GetView(),
                camera.GetPosition(),
                width,
                height
            );
        }
    } else {
        scene.Render(camera, profiler, hdrViewport);
        hdrForTonemap = hdrViewport.GetColorTexture();
    }

    rhi::RenderingAttachmentDesc colorAtt{};
    colorAtt.texture = m_outputTexture;
    colorAtt.loadOp = rhi::LoadOp::DontCare;
    colorAtt.storeOp = rhi::StoreOp::Store;

    rhi::RenderingInfo outputTarget{};
    outputTarget.renderArea = { 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
    outputTarget.colorAttachments = { colorAtt };

    postProcess.RenderToTarget(hdrForTonemap, outputTarget);
    const bool saved = SaveOutput();

    camera.SetProjection(camera.GetFov(), static_cast<float>(mainWidth) / static_cast<float>(mainHeight));
    return saved;
}
