#include "GLDevice.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

#include <GLFW/glfw3.h>

#include "core/Log.h"
#include "GLCommandList.h"
#include "GLConversions.h"

namespace rhi::gl {

namespace {

inline void HashCombine(std::size_t& seed, std::size_t v) noexcept {
    seed ^= v + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

void APIENTRY GLDebugCallback(
    GLenum /*source*/,
    GLenum type,
    GLuint id,
    GLenum severity,
    GLsizei /*length*/,
    const GLchar* message,
    const void* /*userParam*/
) {
    // Ignore driver info/notification chatter (e.g., NVIDIA buffer memory placement hints 131185)
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || severity == GL_DEBUG_SEVERITY_LOW) {
        return;
    }
    if (severity == GL_DEBUG_SEVERITY_HIGH || type == GL_DEBUG_TYPE_ERROR) {
        LOG_ERROR("[GL Debug Error 0x{:X}] {}", id, message ? message : "");
    } else {
        LOG_WARN("[GL Debug Warn 0x{:X}] {}", id, message ? message : "");
    }
}

void SetGLObjectLabel(GLenum identifier, GLuint name, const char* label) {
    if (label && *label != '\0' && name != 0 && glObjectLabel != nullptr) {
        glObjectLabel(identifier, name, -1, label);
    }
}

std::string PreprocessGLSLFile(
    const std::filesystem::path& filePath,
    const std::vector<std::string>& defines,
    std::unordered_set<std::string>& includedFiles,
    bool isRoot
) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        LOG_ERROR("RHI Shader reading failed: {}", filePath.string());
        return "";
    }

    std::ostringstream output;
    std::string line;
    bool definesInjected = !isRoot || defines.empty();

    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        const std::size_t firstNonSpace = line.find_first_not_of(" \t");
        if (firstNonSpace != std::string::npos && line.compare(firstNonSpace, 8, "#include") == 0) {
            const std::size_t firstQuote = line.find('"', firstNonSpace + 8);
            const std::size_t secondQuote = firstQuote != std::string::npos ? line.find('"', firstQuote + 1) : std::string::npos;
            if (firstQuote != std::string::npos && secondQuote != std::string::npos && secondQuote > firstQuote + 1) {
                const std::string includeRel = line.substr(firstQuote + 1, secondQuote - firstQuote - 1);
                std::filesystem::path resolved = (filePath.parent_path() / includeRel).lexically_normal();
                if (!std::filesystem::exists(resolved)) {
                    resolved = (std::filesystem::path("shaders") / includeRel).lexically_normal();
                }
                const std::string key = resolved.generic_string();
                if (includedFiles.insert(key).second) {
                    output << PreprocessGLSLFile(resolved, defines, includedFiles, false) << '\n';
                }
                continue;
            }
        }

        output << line << '\n';

        if (!definesInjected && firstNonSpace != std::string::npos && line.compare(firstNonSpace, 8, "#version") == 0) {
            for (const std::string& symbol : defines) {
                output << "#define " << symbol << '\n';
            }
            definesInjected = true;
        }
    }

    return output.str();
}

GLuint CompileGLSLStage(const std::string& source, const std::string& debugPath, GLenum stage) {
    GLuint shaderId = glCreateShader(stage);
    const char* srcPtr = source.c_str();
    glShaderSource(shaderId, 1, &srcPtr, nullptr);
    glCompileShader(shaderId);

    GLint success = GL_FALSE;
    glGetShaderiv(shaderId, GL_COMPILE_STATUS, &success);
    if (!success) {
        char infoLog[2048] = {};
        glGetShaderInfoLog(shaderId, sizeof(infoLog), nullptr, infoLog);
        LOG_ERROR("RHI Shader compile failed ({}): {}", debugPath, infoLog);
    }
    return shaderId;
}

} // namespace

