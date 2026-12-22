#include "renderer/Model.h"

#include <cmath>

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/material.h>
#include <assimp/GltfMaterial.h>
#include <assimp/postprocess.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <unordered_set>
#include <utility>
#include "renderer/SceneUniforms.h"
#include "rhi/RHICommandList.h"
#include "stb_image.h"

Model Model::Cube()
{
    const glm::vec3 normals[] = {
        { 1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f }, { 0.0f, -1.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f }
    };

    const glm::vec2 uvs[] = {
        { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f }
    };

    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    std::vector<Texture> textures;

    vertices.reserve(24);
    indices.reserve(36);

    for (const glm::vec3& normal : normals) {
        glm::vec3 reference = normal.y != 0.0f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        glm::vec3 tangent = glm::normalize(glm::cross(reference, normal));
        glm::vec3 bitangent = glm::cross(normal, tangent);

        unsigned int base = static_cast<unsigned int>(vertices.size());

        for (const glm::vec2& uv : uvs) {
            Vertex vertex{};
            vertex.Position = normal * 0.5f + tangent * (uv.x - 0.5f) + bitangent * (uv.y - 0.5f);
            vertex.Normal = normal;
            vertex.TexCoords = uv;
            vertex.Tangent = tangent;

            vertices.push_back(vertex);
        }

        indices.insert(indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }

    Model model;
    model.mMeshes.emplace_back(std::move(vertices), std::move(indices), std::move(textures));

    return model;
}

Model Model::Plane(float width, float depth) {
    const float halfWidth = width * 0.5f;
    const float halfDepth = depth * 0.5f;
    const glm::vec3 normal(0.0f, 1.0f, 0.0f);
    const glm::vec3 tangent(1.0f, 0.0f, 0.0f);
    std::vector<Vertex> vertices = {
        {{-halfWidth, 0.0f,  halfDepth}, normal, {0.0f, 0.0f}, tangent},
        {{ halfWidth, 0.0f,  halfDepth}, normal, {1.0f, 0.0f}, tangent},
        {{ halfWidth, 0.0f, -halfDepth}, normal, {1.0f, 1.0f}, tangent},
        {{-halfWidth, 0.0f, -halfDepth}, normal, {0.0f, 1.0f}, tangent},
    };

    Model model;
    model.minPosition = glm::vec3(-halfWidth, 0.0f, -halfDepth);
    model.maxPosition = glm::vec3(halfWidth, 0.0f, halfDepth);
    model.mMeshes.emplace_back(std::move(vertices), std::vector<unsigned int>{0, 1, 2, 0, 2, 3}, std::vector<Texture>{});
    return model;
}

Model Model::Sphere(int sectorCount, int stackCount, float radius) {
    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    constexpr float pi = 3.14159265358979323846f;
    const float sectorStep = 2.0f * pi / sectorCount;
    const float stackStep = pi / stackCount;

    for (int stack = 0; stack <= stackCount; ++stack) {
        const float stackAngle = pi / 2.0f - stack * stackStep;
        const float xy = radius * std::cos(stackAngle);
        const float z = radius * std::sin(stackAngle);

        for (int sector = 0; sector <= sectorCount; ++sector) {
            const float sectorAngle = sector * sectorStep;
            const float x = xy * std::cos(sectorAngle);
            const float y = xy * std::sin(sectorAngle);
            vertices.push_back({
                { x, y, z },
                { x / radius, y / radius, z / radius },
                { static_cast<float>(sector) / sectorCount, static_cast<float>(stack) / stackCount },
                { 0.0f, 0.0f, 0.0f }
            });
        }
    }

    const int stride = sectorCount + 1;
    for (int stack = 0; stack < stackCount; ++stack) {
        for (int sector = 0; sector < sectorCount; ++sector) {
            const unsigned int first = stack * stride + sector;
            const unsigned int next = first + stride;
            if (stack != 0) indices.insert(indices.end(), { first, next, first + 1 });
            if (stack != stackCount - 1) indices.insert(indices.end(), { first + 1, next, next + 1 });
        }
    }

    Model model;
    model.mMeshes.emplace_back(std::move(vertices), std::move(indices), std::vector<Texture>{});
    return model;
}

Model Model::Terrain(const char* heightTexPath, float width, float depth, float heightScale, std::vector<Texture> textures)
{
    if (width <= 0.0f || depth <= 0.0f || heightScale < 0.0f)
        throw std::runtime_error("Invalid terrain dimensions.");

    int columns = 0, rows = 0, channels = 0;
    stbi_us* heights = stbi_load_16(heightTexPath, &columns, &rows, &channels, 1);

    if (!heights || columns < 2 || rows < 2) {
        stbi_image_free(heights);
        throw std::runtime_error("Failed to load terrain heightmap.");
    }

    std::vector<Vertex> vertices(static_cast<size_t>(columns) * rows);
    std::vector<unsigned int> indices;
    indices.reserve(static_cast<size_t>(columns - 1) * (rows - 1) * 6);

    // Generate one vertex per pixel, with the Y-axis representing height.
    size_t centerIndex = static_cast<size_t>(rows / 2) * columns + columns / 2;
    float centerHeight = heights[centerIndex] / 65535.0f * heightScale;
    for (int z = 0; z < rows; ++z) {
        for (int x = 0; x < columns; ++x) {
            size_t index = static_cast<size_t>(z) * columns + x;
            float u = static_cast<float>(x) / (columns - 1);
            float v = static_cast<float>(z) / (rows - 1);
            float height = heights[index] / 65535.0f * heightScale - centerHeight;

            vertices[index].Position = glm::vec3((u - 0.5f) * width, height, (v - 0.5f) * depth);
            vertices[index].TexCoords = glm::vec2(u, 1.0f - v);
            vertices[index].Normal = glm::vec3(0.0f);
            vertices[index].Tangent = glm::vec3(0.0f);
        }
    }

    stbi_image_free(heights);

    // 每四个相邻顶点组成两个朝上的三角形。
    for (int z = 0; z < rows - 1; ++z) {
        for (int x = 0; x < columns - 1; ++x) {
            unsigned int a = static_cast<unsigned int>(static_cast<size_t>(z) * columns + x);
            unsigned int b = a + 1, c = a + columns, d = c + 1;

            indices.insert(indices.end(), { a, c, b, b, c, d });
        }
    }

    // 累加相邻三角形的法线，得到平滑地形。
    for (size_t i = 0; i < indices.size(); i += 3) {
        Vertex& a = vertices[indices[i]];
        Vertex& b = vertices[indices[i + 1]];
        Vertex& c = vertices[indices[i + 2]];

        glm::vec3 normal = glm::cross(b.Position - a.Position, c.Position - a.Position);
        a.Normal += normal;
        b.Normal += normal;
        c.Normal += normal;
    }

    // 根据横向地形变化计算切线，并使其垂直于法线。
    for (int z = 0; z < rows; ++z) {
        for (int x = 0; x < columns; ++x) {
            size_t row = static_cast<size_t>(z) * columns;
            Vertex& vertex = vertices[row + x];

            int left = std::max(x - 1, 0), right = std::min(x + 1, columns - 1);
            glm::vec3 tangent = vertices[row + right].Position - vertices[row + left].Position;

            vertex.Normal = glm::normalize(vertex.Normal);
            vertex.Tangent = glm::normalize(tangent - vertex.Normal * glm::dot(vertex.Normal, tangent));
        }
    }

    Model model;
    model.mMeshes.emplace_back(std::move(vertices), std::move(indices), std::move(textures));
    model.mMeshes.back().FillMissingTextures();

    return model;
}

void Model::DrawGeometry(bool skipFloodGlass)
{
    for (unsigned int i = 0; i < mMeshes.size(); i++) {
        if (skipFloodGlass && mMeshes[i].IsFloodGlass()) continue;
        mMeshes[i].Draw();
    }
}

void Model::DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle overrideMaterialUbo)
{
    for (unsigned int i = 0; i < mMeshes.size(); i++)
        mMeshes[i].DrawPBR(cmd, overrideMaterialUbo);
}

