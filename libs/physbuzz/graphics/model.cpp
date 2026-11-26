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

    if (!aiscene->HasMeshes()) {
        Logger::ERROR("[Model] No mesh found", path.string());
        return std::nullopt;
    }

    m_JointsByName.clear();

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

    {
        const std::string name = std::format("model@{}", path.string());
        auto resource = ResourceRegistry<Mesh>::get(name);

        if (!resource) {
            resource = ResourceRegistry<Mesh>::insert(name, result.mesh.meshInfo);

            if (!resource) {
                Logger::ERROR("[Model] Failed to build mesh resource {}.", name);
                return std::nullopt;
            }

            if (!(*resource)->write(std::move(result.mesh.geometry), batch)) {
                Logger::ERROR("[Model] Failed to write mesh resource {}.", name);
                return std::nullopt;
            }
        }

        m_Info.mesh = *resource;
        m_Info.submeshMaterialIndices = result.mesh.submeshMaterialIndices;
    }

    {
        const std::string name = std::format("model/skeleton@{}", path.string());
        auto resource = ResourceRegistry<Skeleton>::get(name);

        if (!resource) {
            resource = ResourceRegistry<Skeleton>::insert(name, result.mesh.skeletonInfo);

            if (!resource) {
                Logger::ERROR("[Model] Failed to build skeleton resource {}.", name);
                return std::nullopt;
            }

            if (!result.mesh.skins.empty() && !(*resource)->write(std::move(result.mesh.skins), batch)) {
                Logger::WARNING("[Model] Failed to write skeleton skin in resource {}.", name);
            }
        }

        m_Info.skeleton = std::move(*resource);
    }

    for (std::size_t i = 0; i < aiscene->mNumAnimations; i++) {
        const AnimationResult &animationResult = result.animations.emplace_back(processAnimation(aiscene->mAnimations[i], result.mesh.skeletonInfo));

        const std::string name = std::format("model/animation@{}", path.string());
        auto resource = ResourceRegistry<Animation>::get(name);

        if (!resource) {
            resource = ResourceRegistry<Animation>::insert(name, animationResult.animationInfo);

            if (!resource) {
                Logger::ERROR("[Model] Failed to build animation resource {}.", name);
                return std::nullopt;
            }
        }

        m_Info.animations.emplace_back(std::move(*resource));
    }

    return result;
}

const Model::Info &Model::getInfo() const {
    return m_Info;
}

Model::AnimationResult Model::processAnimation(const aiAnimation *aianimation, const Skeleton::Info &skeleton) {
    AnimationResult result;

    result.animationInfo = {
        .name = aianimation->mName.C_Str(),
        .duration = aianimation->mDuration,
        .ticksPerSecond = aianimation->mTicksPerSecond,
    };

    result.animationInfo.channels.reserve(aianimation->mNumChannels);
    result.animationInfo.channelByNodeIdx.assign(skeleton.nodes.size(), -1);

    for (std::size_t i = 0; i < aianimation->mNumChannels; i++) {
        aiNodeAnim *channel = aianimation->mChannels[i];

        std::string boneName = channel->mNodeName.C_Str();
        if (!skeleton.nodeIdxByNames.contains(boneName)) {
            Logger::WARNING("[Model] Animation {} requires non-existent node {}.", result.animationInfo.name, boneName);
            continue;
        }

        Animation::Channel &channelResult = result.animationInfo.channels.emplace_back<Animation::Channel>({
            .node = static_cast<int>(skeleton.nodeIdxByNames.at(boneName)),
        });

        result.animationInfo.channelByNodeIdx[channelResult.node] = result.animationInfo.channels.size() - 1;

        channelResult.positions.reserve(channel->mNumPositionKeys);
        for (const auto &key : std::span(channel->mPositionKeys, channel->mNumPositionKeys)) {
            channelResult.positions.emplace_back(key.mTime, glm::make_vec3(&key.mValue.x));
        }

        channelResult.rotations.reserve(channel->mNumRotationKeys);
        for (const auto &key : std::span(channel->mRotationKeys, channel->mNumRotationKeys)) {
            // make_quat doesnt work since aiQuaternion stores comp as {w x y z}
            channelResult.rotations.emplace_back(key.mTime, glm::quat(key.mValue.w, key.mValue.x, key.mValue.y, key.mValue.z));
        }

        channelResult.scales.reserve(channel->mNumScalingKeys);
        for (const auto &key : std::span(channel->mScalingKeys, channel->mNumScalingKeys)) {
            channelResult.scales.emplace_back(key.mTime, glm::make_vec3(&key.mValue.x));
        }
    }

    return result;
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

    std::vector<std::tuple<int, const aiNode *, glm::mat4>> stack;
    stack.emplace_back(-1, root, glm::transpose(glm::make_mat4(&root->mTransformation.a1)));

    while (!stack.empty()) {
        auto [parent, ainode, transform] = stack.back();
        stack.pop_back();

        std::uint32_t nodeIdx = result.skeletonInfo.nodes.size();
        result.skeletonInfo.nodeIdxByNames[ainode->mName.C_Str()] = nodeIdx;
        result.skeletonInfo.nodes.emplace_back<Skeleton::Node>({
            .parent = parent,
            .joint = -1,
            .transform = transform,
            .normalTransform = glm::inverseTranspose(transform),
        });

        result.meshInfo.submeshes.reserve(result.meshInfo.submeshes.size() + ainode->mNumMeshes);

        for (std::size_t i = 0; i < ainode->mNumMeshes; ++i) {
            aiMesh *aimesh = aiscene->mMeshes[ainode->mMeshes[i]];
            SubMeshResult &submesh = submeshes.emplace_back(processSubMesh(aimesh));

            submesh.submeshIdx = submeshes.size() - 1;

            result.meshInfo.submeshes.emplace_back<Mesh::SubMesh>({
                .bounding = submesh.bounding,
                .nodeIndex = nodeIdx,
                .indexCount = static_cast<std::uint32_t>(submesh.indices.size()),
                .firstIndex = result.meshInfo.indexCount,
                .vertexOffset = static_cast<std::int32_t>(result.meshInfo.vertexCount),
            });

            result.meshInfo.indexCount += submesh.indices.size();
            result.meshInfo.vertexCount += submesh.vertices.size();
        }

        for (std::size_t i = ainode->mNumChildren - 1; i < ainode->mNumChildren; i--) {
            const aiNode *child = ainode->mChildren[i];
            const glm::mat4 childTransform = glm::transpose(glm::make_mat4(&child->mTransformation.a1));

            stack.emplace_back(nodeIdx, child, transform * childTransform);
        }
    }

    result.geometry.vertices.reserve(result.meshInfo.vertexCount);
    result.geometry.indices.reserve(result.meshInfo.indexCount);

    for (auto &submesh : submeshes) {
        result.submeshMaterialIndices.emplace_back(submesh.materialIdx);

        result.geometry.vertices.insert(result.geometry.vertices.end(), submesh.vertices.begin(), submesh.vertices.end());
        result.geometry.indices.insert(result.geometry.indices.end(), submesh.indices.begin(), submesh.indices.end());
        result.skins.insert(result.skins.end(), submesh.skins.begin(), submesh.skins.end());
    }

    result.skeletonInfo.joints.resize(m_JointsByName.size());

    for (const auto &[name, joint] : m_JointsByName) {
        std::size_t idx = result.skeletonInfo.nodeIdxByNames.at(name);
        Skeleton::Node &node = result.skeletonInfo.nodes[idx];

        node.joint = joint.id;
        result.skeletonInfo.jointIdxByName[name] = joint.id;
        result.skeletonInfo.joints[joint.id] = {
            .offset = joint.offset,
        };
    }

    return result;
}

