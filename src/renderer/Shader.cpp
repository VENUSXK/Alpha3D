#include "renderer/Shader.h"

#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

Shader::Shader(const char* slangModuleRelPath, const char* debugLabel) {
    if (!rhi::HasDevice() || !slangModuleRelPath) return;
    m_handle = rhi::GetDevice().CreateShaderProgram(
        rhi::ShaderProgramDesc::FromSlang(slangModuleRelPath, debugLabel)
    );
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

void Shader::Bind() const {
    if (!m_handle || !rhi::HasDevice()) return;
    rhi::GetDevice().GetImmediateCommandList().BindShader(m_handle);
}

const rhi::ShaderReflection* Shader::GetReflection() const {
    if (!m_handle || !rhi::HasDevice()) return nullptr;
    return rhi::GetDevice().GetShaderReflection(m_handle);
}