void Model::DrawShadow(rhi::RHICommandList& cmd, const glm::mat4& modelMatrix)
{
    for (unsigned int i = 0; i < mMeshes.size(); i++) {
        ShadowPushData push{};
        push.model = modelMatrix;
        push.isFloodGlass = mMeshes[i].IsFloodGlass() ? 1 : 0;
        cmd.PushConstants(rhi::ShaderStage::Vertex, &push, sizeof(push));
        mMeshes[i].Draw();
    }
}

void Model::FlattenArea(const glm::vec2& center, float height, float radius, float transitionWidth)
{
    if (radius <= 0.0f || transitionWidth < 0.0f) return;
    minPosition = glm::vec3(std::numeric_limits<float>::max());
    maxPosition = glm::vec3(std::numeric_limits<float>::lowest());
    for (auto& mesh : mMeshes) {
        const auto bounds = mesh.FlattenArea(center, height, radius, transitionWidth);
        minPosition = glm::min(minPosition, bounds.first);
        maxPosition = glm::max(maxPosition, bounds.second);
    }
}

void Model::preloadEmbeddedTextures(const aiScene* scene)
{
    if (!scene || scene->mNumMaterials == 0) return;

    struct EmbeddedJob {
        std::string name;
        const aiTexture* texture = nullptr;
    };

    std::unordered_set<std::string> seenNames;
    std::vector<EmbeddedJob> jobs;

    constexpr aiTextureType kMaterialTypes[] = {
        aiTextureType_BASE_COLOR,
        aiTextureType_NORMALS,
        aiTextureType_DIFFUSE_ROUGHNESS,
        aiTextureType_AMBIENT_OCCLUSION,
        aiTextureType_LIGHTMAP,
        aiTextureType_EMISSIVE
    };

    for (unsigned int m = 0; m < scene->mNumMaterials; ++m) {
        aiMaterial* mat = scene->mMaterials[m];
        if (!mat) continue;
        for (aiTextureType type : kMaterialTypes) {
            if (mat->GetTextureCount(type) == 0) continue;
            aiString name;
            mat->GetTexture(type, 0, &name);
            const char* cName = name.C_Str();
            if (!cName || *cName == '\0') continue;
            if (!seenNames.insert(cName).second) continue;
            if (const aiTexture* embedded = scene->GetEmbeddedTexture(cName)) {
                jobs.push_back({ cName, embedded });
            }
        }
    }

    if (jobs.empty()) return;

    const auto decodeStart = std::chrono::steady_clock::now();

    // Must be set once on main thread before spawning worker threads (stb_image global state)
    Texture::SetFlipVerticallyOnLoad(false);

    const unsigned int hwThreads = std::thread::hardware_concurrency();
    const std::size_t maxWorkers = std::clamp<std::size_t>(hwThreads == 0 ? 4u : hwThreads, 1u, 8u);
    constexpr std::size_t kBatchSize = 16;

    textures_loaded.reserve(textures_loaded.size() + jobs.size());

    for (std::size_t batchBegin = 0; batchBegin < jobs.size(); batchBegin += kBatchSize) {
        const std::size_t batchEnd = std::min(batchBegin + kBatchSize, jobs.size());
        const std::size_t batchCount = batchEnd - batchBegin;
        std::vector<Texture::DecodedImage> decodedBatch(batchCount);

        const std::size_t workerCount = std::min(maxWorkers, batchCount);
        if (workerCount <= 1) {
            for (std::size_t i = 0; i < batchCount; ++i) {
                decodedBatch[i] = Texture::DecodeEmbeddedToMemory(*jobs[batchBegin + i].texture);
            }
        } else {
            std::atomic<std::size_t> nextIndex{ 0 };
            std::vector<std::thread> workers;
            workers.reserve(workerCount);
            for (std::size_t w = 0; w < workerCount; ++w) {
                workers.emplace_back([&]() {
                    while (true) {
                        const std::size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
                        if (idx >= batchCount) break;
                        decodedBatch[idx] = Texture::DecodeEmbeddedToMemory(*jobs[batchBegin + idx].texture);
                    }
                });
            }
            for (auto& worker : workers) {
                worker.join();
            }
        }

        // Upload decoded RGBA pixels on the main (OpenGL) thread and immediately free CPU buffers
        for (std::size_t i = 0; i < batchCount; ++i) {
            const std::string& texName = jobs[batchBegin + i].name;
            rhi::TextureHandle handle{};
            if (Texture::UploadDecoded2DRHI(handle, decodedBatch[i], texName.c_str())) {
                textures_loaded.emplace_back(handle, "embedded", aiString(texName));
            } else {
                LOG_ERROR("Failed to decode/upload embedded model texture '{}'", texName);
            }
            decodedBatch[i].Reset();
        }
    }

    const double elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - decodeStart
    ).count();
    LOG_INFO("Preloaded {} embedded textures in {:.1f} ms ({} threads)", jobs.size(), elapsedMs, maxWorkers);
}