std::size_t FBOCacheKeyHasher::operator()(const FBOCacheKey& k) const noexcept {
    std::size_t h = 0;
    HashCombine(h, std::hash<bool>{}(k.hasColor0));
    if (k.hasColor0) {
        HashCombine(h, std::hash<uint64_t>{}(k.color0.texturePack));
        HashCombine(h, std::hash<uint32_t>{}(k.color0.mipLevel));
        HashCombine(h, std::hash<uint32_t>{}(k.color0.layer));
        HashCombine(h, std::hash<bool>{}(k.color0.layered));
    }
    HashCombine(h, std::hash<bool>{}(k.hasDepth));
    if (k.hasDepth) {
        HashCombine(h, std::hash<uint64_t>{}(k.depth.texturePack));
        HashCombine(h, std::hash<uint32_t>{}(k.depth.mipLevel));
        HashCombine(h, std::hash<uint32_t>{}(k.depth.layer));
        HashCombine(h, std::hash<bool>{}(k.depth.layered));
    }
    return h;
}

std::size_t VAOCacheKeyHasher::operator()(const VAOCacheKey& k) const noexcept {
    std::size_t h = 0;
    HashCombine(h, std::hash<uint64_t>{}(k.vboPack));
    HashCombine(h, std::hash<std::size_t>{}(k.vboOffset));
    HashCombine(h, std::hash<uint64_t>{}(k.eboPack));
    HashCombine(h, std::hash<uint32_t>{}(k.stride));
    HashCombine(h, std::hash<uint64_t>{}(k.attributesHash));
    return h;
}

GLDevice::GLDevice(bool enableValidation) {
    // Reserve index 0 as invalid sentinel in all generational pools
    m_buffers.emplace_back();
    m_textures.emplace_back();
    m_textureViews.emplace_back();
    m_samplers.emplace_back();
    m_shaders.emplace_back();
    m_queries.emplace_back();

    m_caps.backend = BackendType::OpenGL;
    GLint maxTex2D = 4096, maxTex3D = 512, maxLayers = 256;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex2D);
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &maxTex3D);
    glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxLayers);
    m_caps.maxTextureDimension2D = static_cast<uint32_t>(std::max(maxTex2D, 1));
    m_caps.maxTextureDimension3D = static_cast<uint32_t>(std::max(maxTex3D, 1));
    m_caps.maxTextureArrayLayers = static_cast<uint32_t>(std::max(maxLayers, 1));

    // Seamless cubemap filtering is always on in Vulkan; enable globally in GL 4.6
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    if (enableValidation && glDebugMessageCallback != nullptr) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(GLDebugCallback, nullptr);
    }

    glCreateVertexArrays(1, &m_emptyVao);
    SetGLObjectLabel(GL_VERTEX_ARRAY, m_emptyVao, "RHI_GlobalEmptyVAO");

    m_commandList = std::make_unique<GLCommandList>(*this);
}

GLDevice::~GLDevice() {
    for (auto& [key, fbo] : m_fboCache) {
        if (fbo) glDeleteFramebuffers(1, &fbo);
    }
    m_fboCache.clear();

    for (auto& [key, vao] : m_vaoCache) {
        if (vao) glDeleteVertexArrays(1, &vao);
    }
    m_vaoCache.clear();

    if (m_emptyVao) {
        glDeleteVertexArrays(1, &m_emptyVao);
        m_emptyVao = 0;
    }

    for (auto& q : m_queries) {
        if (q.alive && q.id) glDeleteQueries(1, &q.id);
    }
    for (auto& s : m_shaders) {
        if (s.alive && s.programId) glDeleteProgram(s.programId);
    }
    for (auto& samp : m_samplers) {
        if (samp.alive && samp.id) glDeleteSamplers(1, &samp.id);
    }
    for (auto& tex : m_textures) {
        if (tex.alive && !tex.external && tex.id) glDeleteTextures(1, &tex.id);
    }
    for (auto& buf : m_buffers) {
        if (buf.alive && buf.id) glDeleteBuffers(1, &buf.id);
    }
}

void GLDevice::BeginFrame() {}

void GLDevice::EndFrame() {
    m_frameIndex = (m_frameIndex + 1) % kMaxFramesInFlight;
}

