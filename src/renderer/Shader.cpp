#include "renderer/Shader.h"

#include <utility>

#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

Shader::Shader(const char* vertexShaderPath, const char* fragmentShaderPath, const std::vector<std::string>& defines) {
    if (!rhi::HasDevice()) return;

    rhi::ShaderProgramDesc desc{};
    desc.vertexShader.stage = rhi::ShaderStage::Vertex;
    desc.vertexShader.filePath = vertexShaderPath ? vertexShaderPath : "";
    desc.fragmentShader.stage = rhi::ShaderStage::Fragment;
    desc.fragmentShader.filePath = fragmentShaderPath ? fragmentShaderPath : "";
    desc.defines = defines;
    desc.linkStages = true;
    desc.debugName = fragmentShaderPath;
    m_handle = rhi::GetDevice().CreateShaderProgram(desc);
}

Shader::~Shader() {
    if (m_handle && rhi::HasDevice()) {
        rhi::GetDevice().DestroyShader(m_handle);
    }
    m_handle = {};
}

Shader::Shader(Shader&& other) noexcept
    : m_handle(other.m_handle) {
    other.m_handle = {};
}

Shader& Shader::operator=(Shader&& other) noexcept {
    if (this == &other) return *this;
    if (m_handle && rhi::HasDevice()) {
        rhi::GetDevice().DestroyShader(m_handle);
    }
    m_handle = other.m_handle;
    other.m_handle = {};
    return *this;
}

void Shader::use() const {
    if (!m_handle || !rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindShader(m_handle);
}

void Shader::setBool(const std::string& name, bool value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformBool(name.c_str(), value);
}

void Shader::setInt(const std::string& name, int value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformInt(name.c_str(), value);
}

void Shader::setFloat(const std::string& name, float value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformFloat(name.c_str(), value);
}

void Shader::setVec2(const std::string& name, const glm::vec2& value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformVec2(name.c_str(), value);
}

void Shader::setVec3(const std::string& name, const glm::vec3& value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformVec3(name.c_str(), value);
}

void Shader::setVec4(const std::string& name, const glm::vec4& value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformVec4(name.c_str(), value);
}

void Shader::setMat3(const std::string& name, const glm::mat3& value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformMat3(name.c_str(), value);
}

void Shader::setMat4(const std::string& name, const glm::mat4& value) const {
    if (!m_handle || !rhi::HasDevice()) return;
    auto& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.BindShader(m_handle);
    cmd.SetUniformMat4(name.c_str(), value);
}
