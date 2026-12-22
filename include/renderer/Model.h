#pragma once

#include <limits>
#include <string>
#include <vector>

#include "renderer/Mesh.h"

struct aiMaterial;
struct aiNode;
struct aiScene;
struct aiMesh;

enum aiTextureType : int;

struct ModelLoadOptions
{
    bool computeTangents = true;
    bool generateSmoothNormals = true;
    bool loadMaterials = true;
};

class Model
{
public:
    Model() = default;
    Model(const char* path, const ModelLoadOptions& options = {});
    static Model Cube();
    static Model Plane(float width, float depth);
    static Model Sphere(int sectorCount = 36, int stackCount = 18, float radius = 0.5f);
    static Model Terrain(const char* heightTexPath, float width, float depth, float heightScale, std::vector<Texture> textures);

    glm::vec3 GetSize() const { return maxPosition - minPosition; }
    glm::vec3 GetCenter() const { return (minPosition + maxPosition) * 0.5f; }

    void DrawGeometry(bool skipFloodGlass = false);
    void DrawPBR(rhi::RHICommandList& cmd, rhi::BufferHandle overrideMaterialUbo = {});
    void DrawShadow(rhi::RHICommandList& cmd, const glm::mat4& modelMatrix);
    void FlattenArea(const glm::vec2& center, float height, float radius, float transitionWidth);

private:
    std::vector<Mesh> mMeshes;
    std::string directory;

    void preloadEmbeddedTextures(const aiScene* scene);
    std::vector<Texture> loadMaterialTextures(aiMaterial* mat, const aiScene* scene, aiTextureType type, std::string typeName);
    void processNode(aiNode* node, const aiScene* scene, const ModelLoadOptions& options);
    Mesh processMesh(aiMesh* mesh, const aiScene* scene, const ModelLoadOptions& options);

    glm::vec3 minPosition = glm::vec3(std::numeric_limits<float>::max());
    glm::vec3 maxPosition = glm::vec3(std::numeric_limits<float>::lowest());

    std::vector<Texture> textures_loaded;
};
