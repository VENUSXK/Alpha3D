#pragma once

#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "rhi/RHITypes.h"

class LUT {
public:
    LUT(std::string name, int width, int height);
    ~LUT();

    LUT(const LUT&) = delete;
    LUT& operator=(const LUT&) = delete;
    LUT(LUT&& other) noexcept;
    LUT& operator=(LUT&& other) noexcept;

    const std::string& GetName() const { return name; }
    rhi::TextureHandle GetTextureHandle() const { return m_texture; }
    bool IsValid() const { return m_texture.IsValid(); }
    int GetWidth() const { return width; }
    int GetHeight() const { return height; }

    void Allocate();
    void Bind(unsigned int slot = 0) const;
    glm::vec3 ReadPixelRGB(int x, int y) const;
    void InvalidateCpuCache() { m_cpuCache.clear(); }
    bool Save(const std::string& path) const;

private:
    std::string name;
    rhi::TextureHandle m_texture{};
    int width = 0;
    int height = 0;
    mutable std::vector<float> m_cpuCache;
};
