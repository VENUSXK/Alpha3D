#pragma once

#ifndef SHADER_H
#define SHADER_H

#include "rhi/RHITypes.h"

namespace rhi {
struct ShaderReflection;
}

// Lightweight RAII wrapper around rhi::ShaderHandle compiled via the Slang toolchain.
class Shader
{
public:
    Shader() = default;
    explicit Shader(const char* slangModuleRelPath, const char* debugLabel = nullptr);
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;

    void Bind() const;
    rhi::ShaderHandle GetHandle() const { return m_handle; }
    const rhi::ShaderReflection* GetReflection() const;

private:
    rhi::ShaderHandle m_handle{};
};

#endif
