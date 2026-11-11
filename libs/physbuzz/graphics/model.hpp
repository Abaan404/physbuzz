#pragma once

#include "../resources/registry.hpp"
#include "descriptors/texture.hpp"
#include "material.hpp"
#include "mesh.hpp"
#include "skeleton.hpp"
#include <assimp/scene.h>
#include <filesystem>

namespace Physbuzz {

enum class TextureType {
    Albedo,
    Normal,
    Metallic,
    Roughness,
    Emission,
    AmbientOcclusion,
    Unknown,
};

class Model {
  public:
    struct Vertex {
        glm::vec3 position;
        glm::vec3 normal;
        glm::vec3 tangent;
        glm::vec2 texCoord0;

        static VertexDescription Description;
    };

    struct Info {
        Resource<Mesh> mesh;
        Resource<Skeleton> skeleton;

        std::vector<Resource<Material>> materials;
        std::vector<std::size_t> submeshMaterialIndices;
    };

    struct TextureResult {
        Texture::Info info;
        std::filesystem::path path;
    };

    struct MaterialResult {
        std::unordered_map<TextureType, TextureResult> textures;

        float albedoFactor;
        float metallicFactor;
        float roughnessFactor;
    };

    struct MeshResult {
        Mesh::Info meshInfo;
        Skeleton::Info skeletonInfo;
        std::vector<std::size_t> submeshMaterialIndices;

        Geometry<Vertex> geometry;
        std::vector<Skeleton::VertexSkin> skins;
    };

    struct Result {
        MeshResult mesh;
        std::vector<MaterialResult> materials;
    };

    Model(const Info &info);

    std::optional<Result> load(const std::filesystem::path &path, TransferBatch &batch, bool flipUVs = false);

    const Info &getInfo() const;

  private:
    struct JointResult {
        int id;
        glm::mat4 offset;
    };

    struct SubMeshResult {
        std::uint32_t submeshIdx;
        std::uint32_t materialIdx;

        AABB bounding;
        glm::mat4 transform;

        std::vector<Vertex> vertices;
        std::vector<Index> indices;

        std::vector<Skeleton::VertexSkin> skins;
    };

    Info m_Info;

    int m_JointCounter = 0;
    std::unordered_map<std::string, JointResult> m_JointsByName;

    MaterialResult processMaterial(const aiMaterial *aimaterial);
    MeshResult processMesh(const aiNode *ainode, const aiScene *aiscene);
    SubMeshResult processSubMesh(const aiMesh *aimesh);
};

} // namespace Physbuzz
