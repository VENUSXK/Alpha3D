#pragma once

#ifndef SHADER_H
#define SHADER_H

#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "rhi/RHITypes.h"

class Shader
{
public:
    Shader(const char* vertexPath, const char* fragmentPath, const std::vector<std::string>& defines = {});
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;

    void use() const;
    rhi::ShaderHandle GetHandle() const { return m_handle; }

    // Transitional M1-M2 uniform helpers (routed through RHICommandList; replaced by UBO/PushConstants in M3 Slang)
    void setBool(const std::string& name, bool value) const;
    void setInt(const std::string& name, int value) const;
    void setFloat(const std::string& name, float value) const;
    void setVec2(const std::string& name, const glm::vec2& value) const;
    void setVec3(const std::string& name, const glm::vec3& value) const;
    void setVec4(const std::string& name, const glm::vec4& value) const;
    void setMat3(const std::string& name, const glm::mat3& value) const;
    void setMat4(const std::string& name, const glm::mat4& value) const;

private:
    rhi::ShaderHandle m_handle{};
};

#endif
