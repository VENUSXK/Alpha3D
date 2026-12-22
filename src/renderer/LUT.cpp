#include "renderer/LUT.h"

#include <algorithm>
#include <filesystem>
#include <utility>
#include <vector>

#include "core/Log.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "stb_image_write.h"

LUT::LUT(std::string name, int width, int height)
    : name(std::move(name)), width(width), height(height) {
}

LUT::~LUT() {
    if (m_texture && rhi::HasDevice()) {
        rhi::GetDevice().DestroyTexture(m_texture);
    }
    m_texture = {};
}

LUT::LUT(LUT&& other) noexcept
    : name(std::move(other.name)), m_texture(other.m_texture), width(other.width), height(other.height),
      m_cpuCache(std::move(other.m_cpuCache)) {
    other.m_texture = {};
}

LUT& LUT::operator=(LUT&& other) noexcept {
    if (this == &other) return *this;
    if (m_texture && rhi::HasDevice()) {
        rhi::GetDevice().DestroyTexture(m_texture);
    }

    name = std::move(other.name);
    m_texture = other.m_texture;
    width = other.width;
    height = other.height;
    m_cpuCache = std::move(other.m_cpuCache);
    other.m_texture = {};
    return *this;
}

void LUT::Allocate() {
    if (m_texture) return;

    rhi::TextureDesc desc{};
    desc.type = rhi::TextureType::Tex2D;
    desc.format = rhi::Format::RGB16F;
    desc.width = static_cast<uint32_t>(std::max(width, 1));
    desc.height = static_cast<uint32_t>(std::max(height, 1));
    desc.mipLevels = 1;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc;
    desc.defaultSampler.minFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.magFilter = rhi::FilterMode::Linear;
    desc.defaultSampler.addressU = rhi::AddressMode::ClampToEdge;
    desc.defaultSampler.addressV = rhi::AddressMode::ClampToEdge;
    desc.debugName = name.c_str();

    m_texture = rhi::GetDevice().CreateTexture(desc);
}

void LUT::Bind(unsigned int slot) const {
    if (!rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindTexture(slot, m_texture);
}

glm::vec3 LUT::ReadPixelRGB(int x, int y) const {
    if (!m_texture || !rhi::HasDevice()) return glm::vec3(1.0f);
    const int clampedX = std::clamp(x, 0, std::max(width - 1, 0));
    const int clampedY = std::clamp(y, 0, std::max(height - 1, 0));
    const std::size_t expectedFloats = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3;
    if (m_cpuCache.size() == expectedFloats && expectedFloats > 0) {
        const std::size_t idx = (static_cast<std::size_t>(clampedY) * static_cast<std::size_t>(width) + static_cast<std::size_t>(clampedX)) * 3;
        return glm::vec3(m_cpuCache[idx + 0], m_cpuCache[idx + 1], m_cpuCache[idx + 2]);
    }
    float rgb[3] = { 1.0f, 1.0f, 1.0f };
    rhi::GetDevice().ReadTextureData(
        m_texture,
        0,
        static_cast<uint32_t>(clampedX),
        static_cast<uint32_t>(clampedY),
        0,
        1, 1, 1,
        rhi::PixelDataFormat::RGB32_FLOAT,
        sizeof(rgb),
        rgb
    );
    return glm::vec3(rgb[0], rgb[1], rgb[2]);
}

bool LUT::Save(const std::string& path) const {
    if (!m_texture || !rhi::HasDevice()) return false;

    std::vector<float> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
    if (!rhi::GetDevice().ReadTextureData(
            m_texture,
            0,
            0, 0, 0,
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            1,
            rhi::PixelDataFormat::RGB32_FLOAT,
            pixels.size() * sizeof(float),
            pixels.data()
        )) {
        return false;
    }

    m_cpuCache = pixels;

    std::vector<unsigned char> image(pixels.size());
    for (int y = 0; y < height; ++y) {
        const int flippedY = height - 1 - y;
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 3; ++channel) {
                const std::size_t source = (static_cast<std::size_t>(y) * width + x) * 3 + channel;
                const std::size_t target = (static_cast<std::size_t>(flippedY) * width + x) * 3 + channel;
                image[target] = static_cast<unsigned char>(std::clamp(pixels[source], 0.0f, 1.0f) * 255.0f);
            }
        }
    }

    const std::filesystem::path outputPath(path);
    if (!outputPath.parent_path().empty()) std::filesystem::create_directories(outputPath.parent_path());
    if (!stbi_write_png(path.c_str(), width, height, 3, image.data(), width * 3)) {
        LOG_ERROR("Failed to save LUT: {}", path);
        return false;
    }

    LOG_INFO("LUT saved: {}", path);
    return true;
}
