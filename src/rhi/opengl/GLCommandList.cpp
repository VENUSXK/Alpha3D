#include "GLCommandList.h"

#include <glm/gtc/type_ptr.hpp>

#include "core/Log.h"
#include "GLConversions.h"
#include "GLDevice.h"

namespace rhi::gl {

GLCommandList::GLCommandList(GLDevice& device)
    : m_device(device) {
}

void GLCommandList::Begin() {
    InvalidateStateCache();
}

void GLCommandList::End() {
    if (m_inRenderingScope) {
        EndRendering();
    }
}

void GLCommandList::InvalidateStateCache() {
    m_cacheValid = false;
    m_currentShader = {};
    m_currentProgramId = 0;
    m_boundVao = 0;
    m_boundVbo = {};
    m_boundEbo = {};

    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    m_viewport = ViewportState{
        static_cast<float>(vp[0]),
        static_cast<float>(vp[1]),
        static_cast<float>(vp[2]),
        static_cast<float>(vp[3]),
        0.0f,
        1.0f
    };
    m_viewportValid = true;
}

void GLCommandList::BeginRendering(const RenderingInfo& info) {
    if (m_inRenderingScope) {
        LOG_ERROR("RHI Dynamic Rendering error: BeginRendering called while a rendering scope is already active (nested scopes are illegal in Vulkan 1.4)");
    }
    auto resolveAttachmentKey = [&](const RenderingAttachmentDesc& att, FBOAttachmentKey& outKey) -> bool {
        if (att.view.IsValid()) {
            const GLTextureViewRecord* viewRec = m_device.GetTextureView(att.view);
            if (!viewRec) return false;
            const GLTextureRecord* texRec = m_device.GetTexture(viewRec->desc.texture);
            if (!texRec) return false;
            outKey.texturePack = viewRec->desc.texture.Pack();
            outKey.mipLevel = viewRec->desc.baseMip;
            outKey.layer = viewRec->desc.baseLayer;
            outKey.layered = texRec->desc.type != TextureType::Tex2D;
            return true;
        }
        if (att.texture.IsValid()) {
            const GLTextureRecord* texRec = m_device.GetTexture(att.texture);
            if (!texRec) return false;
            outKey.texturePack = att.texture.Pack();
            outKey.mipLevel = att.mipLevel;
            outKey.layer = att.layerOrSlice;
            outKey.layered = att.bindLayer || (texRec->desc.type != TextureType::Tex2D && att.bindLayer);
            return true;
        }
        return false;
    };

    GLuint targetFbo = 0;
    if (!info.targetSwapchain) {
        FBOCacheKey key{};
        if (!info.colorAttachments.empty()) {
            key.hasColor0 = resolveAttachmentKey(info.colorAttachments[0], key.color0);
        }
        if (info.hasDepthAttachment) {
            key.hasDepth = resolveAttachmentKey(info.depthAttachment, key.depth);
        }
        targetFbo = m_device.GetOrCreateFBO(key);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
    m_currentFbo = targetFbo;
    m_boundVao = 0;
    m_inRenderingScope = true;

    if (info.renderArea.width > 0 && info.renderArea.height > 0) {
        SetViewport(ViewportState{
            static_cast<float>(info.renderArea.x),
            static_cast<float>(info.renderArea.y),
            static_cast<float>(info.renderArea.width),
            static_cast<float>(info.renderArea.height),
            0.0f,
            1.0f
        });
    }

    const bool clearColor = !info.colorAttachments.empty() && info.colorAttachments[0].loadOp == LoadOp::Clear;
    const bool clearDepth = info.hasDepthAttachment && info.depthAttachment.loadOp == LoadOp::Clear;
    if (clearColor || clearDepth) {
        const ClearColorValue cc = clearColor ? info.colorAttachments[0].clearColor : ClearColorValue{};
        const float cd = clearDepth ? info.depthAttachment.clearDepth : 1.0f;
        ClearAttachments(clearColor, cc, clearDepth, cd);
    }
}

void GLCommandList::EndRendering() {
    m_inRenderingScope = false;
}

void GLCommandList::ClearAttachments(bool clearColor, const ClearColorValue& color, bool clearDepth, float depth) {
    if (!clearColor && !clearDepth) return;

    // Vulkan LoadOp::Clear ignores dynamic write masks & scissor; enforce unmasked clear in GL
    if (m_scissorEnabled) {
        glDisable(GL_SCISSOR_TEST);
    }

    GLbitfield mask = 0;
    if (clearColor) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(color.r, color.g, color.b, color.a);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (clearDepth) {
        glDepthMask(GL_TRUE);
        glClearDepth(static_cast<double>(depth));
        mask |= GL_DEPTH_BUFFER_BIT;
    }

    glClear(mask);

    // Restore dynamic write masks & scissor if cached
    if (m_cacheValid) {
        if (clearColor) {
            glColorMask(m_colorMask.r, m_colorMask.g, m_colorMask.b, m_colorMask.a);
        }
        if (clearDepth) {
            glDepthMask(m_depthState.writeEnable ? GL_TRUE : GL_FALSE);
        }
        if (m_scissorEnabled) {
            glEnable(GL_SCISSOR_TEST);
        }
    } else {
        // Ensure subsequent SetColorWriteMask / SetDepthState won't assume stale cached masks
        m_colorMask = ColorWriteMask{ true, true, true, true };
        m_depthState.writeEnable = true;
    }
}

void GLCommandList::BindShader(ShaderHandle shader) {
    const GLShaderRecord* rec = m_device.GetShader(shader);
    const GLuint prog = rec ? rec->programId : 0;
    if (!m_cacheValid || m_currentProgramId != prog || m_currentShader != shader) {
        glUseProgram(prog);
        m_currentShader = shader;
        m_currentProgramId = prog;
    }
}

void GLCommandList::SetViewport(const ViewportState& viewport) {
    if (!m_viewportValid ||
        m_viewport.x != viewport.x ||
        m_viewport.y != viewport.y ||
        m_viewport.width != viewport.width ||
        m_viewport.height != viewport.height) {
        glViewport(
            static_cast<GLint>(viewport.x),
            static_cast<GLint>(viewport.y),
            static_cast<GLsizei>(viewport.width),
            static_cast<GLsizei>(viewport.height)
        );
        m_viewport = viewport;
        m_viewportValid = true;
    }
}

ViewportState GLCommandList::GetViewport() const {
    if (m_viewportValid) {
        return m_viewport;
    }
    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    return ViewportState{
        static_cast<float>(vp[0]),
        static_cast<float>(vp[1]),
        static_cast<float>(vp[2]),
        static_cast<float>(vp[3]),
        0.0f,
        1.0f
    };
}

void GLCommandList::SetScissor(bool enable, const Rect2D& rect) {
    if (!m_cacheValid || m_scissorEnabled != enable) {
        if (enable) glEnable(GL_SCISSOR_TEST);
        else glDisable(GL_SCISSOR_TEST);
        m_scissorEnabled = enable;
    }
    if (enable) {
        if (!m_cacheValid ||
            m_scissorRect.x != rect.x ||
            m_scissorRect.y != rect.y ||
            m_scissorRect.width != rect.width ||
            m_scissorRect.height != rect.height) {
            glScissor(rect.x, rect.y, static_cast<GLsizei>(rect.width), static_cast<GLsizei>(rect.height));
            m_scissorRect = rect;
        }
    }
}

void GLCommandList::SetDepthState(const DepthState& state) {
    if (!m_cacheValid || m_depthState.testEnable != state.testEnable) {
        if (state.testEnable) glEnable(GL_DEPTH_TEST);
        else glDisable(GL_DEPTH_TEST);
    }
    if (!m_cacheValid || m_depthState.writeEnable != state.writeEnable) {
        glDepthMask(state.writeEnable ? GL_TRUE : GL_FALSE);
    }
    if (!m_cacheValid || m_depthState.compareOp != state.compareOp) {
        glDepthFunc(ToGLCompareOp(state.compareOp));
    }
    if (!m_cacheValid || m_depthState.depthClampEnable != state.depthClampEnable) {
        if (state.depthClampEnable) glEnable(GL_DEPTH_CLAMP);
        else glDisable(GL_DEPTH_CLAMP);
    }
    m_depthState = state;
}

void GLCommandList::SetBlendState(const BlendState& state) {
    if (!m_cacheValid || m_blendState.enable != state.enable) {
        if (state.enable) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);
    }
    if (state.enable) {
        if (!m_cacheValid ||
            m_blendState.srcColor != state.srcColor ||
            m_blendState.dstColor != state.dstColor ||
            m_blendState.srcAlpha != state.srcAlpha ||
            m_blendState.dstAlpha != state.dstAlpha) {
            glBlendFuncSeparate(
                ToGLBlendFactor(state.srcColor),
                ToGLBlendFactor(state.dstColor),
                ToGLBlendFactor(state.srcAlpha),
                ToGLBlendFactor(state.dstAlpha)
            );
        }
    }
    m_blendState = state;
}

void GLCommandList::SetRasterState(const RasterState& state) {
    const bool wantCull = state.cullMode != CullMode::None;
    const bool hadCull = m_rasterState.cullMode != CullMode::None;
    if (!m_cacheValid || hadCull != wantCull) {
        if (wantCull) glEnable(GL_CULL_FACE);
        else glDisable(GL_CULL_FACE);
    }
    if (wantCull && (!m_cacheValid || m_rasterState.cullMode != state.cullMode)) {
        glCullFace(ToGLCullFace(state.cullMode));
    }
    if (!m_cacheValid || m_rasterState.frontFace != state.frontFace) {
        glFrontFace(ToGLFrontFace(state.frontFace));
    }
    if (!m_cacheValid || m_rasterState.polygonOffsetEnable != state.polygonOffsetEnable) {
        if (state.polygonOffsetEnable) glEnable(GL_POLYGON_OFFSET_FILL);
        else glDisable(GL_POLYGON_OFFSET_FILL);
    }
    if (state.polygonOffsetEnable &&
        (!m_cacheValid ||
         m_rasterState.polygonOffsetFactor != state.polygonOffsetFactor ||
         m_rasterState.polygonOffsetUnits != state.polygonOffsetUnits)) {
        glPolygonOffset(state.polygonOffsetFactor, state.polygonOffsetUnits);
    }
    m_rasterState = state;
    m_cacheValid = true;
}

void GLCommandList::SetColorWriteMask(const ColorWriteMask& mask) {
    if (!m_cacheValid ||
        m_colorMask.r != mask.r ||
        m_colorMask.g != mask.g ||
        m_colorMask.b != mask.b ||
        m_colorMask.a != mask.a) {
        glColorMask(mask.r ? GL_TRUE : GL_FALSE,
                    mask.g ? GL_TRUE : GL_FALSE,
                    mask.b ? GL_TRUE : GL_FALSE,
                    mask.a ? GL_TRUE : GL_FALSE);
        m_colorMask = mask;
    }
}

void GLCommandList::SetPrimitiveTopology(PrimitiveTopology topology) {
    m_topology = topology;
}

void GLCommandList::SetVertexInput(const VertexInputDesc& layout) {
    m_vertexLayout = layout;
}

void GLCommandList::BindVertexBuffer(uint32_t /*binding*/, BufferHandle buffer, std::size_t offset) {
    m_boundVbo = buffer;
    m_boundVboOffset = offset;
}

void GLCommandList::BindIndexBuffer(BufferHandle buffer, std::size_t offset, IndexType indexType) {
    m_boundEbo = buffer;
    m_boundEboOffset = offset;
    m_boundIndexType = indexType;
}

void GLCommandList::BindTexture(uint32_t slot, TextureHandle texture, SamplerHandle sampler) {
    if (slot >= kMaxTextureSlots) return;
    const GLTextureRecord* texRec = m_device.GetTexture(texture);
    const GLuint texId = texRec ? texRec->id : 0;
    glBindTextureUnit(slot, texId);

    const GLSamplerRecord* sampRec = m_device.GetSampler(sampler);
    const GLuint sampId = sampRec ? sampRec->id : 0;
    if (m_boundSamplers[slot] != sampId || sampId != 0) {
        glBindSampler(slot, sampId);
        m_boundSamplers[slot] = sampId;
    }
}

void GLCommandList::BindTextureView(uint32_t slot, TextureViewHandle view, SamplerHandle sampler) {
    const GLTextureViewRecord* viewRec = m_device.GetTextureView(view);
    if (!viewRec) {
        UnbindTexture(slot);
        return;
    }
    BindTexture(slot, viewRec->desc.texture, sampler);
}

void GLCommandList::UnbindTexture(uint32_t slot) {
    if (slot >= kMaxTextureSlots) return;
    glBindTextureUnit(slot, 0);
    if (m_boundSamplers[slot] != 0) {
        glBindSampler(slot, 0);
        m_boundSamplers[slot] = 0;
    }
}

void GLCommandList::BindUniformBuffer(uint32_t slot, BufferHandle buffer, std::size_t offset, std::size_t size) {
    const GLBufferRecord* bufRec = m_device.GetBuffer(buffer);
    if (!bufRec) {
        glBindBufferBase(GL_UNIFORM_BUFFER, slot, 0);
        return;
    }
    const std::size_t bindSize = (size == 0) ? (bufRec->desc.size - offset) : size;
    glBindBufferRange(
        GL_UNIFORM_BUFFER,
        slot,
        bufRec->id,
        static_cast<GLintptr>(offset),
        static_cast<GLsizeiptr>(bindSize)
    );
}

void GLCommandList::PushConstants(ShaderStage /*stages*/, const void* /*data*/, std::size_t /*size*/, std::size_t /*offset*/) {
    // Populated in M3 when Slang maps push constants to dedicated UBO slot 0 in OpenGL
}

void GLCommandList::SetUniformBool(const char* name, bool value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform1i(m_currentProgramId, loc, value ? 1 : 0);
}

void GLCommandList::SetUniformInt(const char* name, int value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform1i(m_currentProgramId, loc, value);
}

void GLCommandList::SetUniformFloat(const char* name, float value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform1f(m_currentProgramId, loc, value);
}

void GLCommandList::SetUniformVec2(const char* name, const glm::vec2& value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform2fv(m_currentProgramId, loc, 1, glm::value_ptr(value));
}

void GLCommandList::SetUniformVec3(const char* name, const glm::vec3& value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform3fv(m_currentProgramId, loc, 1, glm::value_ptr(value));
}

void GLCommandList::SetUniformVec4(const char* name, const glm::vec4& value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniform4fv(m_currentProgramId, loc, 1, glm::value_ptr(value));
}

void GLCommandList::SetUniformMat3(const char* name, const glm::mat3& value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniformMatrix3fv(m_currentProgramId, loc, 1, GL_FALSE, glm::value_ptr(value));
}

void GLCommandList::SetUniformMat4(const char* name, const glm::mat4& value) {
    const GLint loc = m_device.GetUniformLocation(m_currentShader, name);
    if (loc >= 0) glProgramUniformMatrix4fv(m_currentProgramId, loc, 1, GL_FALSE, glm::value_ptr(value));
}

void GLCommandList::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    const GLuint vao = m_boundVbo.IsValid()
        ? m_device.GetOrCreateVAO(m_vertexLayout, m_boundVbo, m_boundVboOffset, {})
        : m_device.GetEmptyVAO();