Model::SubMeshResult Model::processSubMesh(const aiMesh *aimesh) {
    ZoneScopedN("Model/ProcessMesh");

    SubMeshResult result = {
        .submeshIdx = {},
        .materialIdx = aimesh->mMaterialIndex,
        .transform = glm::mat4(1.0f),
    };

    result.vertices.resize(aimesh->mNumVertices);
    result.indices.resize(aimesh->mNumFaces * 3);

    if (aimesh->HasPositions()) {
        for (std::size_t i = 0; i < aimesh->mNumVertices; ++i) {
            result.vertices[i].position = glm::make_vec3(&aimesh->mVertices[i].x);
        }

        AABB::Info aabb = {};

        for (const auto &vertex : result.vertices) {
            aabb.min = glm::min(vertex.position, aabb.min);
            aabb.max = glm::max(vertex.position, aabb.max);
        }

        result.bounding = {aabb};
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
            result.vertices[i].texCoord0 = glm::make_vec2(&aimesh->mTextureCoords[0][i].x);
        }
    }

    if (aimesh->HasBones()) {
        result.skins.resize(aimesh->mNumVertices);

        for (const auto *bone : std::span(aimesh->mBones, aimesh->mNumBones)) {
            int boneId = -1;
            std::string name = bone->mName.C_Str();

            if (!m_JointsByName.contains(name)) {
                boneId = static_cast<int>(m_JointsByName.size());

                m_JointsByName[name] = {
                    .id = boneId,
                    .offset = glm::transpose(glm::make_mat4(&bone->mOffsetMatrix.a1)),
                };
            } else {
                boneId = m_JointsByName[name].id;
            }

            for (const auto &weight : std::span(bone->mWeights, bone->mNumWeights)) {
                Skeleton::VertexSkin &skin = result.skins[weight.mVertexId];

                for (int slot = 0; slot < AI_LMW_MAX_WEIGHTS; ++slot) {
                    if (skin.joints[slot] < 0) {
                        skin.weights[slot] = weight.mWeight;
                        skin.joints[slot] = boneId;
                        break;
                    }
                }
            }
        }
    }

    if (aimesh->HasFaces()) {
        for (std::size_t i = 0; i < aimesh->mNumFaces; ++i) {
            aiFace &face = aimesh->mFaces[i];

            PBZ_ASSERT(face.mNumIndices == 3, "[Model] Invalid number of indices in face.");

            result.indices[i * 3] = face.mIndices[0];
            result.indices[i * 3 + 1] = face.mIndices[1];
            result.indices[i * 3 + 2] = face.mIndices[2];
        }
    }

    return result;
}

} // namespace Physbuzz