std::vector<Texture> Model::loadMaterialTextures(aiMaterial* mat, const aiScene* scene, aiTextureType type, std::string typeName)
{
    std::vector<Texture> textures;
    // The current material shader uses one texture per semantic.
    if (mat->GetTextureCount(type) == 0) return textures;
    aiString name;
    mat->GetTexture(type, 0, &name);
    for (const auto& cached : textures_loaded) {
        if (std::strcmp(cached.GetTexName().C_Str(), name.C_Str()) == 0) {
            // Reuse pixels while preserving the requested material semantic.
            textures.emplace_back(cached.GetHandle(), typeName, name);
            return textures;
        }
    }
    const aiTexture* embedded = scene->GetEmbeddedTexture(name.C_Str());
    LOG_INFO("Loading model texture '{}' ({})", name.C_Str(), embedded ? "embedded" : "file");
    Texture texture(name, directory, typeName, embedded);
    textures.push_back(texture);
    textures_loaded.push_back(texture);
    return textures;
}


Mesh Model::processMesh(aiMesh* mesh, const aiScene* scene, const ModelLoadOptions& options)
{
    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    std::vector<Texture> textures;
    PBRMaterial pbrMaterial;

    vertices.reserve(mesh->mNumVertices);
    indices.reserve(static_cast<std::size_t>(mesh->mNumFaces) * 3);

    const bool hasNormals = (mesh->mNormals != nullptr);
    const bool hasTexCoords = (mesh->mTextureCoords[0] != nullptr);
    const bool hasTangents = options.computeTangents && (mesh->mTangents != nullptr);
    const bool hasBitangents = hasTangents && (mesh->mBitangents != nullptr);

    // vao vertex processing
    for (unsigned int i = 0; i < mesh->mNumVertices; i++)
    {
        Vertex vertex{};
        vertex.Position = { mesh->mVertices[i].x, mesh->mVertices[i].y, mesh->mVertices[i].z };

        minPosition = glm::min(minPosition, vertex.Position);
        maxPosition = glm::max(maxPosition, vertex.Position);

        if (hasNormals) {
            vertex.Normal = { mesh->mNormals[i].x, mesh->mNormals[i].y, mesh->mNormals[i].z };
        } else {
            vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
        }

        if (hasTexCoords) {
            vertex.TexCoords = { mesh->mTextureCoords[0][i].x, mesh->mTextureCoords[0][i].y };
        } else {
            vertex.TexCoords = glm::vec2(0.0f, 0.0f);
        }

        if (options.computeTangents) {
            if (hasTangents) {
                vertex.Tangent = { mesh->mTangents[i].x, mesh->mTangents[i].y, mesh->mTangents[i].z };
                if (hasBitangents) {
                    const glm::vec3 bitangent(mesh->mBitangents[i].x, mesh->mBitangents[i].y, mesh->mBitangents[i].z);
                    vertex.TangentSign = glm::dot(glm::cross(vertex.Normal, vertex.Tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
                }
            } else {
                const glm::vec3 reference = std::abs(vertex.Normal.y) < 0.999f
                    ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
                vertex.Tangent = glm::normalize(glm::cross(reference, vertex.Normal));
            }
        } else {
            vertex.Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
            vertex.TangentSign = 1.0f;
        }

        vertices.push_back(vertex);
    }

    // ebo indices processing
    for (unsigned int i = 0; i < mesh->mNumFaces; i++)
    {
        const aiFace& face = mesh->mFaces[i];
        for (unsigned int j = 0; j < face.mNumIndices; j++) {
            indices.push_back(face.mIndices[j]);
        }
    }

    // Fallback smooth normal computation if mesh lacked normals and Assimp GenSmoothNormals was skipped
    if (!hasNormals && indices.size() >= 3) {
        std::vector<glm::vec3> accNormals(vertices.size(), glm::vec3(0.0f));
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const unsigned int a = indices[i];
            const unsigned int b = indices[i + 1];
            const unsigned int c = indices[i + 2];
            const glm::vec3 n = glm::cross(vertices[b].Position - vertices[a].Position, vertices[c].Position - vertices[a].Position);
            accNormals[a] += n;
            accNormals[b] += n;
            accNormals[c] += n;
        }
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const float len2 = glm::dot(accNormals[i], accNormals[i]);
            vertices[i].Normal = (len2 > 1e-12f) ? (accNormals[i] * glm::inversesqrt(len2)) : glm::vec3(0.0f, 1.0f, 0.0f);
        }
    }

    // material processing
    if (options.loadMaterials && mesh->mMaterialIndex >= 0)
    {
        aiMaterial* material = scene->mMaterials[mesh->mMaterialIndex];

        const aiString materialName = material->GetName();
        pbrMaterial.isFloodLight = std::strcmp(materialName.C_Str(), "flood_lights") == 0;
        pbrMaterial.isFloodGlass = std::strcmp(materialName.C_Str(), "flood_lights_glass") == 0;

        aiColor4D baseColor(1.0f, 1.0f, 1.0f, 1.0f);
        if (material->Get(AI_MATKEY_BASE_COLOR, baseColor) == AI_SUCCESS)
            pbrMaterial.baseColorFactor = glm::vec3(baseColor.r, baseColor.g, baseColor.b);
        material->Get(AI_MATKEY_ROUGHNESS_FACTOR, pbrMaterial.roughnessFactor);
        material->Get(AI_MATKEY_METALLIC_FACTOR, pbrMaterial.metallicFactor);
        aiColor3D emissive(0.0f, 0.0f, 0.0f);
        material->Get(AI_MATKEY_COLOR_EMISSIVE, emissive);
        pbrMaterial.emissiveFactor = glm::vec3(emissive.r, emissive.g, emissive.b);
        material->Get(AI_MATKEY_EMISSIVE_INTENSITY, pbrMaterial.emissiveStrength);
        material->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS, 0), pbrMaterial.normalScale);
        material->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0), pbrMaterial.occlusionStrength);

        std::vector<Texture> albedoMaps = loadMaterialTextures(material, scene, aiTextureType_BASE_COLOR, "albedo");
        textures.insert(textures.end(), albedoMaps.begin(), albedoMaps.end());

        std::vector<Texture> normalMaps = loadMaterialTextures(material, scene, aiTextureType_NORMALS, "normal");
        textures.insert(textures.end(), normalMaps.begin(), normalMaps.end());

        std::vector<Texture> roughnessMap = loadMaterialTextures(material, scene, aiTextureType_DIFFUSE_ROUGHNESS, "arm");
        textures.insert(textures.end(), roughnessMap.begin(), roughnessMap.end());

        std::vector<Texture> occlusionMaps = loadMaterialTextures(material, scene, aiTextureType_AMBIENT_OCCLUSION, "occlusion");
        if (occlusionMaps.empty())
            occlusionMaps = loadMaterialTextures(material, scene, aiTextureType_LIGHTMAP, "occlusion");
        textures.insert(textures.end(), occlusionMaps.begin(), occlusionMaps.end());

        std::vector<Texture> emissiveMap = loadMaterialTextures(material, scene, aiTextureType_EMISSIVE, "emissive");
        textures.insert(textures.end(), emissiveMap.begin(), emissiveMap.end());
    }
    return Mesh(vertices, indices, std::move(textures), pbrMaterial);
}

