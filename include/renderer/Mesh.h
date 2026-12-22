#pragma once

#include <cstddef>
#include <utility>
#include <vector>
#include <glm/glm.hpp>

#include "renderer/Texture.h"
#include "rhi/RHITypes.h"

namespace rhi {
class RHICommandList;
}

struct Vertex {
    glm::vec3 Position;
    glm::vec3 Normal;
    glm::vec2 TexCoords;
    glm::vec3 Tangent;
    float TangentSign = 1.0f;
};

// Linear factors multiply texture samples; white fallback textures preserve them.
struct PBRMaterial {
    glm::vec3 baseColorFactor = glm::vec3(1.0f);
    float roughnessFactor = 1.0f;
    float metallicFactor = 1.0f;
    glm::vec3 emissiveFactor = glm::vec3(0.0f);
    float emissiveStrength = 1.0f;
    bool isFloodLight = false;
    bool isFloodGlass = false;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
};

class Mesh {
public:
    Mesh(std::vector<Vertex> vertices, std::vector<unsigned int> indices, std::vector<Texture> textures, PBRMaterial material = {});
    ~Mesh();

    void FillMissingTextures();
    std::pair<glm::vec3, glm::vec3> FlattenArea(const glm::vec2& center, float height, float radius, float transitionWidth);

    void Draw();
    void DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle overrideMaterialUbo = {});
    bool IsFloodGlass() const { return material.isFloodGlass; }

    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    Mesh(Mesh&& other) noexcept
        : vertices(std::move(other.vertices)),
          indices(std::move(other.indices)),
          textures(std::move(other.textures)),
          material(other.material),
          hasNormalMap(other.hasNormalMap),
          m_vbo(other.m_vbo),
          m_ebo(other.m_ebo),
          m_materialUbo(other.m_materialUbo),
          vertex_count(other.vertex_count) {
        other.m_vbo = {};
        other.m_ebo = {};
        other.m_materialUbo = {};
    }

private:
    void EnsureMaterialUBO();

    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    std::vector<Texture> textures;
    PBRMaterial material;
    bool hasNormalMap = false;
    rhi::BufferHandle m_vbo{};
    rhi::BufferHandle m_ebo{};
    rhi::BufferHandle m_materialUbo{};
    std::size_t vertex_count = 0;
};
