#include "model.hpp"

#include "../io/image.hpp"
#include "../io/logging.hpp"
#include "material.hpp"
#include "transfer.hpp"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <tracy/Tracy.hpp>

namespace Physbuzz {

VertexDescription Model::Vertex::Description = {{
    .attributes = {
        {
            .format = VertexDescription::Format::eR32G32B32Sfloat,
            .size = sizeof(Vertex::position) / sizeof(decltype(Vertex::position)::value_type),
            .offset = offsetof(Vertex, position),
        },
        {
            .format = VertexDescription::Format::eR32G32B32Sfloat,
            .size = sizeof(Vertex::normal) / sizeof(decltype(Vertex::normal)::value_type),
            .offset = offsetof(Vertex, normal),
        },
        {
            .format = VertexDescription::Format::eR32G32B32Sfloat,
            .size = sizeof(Vertex::tangent) / sizeof(decltype(Vertex::tangent)::value_type),
            .offset = offsetof(Vertex, tangent),
        },
        {
            .format = VertexDescription::Format::eR32G32Sfloat,
            .size = sizeof(Vertex::texCoord0) / sizeof(decltype(Vertex::texCoord0)::value_type),
            .offset = offsetof(Vertex, texCoord0),
        },
    },
    .size = sizeof(Vertex),
}};

Model::Model(const Info &info)
    : m_Info(info) {}

std::optional<Model::Result> Model::load(const std::filesystem::path &path, TransferBatch &batch, bool flipUVs) {
    ZoneScopedN("Model/Load");
    ZoneText(path.string().c_str(), path.string().size());

    Result result;

    m_Info = {
        .mesh = {},
        .materials = {},
        .submeshMaterialIndices = {},
    };

    // if supplied a path, load the model from the filesystem
    Assimp::Importer importer;

    std::uint32_t flags = aiProcess_Triangulate | aiProcess_CalcTangentSpace | aiProcess_LimitBoneWeights;
    static_assert(AI_LMW_MAX_WEIGHTS == sizeof(Skeleton::VertexSkin::joints) / sizeof(decltype(Skeleton::VertexSkin::joints)::value_type));
    static_assert(AI_LMW_MAX_WEIGHTS == sizeof(Skeleton::VertexSkin::weights) / sizeof(decltype(Skeleton::VertexSkin::weights)::value_type));

    if (flipUVs) {
        flags |= aiProcess_FlipUVs;
    }

    const aiScene *aiscene = importer.ReadFile(path, flags);

    if (!aiscene || aiscene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !aiscene->mRootNode) {
        Logger::ERROR("[Model] Could not import model at '{}'.\n[Assimp]: {}", path.string(), importer.GetErrorString());
        return std::nullopt;
    }

    for (std::size_t i = 0; i < aiscene->mNumMaterials; i++) {
        const std::string materialName = std::format("model/{}@{}", i, path.string());

        const MaterialResult &materialResult = result.materials.emplace_back(processMaterial(aiscene->mMaterials[i]));

        Material material;

        for (const auto &[type, texture] : materialResult.textures) {
            std::filesystem::path texturePath = path.parent_path() / texture.path;
            const std::string textureName = std::format("model@{}", texturePath.string());

            // a material can reference the same texture again
            auto textureResource = ResourceRegistry<Texture>::get(textureName);
            if (!textureResource) {
                ImageFile imageFile = {{
                    .files = {{
                        .path = texturePath,
                    }},
                }};

                imageFile.readMeta();

                textureResource = ResourceRegistry<Texture>::insert(
                    textureName,
                    Texture{texture.info},
                    glm::uvec3{imageFile.getData().meta.resolution, 1});

                if (!textureResource) {
                    Logger::ERROR("[Model] Failed to build texture resource {}.", textureName);
                    return std::nullopt;
                }

                if (!(*textureResource)->write(imageFile.getInfo(), batch)) {
                    Logger::ERROR("[Model] Failed to write texture resource {}.", textureName);
                    return std::nullopt;
                }
            }

            material.textures.insert({type, *textureResource});
        }

        auto materialResource = ResourceRegistry<Material>::get(materialName);

        if (!materialResource) {
            materialResource = ResourceRegistry<Material>::insert(materialName, std::move(material));

            if (!materialResource) {
                Logger::ERROR("[Model] Failed to load material resource {}.", materialName);
                return std::nullopt;
            }
        }

        m_Info.materials.emplace_back(*materialResource);
    }

    result.mesh = processMesh(aiscene->mRootNode, aiscene);

    const std::string meshName = std::format("model@{}", path.string());

    auto meshResource = ResourceRegistry<Mesh>::get(meshName);

    if (!meshResource) {
        meshResource = ResourceRegistry<Mesh>::insert(meshName, result.mesh.meshInfo);

        if (!meshResource) {
            Logger::ERROR("[Model] Failed to build mesh resource {}.", meshName);
            return std::nullopt;
        }

        if (!(*meshResource)->write(std::move(result.mesh.geometry), batch)) {
            Logger::ERROR("[Model] Failed to write mesh resource {}.", meshName);
            return std::nullopt;
        }
    }

    const std::string skeletonName = std::format("model/skeleton@{}", path.string());

    auto skeletonResource = ResourceRegistry<Skeleton>::get(skeletonName);

    if (!skeletonResource && aiscene->HasSkeletons()) {
        skeletonResource = ResourceRegistry<Skeleton>::insert(skeletonName, result.mesh.skeletonInfo);

        if (!skeletonResource) {
            Logger::ERROR("[Model] Failed to build mesh resource {}.", meshName);
            return std::nullopt;
        }

        if (!(*skeletonResource)->write(std::move(result.mesh.skinning), batch)) {
            Logger::ERROR("[Model] Failed to write mesh resource {}.", meshName);
            return std::nullopt;
        }
    }

    m_Info.mesh = *meshResource;
    m_Info.submeshMaterialIndices = result.mesh.submeshMaterialIndices;

    return result;
}

const Model::Info &Model::getInfo() const {
    return m_Info;
}

Model::MaterialResult Model::processMaterial(const aiMaterial *aimaterial) {
    ZoneScopedN("Model/ProcessMaterial");

    MaterialResult result;

    for (std::size_t i = 0; i < AI_TEXTURE_TYPE_MAX; i++) {
        aiTextureType type = static_cast<aiTextureType>(i);
        std::uint32_t count = aimaterial->GetTextureCount(type);

        if (count > 0) {
            aiString aiPath;

            for (std::uint32_t i = 0; i < count; ++i) {
                // only fetch the first texture found
                if (aimaterial->GetTexture(type, i, &aiPath) == aiReturn_SUCCESS) {
                    break;
                }
            }

            TextureType typePbz = TextureType::Unknown;

            switch (type) {
            case aiTextureType_BASE_COLOR:
            case aiTextureType_DIFFUSE:
                typePbz = TextureType::Albedo;
                break;

            case aiTextureType_HEIGHT:
            case aiTextureType_NORMALS:
                typePbz = TextureType::Normal;
                break;

            case aiTextureType_METALNESS:
            case aiTextureType_SPECULAR:
            case aiTextureType_SHININESS:
                typePbz = TextureType::Metallic;
                break;

            case aiTextureType_DIFFUSE_ROUGHNESS:
                typePbz = TextureType::Roughness;
                break;

            case aiTextureType_EMISSIVE:
            case aiTextureType_EMISSION_COLOR:
                typePbz = TextureType::Emission;
                break;

            case aiTextureType_AMBIENT_OCCLUSION:
                typePbz = TextureType::AmbientOcclusion;
                break;

            default:
                Logger::WARNING("[MaterialAllocator] Unhandled texture type {}", aiTextureTypeToString(type));
                continue;
            }

            result.textures[typePbz] = {
                .info = {
                    .type = Texture::Type::Dim2D,
                    .sampler = {{Physbuzz::Sampler::Type::Linear}},
                },
                .path = aiPath.C_Str(),
            };
        }
    }

    aimaterial->Get(AI_MATKEY_BASE_COLOR, result.albedoFactor);
    aimaterial->Get(AI_MATKEY_METALLIC_FACTOR, result.metallicFactor);
    aimaterial->Get(AI_MATKEY_ROUGHNESS_FACTOR, result.roughnessFactor);

    return result;
}

Model::MeshResult Model::processMesh(const aiNode *root, const aiScene *aiscene) {
    ZoneScopedN("Model/ProcessNodes");

    std::vector<SubMeshResult> submeshes;

    MeshResult result = {
        .meshInfo = {
            .description = &Vertex::Description,
            .vertexCount = 0,
            .indexCount = 0,
            .submeshes = {},
        },
        .submeshMaterialIndices = {},
        .geometry = {},
    };

    std::vector<std::pair<const aiNode *, glm::mat4>> stack;
    stack.emplace_back(root, glm::transpose(glm::make_mat4(&root->mTransformation.a1)));

    while (!stack.empty()) {
        auto [ainode, transform] = stack.back();
        stack.pop_back();

        result.meshInfo.submeshes.reserve(result.meshInfo.submeshes.size() + ainode->mNumMeshes);

        for (std::size_t i = 0; i < ainode->mNumMeshes; ++i) {
            aiMesh *aimesh = aiscene->mMeshes[ainode->mMeshes[i]];
            SubMeshResult &submesh = submeshes.emplace_back(processSubMesh(aimesh));

            AABB::Info aabb = {};
            for (const auto &vertex : submesh.vertices) {
                aabb.min = glm::min(vertex.position, aabb.min);
                aabb.max = glm::max(vertex.position, aabb.max);
            }

            submesh.bounding = {aabb};
            submesh.submeshIdx = submeshes.size() - 1;

            result.meshInfo.submeshes.emplace_back<Mesh::SubMesh>({
                .bounding = submesh.bounding,
                .transform = transform,
                .normalTransform = glm::inverseTranspose(transform),
                .indexCount = static_cast<std::uint32_t>(submesh.indices.size()),
                .firstIndex = result.meshInfo.indexCount,
                .vertexOffset = static_cast<std::int32_t>(result.meshInfo.vertexCount),
            });

            result.meshInfo.indexCount += submesh.indices.size();
            result.meshInfo.vertexCount += submesh.vertices.size();
        }

        for (std::size_t i = ainode->mNumChildren - 1; i < ainode->mNumChildren; i--) {
            const aiNode *child = ainode->mChildren[i];
            stack.emplace_back(child, transform * glm::transpose(glm::make_mat4(&child->mTransformation.a1)));
        }
    }

    result.geometry.vertices.reserve(result.meshInfo.vertexCount);
    result.geometry.indices.reserve(result.meshInfo.indexCount);

    for (auto &submesh : submeshes) {
        result.submeshMaterialIndices.emplace_back(submesh.materialIdx);

        result.geometry.vertices.insert(result.geometry.vertices.end(), submesh.vertices.begin(), submesh.vertices.end());
        result.geometry.indices.insert(result.geometry.indices.end(), submesh.indices.begin(), submesh.indices.end());
        result.skinning.insert(result.skinning.end(), submesh.skinning.begin(), submesh.skinning.end());
        result.skeletonInfo.jointsByName.merge(std::move(submesh.jointsByName));
    }

    return result;
}

Model::SubMeshResult Model::processSubMesh(const aiMesh *aimesh) {
    ZoneScopedN("Model/ProcessMesh");

    SubMeshResult result = {
        .submeshIdx = {},
        .materialIdx = aimesh->mMaterialIndex,
        .bounding = {},
        .transform = glm::mat4(1.0f),
        .vertices = {},
        .indices = {},
        .skinning = {},
    };

    result.vertices.resize(aimesh->mNumVertices);
    result.indices.resize(aimesh->mNumFaces * 3);
    result.skinning.resize(aimesh->mNumVertices);

    if (aimesh->HasPositions()) {
        for (std::size_t i = 0; i < aimesh->mNumVertices; ++i) {
            result.vertices[i].position = glm::make_vec3(&aimesh->mVertices[i].x);
        }
    }

    if (aimesh->HasNormals()) {
        for (std::size_t i = 0; i < aimesh->mNumVertices; ++i) {
            result.vertices[i].normal = glm::make_vec3(&aimesh->mNormals[i].x);
        }
    }

    if (aimesh->HasTangentsAndBitangents()) {
        for (std::size_t i = 0; i < aimesh->mNumVertices; ++i) {
            result.vertices[i].tangent = glm::make_vec3(&aimesh->mTangents[i].x);
        }
    }

    if (aimesh->HasTextureCoords(0)) {
        for (std::size_t i = 0; i < aimesh->mNumVertices; ++i) {
            result.vertices[i].texCoord0 = glm::make_vec3(&aimesh->mTextureCoords[0][i].x);
        }
    }

    if (aimesh->HasBones()) {
        int counter = 0;

        for (int i = 0; i < aimesh->mNumBones; ++i) {
            aiBone *bone = aimesh->mBones[i];

            int boneId = -1;
            std::string name = bone->mName.C_Str();

            if (!result.jointsByName.contains(name)) {
                result.jointsByName[name] = {
                    .id = counter,
                    .offset = glm::transpose(glm::make_mat4(&bone->mOffsetMatrix.a1)),
                };

                boneId = counter++;
            } else {
                boneId = result.jointsByName[name].id;
            }

            for (std::size_t i = 0; i < bone->mNumWeights; ++i) {
                const aiVertexWeight &weight = bone->mWeights[i];

                Skeleton::VertexSkin &skinning = result.skinning[weight.mVertexId];
                for (int id = 0; id < AI_LMW_MAX_WEIGHTS; ++id) {
                    if (skinning.joints[id] < 0) {
                        skinning.weights[id] = weight.mWeight;
                        skinning.joints[id] = boneId;
                        break;
                    }
                }
            }
        }
    }

    if (aimesh->HasFaces()) {
        for (std::size_t i = 0; i < aimesh->mNumFaces; ++i) {
            aiFace &face = aimesh->mFaces[i];

            PBZ_ASSERT(face.mNumIndices == 3, "[Model] Invalid number of indices in face for model '{}'");

            result.indices[i * 3] = face.mIndices[0];
            result.indices[i * 3 + 1] = face.mIndices[1];
            result.indices[i * 3 + 2] = face.mIndices[2];
        }
    }

    return result;
}

} // namespace Physbuzz
