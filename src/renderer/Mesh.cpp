#include "renderer/Mesh.h"

#include <cstddef>
#include <limits>

#include "core/Log.h"
#include "renderer/SceneUniforms.h"
#include "renderer/ShaderBindings.h"
#include "renderer/Texture.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"

namespace {

const rhi::VertexInputDesc& GetStandardMeshVertexLayout() {
    static const rhi::VertexInputDesc layout = []() {
        rhi::VertexInputDesc desc{};
        desc.bindings.push_back({ 0, static_cast<uint32_t>(sizeof(Vertex)) });
        desc.attributes.push_back({ 0, 0, rhi::VertexFormat::Float3, static_cast<uint32_t>(offsetof(Vertex, Position)) });
        desc.attributes.push_back({ 1, 0, rhi::VertexFormat::Float3, static_cast<uint32_t>(offsetof(Vertex, Normal)) });
        desc.attributes.push_back({ 2, 0, rhi::VertexFormat::Float2, static_cast<uint32_t>(offsetof(Vertex, TexCoords)) });
        desc.attributes.push_back({ 3, 0, rhi::VertexFormat::Float3, static_cast<uint32_t>(offsetof(Vertex, Tangent)) });
        desc.attributes.push_back({ 4, 0, rhi::VertexFormat::Float1, static_cast<uint32_t>(offsetof(Vertex, TangentSign)) });
        return desc;
    }();
    return layout;
}

} // namespace

Mesh::Mesh(std::vector<Vertex> vertices, std::vector<unsigned int> indices, std::vector<Texture> textures, PBRMaterial material) {
    this->vertices = std::move(vertices);
    this->indices = std::move(indices);
    this->textures = std::move(textures);
    this->material = material;
    vertex_count = this->vertices.size();
    for (const auto& texture : this->textures) {
        if (texture.GetType() == "normal") hasNormalMap = true;
    }

    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    if (!this->vertices.empty()) {
        rhi::BufferDesc vboDesc{};
        vboDesc.size = this->vertices.size() * sizeof(Vertex);
        vboDesc.usage = rhi::BufferUsage::Vertex | rhi::BufferUsage::TransferDst;
        vboDesc.memoryUsage = rhi::MemoryUsage::DeviceLocal;
        vboDesc.initialData = this->vertices.data();
        vboDesc.debugName = "Mesh_VBO";
        m_vbo = device.CreateBuffer(vboDesc);
    }

    if (!this->indices.empty()) {
        rhi::BufferDesc eboDesc{};
        eboDesc.size = this->indices.size() * sizeof(unsigned int);
        eboDesc.usage = rhi::BufferUsage::Index;
        eboDesc.memoryUsage = rhi::MemoryUsage::DeviceLocal;
        eboDesc.initialData = this->indices.data();
        eboDesc.debugName = "Mesh_EBO";
        m_ebo = device.CreateBuffer(eboDesc);
    }
}

Mesh::~Mesh() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        if (m_vbo) device.DestroyBuffer(m_vbo);
        if (m_ebo) device.DestroyBuffer(m_ebo);
        if (m_materialUbo) device.DestroyBuffer(m_materialUbo);
    }
    m_vbo = {};
    m_ebo = {};
    m_materialUbo = {};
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

    std::vector<glm::vec3> normals(vertices.size(), glm::vec3(0.0f));
    auto addNormal = [&](std::size_t a, std::size_t b, std::size_t c) {
        const glm::vec3 normal = glm::cross(vertices[b].Position - vertices[a].Position, vertices[c].Position - vertices[a].Position);
        normals[a] += normal;
        normals[b] += normal;
        normals[c] += normal;
    };
    if (indices.empty()) {
        for (std::size_t i = 0; i + 2 < vertices.size(); i += 3) addNormal(i, i + 1, i + 2);
    } else {
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) addNormal(indices[i], indices[i + 1], indices[i + 2]);
    }

    glm::vec3 minimum(std::numeric_limits<float>::max());
    glm::vec3 maximum(std::numeric_limits<float>::lowest());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto& vertex = vertices[i];
        const float distance = glm::length(glm::vec2(vertex.Position.x, vertex.Position.z) - center);
        if (distance < outerRadius && glm::dot(normals[i], normals[i]) > 1e-12f) {
            vertex.Normal = glm::normalize(normals[i]);
            const glm::vec3 reference = std::abs(vertex.Normal.y) < 0.999f
                ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
            vertex.Tangent = glm::normalize(glm::cross(reference, vertex.Normal));
            vertex.TangentSign = 1.0f;
        }
        minimum = glm::min(minimum, vertex.Position);
        maximum = glm::max(maximum, vertex.Position);
    }

    if (m_vbo && rhi::HasDevice()) {
        rhi::GetDevice().UpdateBuffer(m_vbo, 0, vertices.size() * sizeof(Vertex), vertices.data());
    }
    return { minimum, maximum };
}