    if (m_boundVao != vao) {
        glBindVertexArray(vao);
        m_boundVao = vao;
    }

    const GLenum mode = ToGLTopology(m_topology);
    if (instanceCount <= 1 && firstInstance == 0) {
        glDrawArrays(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount));
    } else {
        glDrawArraysInstancedBaseInstance(
            mode,
            static_cast<GLint>(firstVertex),
            static_cast<GLsizei>(vertexCount),
            static_cast<GLsizei>(instanceCount),
            firstInstance
        );
    }
}

void GLCommandList::DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
    const GLuint vao = m_device.GetOrCreateVAO(m_vertexLayout, m_boundVbo, m_boundVboOffset, m_boundEbo);
    if (m_boundVao != vao) {
        glBindVertexArray(vao);
        m_boundVao = vao;
    }

    const GLenum mode = ToGLTopology(m_topology);
    const GLenum idxType = ToGLIndexType(m_boundIndexType);
    const void* offsetPtr = reinterpret_cast<const void*>(m_boundEboOffset + static_cast<std::size_t>(firstIndex) * IndexTypeByteSize(m_boundIndexType));

    if (instanceCount <= 1 && vertexOffset == 0 && firstInstance == 0) {
        glDrawElements(mode, static_cast<GLsizei>(indexCount), idxType, offsetPtr);
    } else {
        glDrawElementsInstancedBaseVertexBaseInstance(
            mode,
            static_cast<GLsizei>(indexCount),
            idxType,
            offsetPtr,
            static_cast<GLsizei>(instanceCount),
            vertexOffset,
            firstInstance
        );
    }
}

void GLCommandList::GenerateMipmaps(TextureHandle texture) {
    m_device.GenerateMipmaps(texture);
}

void GLCommandList::Barrier(const TextureBarrierDesc& barrier) {
    // OpenGL driver tracks standard FBO -> Sampled texture dependencies automatically.
    // Emit explicit glMemoryBarrier only when ShaderStorageWrite is involved.
    if ((static_cast<uint32_t>(barrier.srcAccess) & static_cast<uint32_t>(AccessFlags::ShaderStorageWrite)) != 0) {
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    }
}

void GLCommandList::WriteTimestamp(QueryHandle query) {
    const GLQueryRecord* rec = m_device.GetQuery(query);
    if (rec && rec->id != 0) {
        glQueryCounter(rec->id, GL_TIMESTAMP);
    }
}

void GLCommandList::BeginDebugLabel(const char* label) {
    if (label && *label != '\0' && glPushDebugGroup != nullptr) {
        glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, label);
    }
}

void GLCommandList::EndDebugLabel() {
    if (glPopDebugGroup != nullptr) {
        glPopDebugGroup();
    }
}

} // namespace rhi::gl