void Model::processNode(aiNode* node, const aiScene* scene, const ModelLoadOptions& options)
{
    for (unsigned int i = 0; i < node->mNumMeshes; i++)
    {
        aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
        Mesh processed_mesh = processMesh(mesh, scene, options);
        if (options.loadMaterials) {
            processed_mesh.FillMissingTextures();
        }
        this->mMeshes.push_back(std::move(processed_mesh));
    }

    for (unsigned int i = 0; i < node->mNumChildren; i++)
    {
        processNode(node->mChildren[i], scene, options);
    }
}

Model::Model(const char* modelPath, const ModelLoadOptions& options)
{
    const auto loadStart = std::chrono::steady_clock::now();
    const std::string path = modelPath;
    Assimp::Importer import;

    unsigned int importFlags = aiProcess_Triangulate | aiProcess_FlipUVs | aiProcess_PreTransformVertices;
    if (options.generateSmoothNormals) importFlags |= aiProcess_GenSmoothNormals;
    if (options.computeTangents)       importFlags |= aiProcess_CalcTangentSpace;

    const aiScene* scene = import.ReadFile(path, importFlags);

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
    {
        LOG_ERROR(import.GetErrorString());
        return;
    }

    const double assimpMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - loadStart
    ).count();
    directory = path.substr(0, path.find_last_of('/'));

    if (options.loadMaterials) {
        preloadEmbeddedTextures(scene);
    }

    mMeshes.reserve(scene->mNumMeshes);
    processNode(scene->mRootNode, scene, options);

    const double totalMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - loadStart
    ).count();
    LOG_INFO("Model loaded: {}, meshes: {} (assimp {:.1f} ms, total {:.1f} ms)", path, scene->mNumMeshes, assimpMs, totalMs);
}