void Mesh::FillMissingTextures() {
    auto has = [&](const std::string& type) {
        for (auto& t : textures) if (t.GetType() == type) return true;
        return false;
    };

    if (!has("albedo"))    textures.emplace_back(DefaultTextures::White(), "albedo");
    if (!has("normal"))    textures.emplace_back(DefaultTextures::Normal(), "normal");
    if (!has("arm"))       textures.emplace_back(DefaultTextures::White(), "arm");
    if (!has("emissive"))  textures.emplace_back(DefaultTextures::White(), "emissive");
    if (!has("occlusion")) textures.emplace_back(DefaultTextures::White(), "occlusion");
}

void Mesh::EnsureMaterialUBO() {
    if (m_materialUbo || !rhi::HasDevice()) return;
    FillMissingTextures();

    MeshMaterialUBO uboData{};
    uboData.baseColorFactor = material.baseColorFactor;
    uboData.roughnessFactor = material.roughnessFactor;
    uboData.emissiveFactor = material.emissiveFactor;
    uboData.metallicFactor = material.metallicFactor;
    uboData.emissiveStrength = material.emissiveStrength;
    uboData.normalScale = material.normalScale;
    uboData.occlusionStrength = material.occlusionStrength;
    uboData.isFloodLight = material.isFloodLight ? 1 : 0;
    uboData.isFloodGlass = material.isFloodGlass ? 1 : 0;
    uboData.hasNormalMap = hasNormalMap ? 1 : 0;
    uboData.useCustomMaterial = 0;

    rhi::BufferDesc desc{};
    desc.size = sizeof(MeshMaterialUBO);
    desc.usage = rhi::BufferUsage::Uniform;
    desc.memoryUsage = rhi::MemoryUsage::DeviceLocal;
    desc.initialData = &uboData;
    desc.debugName = "Mesh_MaterialUBO";
    m_materialUbo = rhi::GetDevice().CreateBuffer(desc);
}

void Mesh::Draw() {
    if (!m_vbo || !rhi::HasDevice()) return;

    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    cmd.SetPrimitiveTopology(rhi::PrimitiveTopology::TriangleList);
    cmd.SetVertexInput(GetStandardMeshVertexLayout());
    cmd.BindVertexBuffer(0, m_vbo, 0);

    if (indices.empty()) {
        cmd.Draw(static_cast<uint32_t>(vertex_count));
    } else {
        cmd.BindIndexBuffer(m_ebo, 0, rhi::IndexType::Uint32);
        cmd.DrawIndexed(static_cast<uint32_t>(indices.size()));
    }

    cmd.BindVertexBuffer(0, {});
}

void Mesh::DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle overrideMaterialUbo) {
    EnsureMaterialUBO();

    const rhi::BufferHandle activeUbo = overrideMaterialUbo.IsValid() ? overrideMaterialUbo : m_materialUbo;
    cmd.BindUniformBuffer(2, activeUbo, 0, sizeof(MeshMaterialUBO));

    for (const auto& texture : textures) {
        const std::string& type = texture.GetType();
        int slot = -1;
        if (type == "albedo")         slot = static_cast<int>(ShaderBindings::MainPass::kMaterialAlbedo);
        else if (type == "normal")    slot = static_cast<int>(ShaderBindings::MainPass::kMaterialNormal);
        else if (type == "arm")       slot = static_cast<int>(ShaderBindings::MainPass::kMaterialARM);
        else if (type == "emissive")  slot = static_cast<int>(ShaderBindings::MainPass::kMaterialEmissive);
        else if (type == "occlusion") slot = static_cast<int>(ShaderBindings::MainPass::kMaterialOcclusion);
        if (slot >= 0) {
            cmd.BindTexture(static_cast<uint32_t>(slot), texture.GetHandle());
        }
    }
    Draw();
}