RHICommandList& GLDevice::GetImmediateCommandList() {
    return *m_commandList;
}

void GLDevice::Submit(RHICommandList& /*cmd*/) {
    // Immediate execution in OpenGL 4.6 backend
}

BufferHandle GLDevice::CreateBuffer(const BufferDesc& desc) {
    if (desc.size == 0) return {};

    GLuint id = 0;
    glCreateBuffers(1, &id);

    GLbitfield storageFlags = 0;
    if (desc.memoryUsage != MemoryUsage::DeviceLocal || HasFlag(desc.usage, BufferUsage::TransferDst) || HasFlag(desc.usage, BufferUsage::Uniform)) {
        storageFlags |= GL_DYNAMIC_STORAGE_BIT;
    } else {
        // Allow UpdateBuffer (e.g., Terrain Mesh::FlattenArea) safely without reallocating
        storageFlags |= GL_DYNAMIC_STORAGE_BIT;
    }
    glNamedBufferStorage(id, static_cast<GLsizeiptr>(desc.size), desc.initialData, storageFlags);
    SetGLObjectLabel(GL_BUFFER, id, desc.debugName);

    uint32_t slot = 0;
    if (!m_freeBuffers.empty()) {
        slot = m_freeBuffers.back();
        m_freeBuffers.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_buffers.size());
        m_buffers.emplace_back();
    }

    GLBufferRecord& rec = m_buffers[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.id = id;
    rec.desc = desc;
    return BufferHandle{ slot, rec.generation };
}

void GLDevice::DestroyBuffer(BufferHandle handle) {
    if (!handle.IsValid() || handle.index >= m_buffers.size()) return;
    GLBufferRecord& rec = m_buffers[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    EvictVAOsForBuffer(handle.Pack());
    if (rec.id) glDeleteBuffers(1, &rec.id);
    rec.id = 0;
    rec.alive = false;
    m_freeBuffers.push_back(handle.index);
}

void GLDevice::UpdateBuffer(BufferHandle handle, std::size_t offset, std::size_t size, const void* data) {
    const GLBufferRecord* rec = GetBuffer(handle);
    if (!rec || !data || size == 0) return;
    glNamedBufferSubData(rec->id, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), data);
}

