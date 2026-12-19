#include "core/opengl.h"
#include "core/Log.h"

#include "renderer/Mesh.h"
#include "renderer/Texture.h"
#include "renderer/Shader.h"
#include <limits>

Mesh::Mesh(std::vector<Vertex> vertices, std::vector<unsigned int> indices, std::vector<Texture> textures, PBRMaterial material)
{
	this->vertices = vertices;
	this->indices = indices;
	this->textures = textures;
	this->material = material;
	vertex_count = vertices.size();
	for (const auto& texture : textures)
		if (texture.GetType() == "normal") hasNormalMap = true;

	glGenVertexArrays(1, &vao);
	glGenBuffers(1, &vbo);
	glGenBuffers(1, &ebo);

	glBindVertexArray(vao);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);

	glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_STATIC_DRAW);

	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int), indices.data(), GL_STATIC_DRAW);

	// position
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
	// normal
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, Normal));
	// texcoords
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, TexCoords));
	// tangent
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, Tangent));

	glEnableVertexAttribArray(4);
	glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, TangentSign));

	glBindVertexArray(0);
}

Mesh::~Mesh() {
	if (vao) glDeleteVertexArrays(1, &vao);
	if (vbo) glDeleteBuffers(1, &vbo);
	if (ebo) glDeleteBuffers(1, &ebo);
}

std::pair<glm::vec3, glm::vec3> Mesh::FlattenArea(const glm::vec2& center, float height, float radius, float transitionWidth) {
    const float outerRadius = radius + transitionWidth;
    for (auto& vertex : vertices) {
        const float distance = glm::length(glm::vec2(vertex.Position.x, vertex.Position.z) - center);
        if (distance <= radius) vertex.Position.y = height;
        else if (distance < outerRadius) {
            const float blend = glm::smoothstep(radius, outerRadius, distance);
            vertex.Position.y = glm::mix(height, vertex.Position.y, blend);
        }
    }

    // Rebuild the affected normals from the deformed triangles, including the transition ring.
    std::vector<glm::vec3> normals(vertices.size(), glm::vec3(0.0f));
    auto addNormal = [&](size_t a, size_t b, size_t c) {
        const glm::vec3 normal = glm::cross(vertices[b].Position - vertices[a].Position, vertices[c].Position - vertices[a].Position);
        normals[a] += normal;
        normals[b] += normal;
        normals[c] += normal;
    };
    if (indices.empty()) {
        for (size_t i = 0; i + 2 < vertices.size(); i += 3) addNormal(i, i + 1, i + 2);
    } else {
        for (size_t i = 0; i + 2 < indices.size(); i += 3) addNormal(indices[i], indices[i + 1], indices[i + 2]);
    }

    glm::vec3 minimum(std::numeric_limits<float>::max());
    glm::vec3 maximum(std::numeric_limits<float>::lowest());
    for (size_t i = 0; i < vertices.size(); ++i) {
        auto& vertex = vertices[i];
        const float distance = glm::length(glm::vec2(vertex.Position.x, vertex.Position.z) - center);
        if (distance < outerRadius && glm::dot(normals[i], normals[i]) > 1e-12f) {
            vertex.Normal = glm::normalize(normals[i]);
            // The terrain uses a procedural grid; a stable orthogonal tangent is sufficient.
            const glm::vec3 reference = std::abs(vertex.Normal.y) < 0.999f
                ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
            vertex.Tangent = glm::normalize(glm::cross(reference, vertex.Normal));
            vertex.TangentSign = 1.0f;
        }
        minimum = glm::min(minimum, vertex.Position);
        maximum = glm::max(maximum, vertex.Position);
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertices.size() * sizeof(Vertex), vertices.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return { minimum, maximum };
}

void Mesh::Bind() {
	glBindVertexArray(vao);
}

void Mesh::FillMissingTextures() {
	auto has = [&](const std::string& type) {
		for (auto& t : textures) if (t.GetType() == type) return true;
		return false;
	};

	if (!has("albedo"))   textures.push_back(Texture(DefaultTextures::White(), "albedo"));
	if (!has("normal"))   textures.push_back(Texture(DefaultTextures::Normal(), "normal"));
	if (!has("arm"))      textures.push_back(Texture(DefaultTextures::White(), "arm"));
	if (!has("emissive")) textures.push_back(Texture(DefaultTextures::White(), "emissive"));
	if (!has("occlusion")) textures.push_back(Texture(DefaultTextures::White(), "occlusion"));
}


void Mesh::Draw() {
	glBindVertexArray(vao);

	if (indices.empty()) { // Cube
		glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertex_count));
	}
	else { // Sphere
		glDrawElements(GL_TRIANGLES, static_cast<GLsizei>((GLsizei)indices.size()), GL_UNSIGNED_INT, nullptr);
	}

	glBindVertexArray(0);
}

void Mesh::Draw(Shader& shader)
{
    // Procedural preview meshes also need valid material samplers.
    FillMissingTextures();
    shader.setVec3("material.baseColorFactor", material.baseColorFactor);
    shader.setFloat("material.roughnessFactor", material.roughnessFactor);
    shader.setFloat("material.metallicFactor", material.metallicFactor);
    shader.setVec3("material.emissiveFactor", material.emissiveFactor);
    shader.setFloat("material.emissiveStrength", material.emissiveStrength);
    shader.setBool("material.isFloodLight", material.isFloodLight);
    shader.setBool("material.isFloodGlass", material.isFloodGlass);
    shader.setFloat("material.normalScale", material.normalScale);
    shader.setFloat("material.occlusionStrength", material.occlusionStrength);
    shader.setBool("material.hasNormalMap", hasNormalMap);

    for (const auto& texture : textures) {
        const std::string& type = texture.GetType();
        // 0-2: IBL, 7-9: terrain, 12: atmosphere, 13: shadows.
        int slot = -1;
        if (type == "albedo") slot = 3;
        else if (type == "normal") slot = 4;
        else if (type == "arm") slot = 5;
        else if (type == "emissive") slot = 6;
        else if (type == "occlusion") slot = 10;
        if (slot < 0) continue;
        shader.setInt("material." + type + "_1", slot);
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D, texture.GetId());
    }
    glActiveTexture(GL_TEXTURE0);
    Draw();
}
