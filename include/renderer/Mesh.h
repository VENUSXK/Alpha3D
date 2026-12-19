#pragma once
#include <cstddef>
#include <vector>
#include <utility>
#include <glm/glm.hpp>

#include "renderer/Texture.h"


struct Vertex {
    glm::vec3 Position;
    glm::vec3 Normal;
    glm::vec2 TexCoords;
    glm::vec3 Tangent;
    float TangentSign = 1.0f;
};

class Shader;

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

    void Bind();
    
    void Draw();
    void Draw(Shader& shader);


    // life time contorl
    // stop copying
    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    // allow moving
    Mesh(Mesh&& other) noexcept :
        vao(other.vao), vbo(other.vbo), ebo(other.ebo),
        vertices(std::move(other.vertices)),
        indices(std::move(other.indices)),
        textures(std::move(other.textures)),
        material(other.material),
        hasNormalMap(other.hasNormalMap),
        vertex_count(other.vertex_count)
    {
        other.vao = 0;
        other.vbo = 0;
        other.ebo = 0;
    }

private:
    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    std::vector<Texture> textures;
    PBRMaterial material;
    bool hasNormalMap = false;
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    std::size_t vertex_count = 0;
};