void GLDevice::ApplyTextureSamplerParams(GLuint texId, const SamplerDesc& sampler, uint32_t mipLevels) {
    const MipmapMode effectiveMip = (mipLevels > 1) ? sampler.mipmapMode : MipmapMode::None;
    glTextureParameteri(texId, GL_TEXTURE_MIN_FILTER, ToGLMinFilter(sampler.minFilter, effectiveMip));
    glTextureParameteri(texId, GL_TEXTURE_MAG_FILTER, ToGLMagFilter(sampler.magFilter));
    glTextureParameteri(texId, GL_TEXTURE_WRAP_S, ToGLWrap(sampler.addressU));
    glTextureParameteri(texId, GL_TEXTURE_WRAP_T, ToGLWrap(sampler.addressV));
    glTextureParameteri(texId, GL_TEXTURE_WRAP_R, ToGLWrap(sampler.addressW));
    glTextureParameteri(texId, GL_TEXTURE_BASE_LEVEL, 0);
    glTextureParameteri(texId, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mipLevels > 0 ? mipLevels - 1 : 0));
    if (sampler.compareEnable) {
        glTextureParameteri(texId, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTextureParameteri(texId, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(ToGLCompareOp(sampler.compareOp)));
    } else {
        glTextureParameteri(texId, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    }
}

TextureHandle GLDevice::CreateTexture(const TextureDesc& desc) {
    TextureDesc resolvedDesc = desc;
    resolvedDesc.width = std::max(resolvedDesc.width, 1u);
    resolvedDesc.height = std::max(resolvedDesc.height, 1u);
    resolvedDesc.depthOrLayers = std::max(resolvedDesc.depthOrLayers, 1u);
    if (resolvedDesc.mipLevels == 0) {
        const uint32_t mipDepth = (resolvedDesc.type == TextureType::Tex3D) ? resolvedDesc.depthOrLayers : 1u;
        resolvedDesc.mipLevels = CalculateFullMipLevels(resolvedDesc.width, resolvedDesc.height, mipDepth);
    }

    const GLenum target = ToGLTextureTarget(resolvedDesc.type);
    const GLenum internalFormat = ToGLInternalFormat(resolvedDesc.format);

    GLuint id = 0;
    glCreateTextures(target, 1, &id);

    switch (resolvedDesc.type) {
        case TextureType::Tex2D:
        case TextureType::TexCube:
            glTextureStorage2D(
                id,
                static_cast<GLsizei>(resolvedDesc.mipLevels),
                internalFormat,
                static_cast<GLsizei>(resolvedDesc.width),
                static_cast<GLsizei>(resolvedDesc.height)
            );
            break;
        case TextureType::Tex2DArray:
        case TextureType::Tex3D:
        case TextureType::TexCubeArray:
            glTextureStorage3D(
                id,
                static_cast<GLsizei>(resolvedDesc.mipLevels),
                internalFormat,
                static_cast<GLsizei>(resolvedDesc.width),
                static_cast<GLsizei>(resolvedDesc.height),
                static_cast<GLsizei>(resolvedDesc.depthOrLayers)
            );
            break;
    }

    ApplyTextureSamplerParams(id, resolvedDesc.defaultSampler, resolvedDesc.mipLevels);
    SetGLObjectLabel(GL_TEXTURE, id, resolvedDesc.debugName);

    uint32_t slot = 0;
    if (!m_freeTextures.empty()) {
        slot = m_freeTextures.back();
        m_freeTextures.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_textures.size());
        m_textures.emplace_back();
    }

    GLTextureRecord& rec = m_textures[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.external = false;
    rec.id = id;
    rec.target = target;
    rec.desc = resolvedDesc;
    return TextureHandle{ slot, rec.generation };
}

void GLDevice::DestroyTexture(TextureHandle handle) {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return;
    GLTextureRecord& rec = m_textures[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;

    EvictFBOsForTexture(handle.Pack());

    if (rec.external) {
        // Keep external wrappers cached unless explicitly cleared
        return;
    }

    if (rec.id) glDeleteTextures(1, &rec.id);
    rec.id = 0;
    rec.alive = false;
    m_freeTextures.push_back(handle.index);
}

void GLDevice::UploadTextureData(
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
    const GLTextureRecord* rec = GetTexture(handle);
    if (!rec || !pixels) return;

    GLenum glFormat = GL_RGBA;
    GLenum glType = GL_UNSIGNED_BYTE;
    int alignment = 4;
    ToGLPixelFormatAndType(dataFormat, glFormat, glType, alignment);

    GLint prevUnpackAlign = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
    if (prevUnpackAlign != alignment) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    }

    if (rec->desc.type == TextureType::Tex2D) {
        glTextureSubImage2D(
            rec->id,
            static_cast<GLint>(mipLevel),
            static_cast<GLint>(x),
            static_cast<GLint>(y),
            static_cast<GLsizei>(width),
            static_cast<GLsizei>(height),
            glFormat,
            glType,
            pixels
        );
    } else {
        glTextureSubImage3D(
            rec->id,
            static_cast<GLint>(mipLevel),
            static_cast<GLint>(x),
            static_cast<GLint>(y),
            static_cast<GLint>(z),
            static_cast<GLsizei>(width),
            static_cast<GLsizei>(height),
            static_cast<GLsizei>(depth),
            glFormat,
            glType,
            pixels
        );
    }

    if (prevUnpackAlign != alignment) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
    }
}

bool GLDevice::ReadTextureData(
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
    const GLTextureRecord* rec = GetTexture(handle);
    if (!rec || !outPixels || outByteSize == 0) return false;

    GLenum glFormat = GL_RGBA;
    GLenum glType = GL_UNSIGNED_BYTE;
    int alignment = 4;
    ToGLPixelFormatAndType(dataFormat, glFormat, glType, alignment);

    GLint prevPackAlign = 4;
    glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glGetTextureSubImage(
        rec->id,
        static_cast<GLint>(mipLevel),
        static_cast<GLint>(x),
        static_cast<GLint>(y),
        static_cast<GLint>(z),
        static_cast<GLsizei>(width),
        static_cast<GLsizei>(height),
        static_cast<GLsizei>(depth),
        glFormat,
        glType,
        static_cast<GLsizei>(outByteSize),
        outPixels
    );

    glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
    return true;
}

void GLDevice::GenerateMipmaps(TextureHandle handle) {
    const GLTextureRecord* rec = GetTexture(handle);
    if (!rec) return;
    glGenerateTextureMipmap(rec->id);
}

void GLDevice::UpdateTextureSampler(TextureHandle handle, const SamplerDesc& samplerDesc) {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return;
    GLTextureRecord& rec = m_textures[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    rec.desc.defaultSampler = samplerDesc;
    ApplyTextureSamplerParams(rec.id, samplerDesc, rec.desc.mipLevels);
}

TextureViewHandle GLDevice::CreateTextureView(const TextureViewDesc& desc) {
    if (!GetTexture(desc.texture)) return {};

    uint32_t slot = 0;
    if (!m_freeTextureViews.empty()) {
        slot = m_freeTextureViews.back();
        m_freeTextureViews.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_textureViews.size());
        m_textureViews.emplace_back();
    }

    GLTextureViewRecord& rec = m_textureViews[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.desc = desc;
    return TextureViewHandle{ slot, rec.generation };
}

void GLDevice::DestroyTextureView(TextureViewHandle handle) {
    if (!handle.IsValid() || handle.index >= m_textureViews.size()) return;
    GLTextureViewRecord& rec = m_textureViews[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    rec.alive = false;
    m_freeTextureViews.push_back(handle.index);
}

SamplerHandle GLDevice::CreateSampler(const SamplerDesc& desc) {
    GLuint id = 0;
    glCreateSamplers(1, &id);
    glSamplerParameteri(id, GL_TEXTURE_MIN_FILTER, ToGLMinFilter(desc.minFilter, desc.mipmapMode));
    glSamplerParameteri(id, GL_TEXTURE_MAG_FILTER, ToGLMagFilter(desc.magFilter));
    glSamplerParameteri(id, GL_TEXTURE_WRAP_S, ToGLWrap(desc.addressU));
    glSamplerParameteri(id, GL_TEXTURE_WRAP_T, ToGLWrap(desc.addressV));
    glSamplerParameteri(id, GL_TEXTURE_WRAP_R, ToGLWrap(desc.addressW));
    if (desc.compareEnable) {
        glSamplerParameteri(id, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glSamplerParameteri(id, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(ToGLCompareOp(desc.compareOp)));
    } else {
        glSamplerParameteri(id, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    }
    SetGLObjectLabel(GL_SAMPLER, id, desc.debugName);

    uint32_t slot = 0;
    if (!m_freeSamplers.empty()) {
        slot = m_freeSamplers.back();
        m_freeSamplers.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_samplers.size());
        m_samplers.emplace_back();
    }

    GLSamplerRecord& rec = m_samplers[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.id = id;
    rec.desc = desc;
    return SamplerHandle{ slot, rec.generation };
}

void GLDevice::DestroySampler(SamplerHandle handle) {
    if (!handle.IsValid() || handle.index >= m_samplers.size()) return;
    GLSamplerRecord& rec = m_samplers[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    if (rec.id) glDeleteSamplers(1, &rec.id);
    rec.id = 0;
    rec.alive = false;
    m_freeSamplers.push_back(handle.index);
}

ShaderHandle GLDevice::CreateShaderProgram(const ShaderProgramDesc& desc) {
    std::unordered_set<std::string> vsIncludes;
    const std::filesystem::path vsRoot = std::filesystem::path(desc.vertexShader.filePath).lexically_normal();
    vsIncludes.insert(vsRoot.generic_string());
    const std::string vsSource = PreprocessGLSLFile(vsRoot, desc.defines, vsIncludes, true);

    std::unordered_set<std::string> fsIncludes;
    const std::filesystem::path fsRoot = std::filesystem::path(desc.fragmentShader.filePath).lexically_normal();
    fsIncludes.insert(fsRoot.generic_string());
    const std::string fsSource = PreprocessGLSLFile(fsRoot, desc.defines, fsIncludes, true);

    const GLuint vsId = CompileGLSLStage(vsSource, desc.vertexShader.filePath, GL_VERTEX_SHADER);
    const GLuint fsId = CompileGLSLStage(fsSource, desc.fragmentShader.filePath, GL_FRAGMENT_SHADER);

    const GLuint programId = glCreateProgram();
    glAttachShader(programId, vsId);
    glAttachShader(programId, fsId);
    glLinkProgram(programId);

    GLint success = GL_FALSE;
    glGetProgramiv(programId, GL_LINK_STATUS, &success);
    if (!success) {
        char infoLog[2048] = {};
        glGetProgramInfoLog(programId, sizeof(infoLog), nullptr, infoLog);
        LOG_ERROR("RHI Shader link failed ({} + {}): {}", desc.vertexShader.filePath, desc.fragmentShader.filePath, infoLog);
    }
    glDeleteShader(vsId);
    glDeleteShader(fsId);

    SetGLObjectLabel(GL_PROGRAM, programId, desc.debugName);

    uint32_t slot = 0;
    if (!m_freeShaders.empty()) {
        slot = m_freeShaders.back();
        m_freeShaders.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_shaders.size());
        m_shaders.emplace_back();
    }

    GLShaderRecord& rec = m_shaders[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.programId = programId;
    rec.uniformLocations.clear();
    return ShaderHandle{ slot, rec.generation };
}

void GLDevice::DestroyShader(ShaderHandle handle) {
    if (!handle.IsValid() || handle.index >= m_shaders.size()) return;
    GLShaderRecord& rec = m_shaders[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    if (rec.programId) glDeleteProgram(rec.programId);
    rec.programId = 0;
    rec.uniformLocations.clear();
    rec.alive = false;
    m_freeShaders.push_back(handle.index);
}

QueryHandle GLDevice::CreateTimestampQuery() {
    GLuint id = 0;
    glCreateQueries(GL_TIMESTAMP, 1, &id);

    uint32_t slot = 0;
    if (!m_freeQueries.empty()) {
        slot = m_freeQueries.back();
        m_freeQueries.pop_back();
    } else {
        slot = static_cast<uint32_t>(m_queries.size());
        m_queries.emplace_back();
    }

    GLQueryRecord& rec = m_queries[slot];
    rec.generation = std::max(rec.generation + 1, 1u);
    rec.alive = true;
    rec.id = id;
    return QueryHandle{ slot, rec.generation };
}

void GLDevice::DestroyTimestampQuery(QueryHandle handle) {
    if (!handle.IsValid() || handle.index >= m_queries.size()) return;
    GLQueryRecord& rec = m_queries[handle.index];
    if (!rec.alive || rec.generation != handle.generation) return;
    if (rec.id) glDeleteQueries(1, &rec.id);
    rec.id = 0;
    rec.alive = false;
    m_freeQueries.push_back(handle.index);
}

bool GLDevice::TryGetTimestampResult(QueryHandle handle, uint64_t& outNanoseconds) {
    const GLQueryRecord* rec = GetQuery(handle);
    if (!rec || rec->id == 0) return false;
    GLint available = GL_FALSE;
    glGetQueryObjectiv(rec->id, GL_QUERY_RESULT_AVAILABLE, &available);
    if (available == GL_FALSE) return false;
    GLuint64 ns = 0;
    glGetQueryObjectui64v(rec->id, GL_QUERY_RESULT, &ns);
    outNanoseconds = static_cast<uint64_t>(ns);
    return true;
}

const GLBufferRecord* GLDevice::GetBuffer(BufferHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_buffers.size()) return nullptr;
    const GLBufferRecord& rec = m_buffers[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const GLTextureRecord* GLDevice::GetTexture(TextureHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_textures.size()) return nullptr;
    const GLTextureRecord& rec = m_textures[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const GLTextureViewRecord* GLDevice::GetTextureView(TextureViewHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_textureViews.size()) return nullptr;
    const GLTextureViewRecord& rec = m_textureViews[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const GLSamplerRecord* GLDevice::GetSampler(SamplerHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_samplers.size()) return nullptr;
    const GLSamplerRecord& rec = m_samplers[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const GLShaderRecord* GLDevice::GetShader(ShaderHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_shaders.size()) return nullptr;
    const GLShaderRecord& rec = m_shaders[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

const GLQueryRecord* GLDevice::GetQuery(QueryHandle handle) const {
    if (!handle.IsValid() || handle.index >= m_queries.size()) return nullptr;
    const GLQueryRecord& rec = m_queries[handle.index];
    return (rec.alive && rec.generation == handle.generation) ? &rec : nullptr;
}

GLint GLDevice::GetUniformLocation(ShaderHandle handle, const char* name) const {
    if (!name || *name == '\0') return -1;
    const GLShaderRecord* rec = GetShader(handle);
    if (!rec || rec->programId == 0) return -1;

    auto it = rec->uniformLocations.find(name);
    if (it != rec->uniformLocations.end()) {
        return it->second;
    }
    const GLint loc = glGetUniformLocation(rec->programId, name);
    rec->uniformLocations.emplace(name, loc);
    return loc;
}

GLuint GLDevice::GetOrCreateFBO(const FBOCacheKey& key) {
    auto found = m_fboCache.find(key);
    if (found != m_fboCache.end()) {
        return found->second;
    }

    GLuint fbo = 0;
    glCreateFramebuffers(1, &fbo);

    auto bindAttachment = [&](const FBOAttachmentKey& att, GLenum attachmentPoint) {
        const uint32_t index = static_cast<uint32_t>(att.texturePack & 0xFFFFFFFFULL);
        const uint32_t gen = static_cast<uint32_t>(att.texturePack >> 32);
        const GLTextureRecord* tex = GetTexture(TextureHandle{ index, gen });
        if (!tex) return;

        if (tex->desc.type == TextureType::TexCube && att.layered) {
            GLint prevDrawFbo = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(
                GL_DRAW_FRAMEBUFFER,
                attachmentPoint,
                GL_TEXTURE_CUBE_MAP_POSITIVE_X + att.layer,
                tex->id,
                static_cast<GLint>(att.mipLevel)
            );
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
        } else if (att.layered) {
            glNamedFramebufferTextureLayer(
                fbo,
                attachmentPoint,
                tex->id,
                static_cast<GLint>(att.mipLevel),
                static_cast<GLint>(att.layer)
            );
        } else {
            glNamedFramebufferTexture(
                fbo,
                attachmentPoint,
                tex->id,
                static_cast<GLint>(att.mipLevel)
            );
        }
    };

    if (key.hasColor0) {
        bindAttachment(key.color0, GL_COLOR_ATTACHMENT0);
        glNamedFramebufferDrawBuffer(fbo, GL_COLOR_ATTACHMENT0);
    } else {
        glNamedFramebufferDrawBuffer(fbo, GL_NONE);
        glNamedFramebufferReadBuffer(fbo, GL_NONE);
    }

    if (key.hasDepth) {
        bindAttachment(key.depth, GL_DEPTH_ATTACHMENT);
    }

    const GLenum status = glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOG_ERROR("RHI GLDevice FBO incomplete: status 0x{:X}", status);
    }

    m_fboCache.emplace(key, fbo);
    return fbo;
}

GLuint GLDevice::GetOrCreateVAO(
    const VertexInputDesc& layout,
    BufferHandle vbo,
    std::size_t vboOffset,
    BufferHandle ebo
) {
    const GLBufferRecord* vboRec = GetBuffer(vbo);
    if (!vboRec || layout.bindings.empty()) {
        return m_emptyVao;
    }
    const GLBufferRecord* eboRec = GetBuffer(ebo);

    uint64_t attrHash = 14695981039346656037ULL;
    for (const VertexAttributeDesc& attr : layout.attributes) {
        attrHash ^= static_cast<uint64_t>(attr.location) + 0x9e3779b9ULL;
        attrHash *= 1099511628211ULL;
        attrHash ^= static_cast<uint64_t>(attr.format);
        attrHash *= 1099511628211ULL;
        attrHash ^= static_cast<uint64_t>(attr.offset);
        attrHash *= 1099511628211ULL;
    }

    VAOCacheKey key{};
    key.vboPack = vbo.Pack();
    key.vboOffset = vboOffset;
    key.eboPack = eboRec ? ebo.Pack() : 0;
    key.stride = layout.bindings[0].stride;
    key.attributesHash = attrHash;

    auto found = m_vaoCache.find(key);
    if (found != m_vaoCache.end()) {
        return found->second;
    }

    GLuint vao = 0;
    glCreateVertexArrays(1, &vao);
    glVertexArrayVertexBuffer(
        vao,
        0,
        vboRec->id,
        static_cast<GLintptr>(vboOffset),
        static_cast<GLsizei>(layout.bindings[0].stride)
    );
    if (eboRec) {
        glVertexArrayElementBuffer(vao, eboRec->id);
    }

    for (const VertexAttributeDesc& attr : layout.attributes) {
        glEnableVertexArrayAttrib(vao, attr.location);
        glVertexArrayAttribFormat(
            vao,
            attr.location,
            VertexFormatComponentCount(attr.format),
            GL_FLOAT,
            GL_FALSE,
            attr.offset
        );
        glVertexArrayAttribBinding(vao, attr.location, 0);
    }

    m_vaoCache.emplace(key, vao);
    return vao;
}

void GLDevice::EvictFBOsForTexture(uint64_t texturePack) {
    for (auto it = m_fboCache.begin(); it != m_fboCache.end();) {
        const bool matchColor = it->first.hasColor0 && it->first.color0.texturePack == texturePack;
        const bool matchDepth = it->first.hasDepth && it->first.depth.texturePack == texturePack;
        if (matchColor || matchDepth) {
            if (it->second) glDeleteFramebuffers(1, &it->second);
            it = m_fboCache.erase(it);
        } else {
            ++it;
        }
    }
}

void GLDevice::EvictVAOsForBuffer(uint64_t bufferPack) {
    for (auto it = m_vaoCache.begin(); it != m_vaoCache.end();) {
        if (it->first.vboPack == bufferPack || it->first.eboPack == bufferPack) {
            if (it->second) glDeleteVertexArrays(1, &it->second);
            it = m_vaoCache.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace rhi::gl

namespace rhi {

namespace {
std::unique_ptr<RHIDevice> g_device;
} // namespace

bool InitDevice(BackendType backend, bool enableValidation) {
    if (g_device) return true;
    if (backend == BackendType::OpenGL) {
        if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
            LOG_ERROR("Failed to initialize GLAD");
            return false;
        }
        if (!GLAD_GL_VERSION_4_6) {
            LOG_ERROR("OpenGL 4.6 is not supported by the current GPU driver");
            return false;
        }
        LOG_INFO("OpenGL version: {}", reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        LOG_INFO("OpenGL renderer: {}", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

        g_device = std::make_unique<gl::GLDevice>(enableValidation);
        return true;
    }
    LOG_ERROR("Unsupported RHI backend requested in M1 (Vulkan arrives in M4)");
    return false;
}

void ShutdownDevice() {
    g_device.reset();
}

bool HasDevice() noexcept {
    return g_device != nullptr;
}

RHIDevice& GetDevice() {
    return *g_device;
}

} // namespace rhi
