#include "batch.hpp"

#include "../graphics/descriptors/dynamic.hpp"
#include "../graphics/material.hpp"
#include "../graphics/mesh.hpp"
#include "../graphics/model.hpp"
#include "../graphics/pipeline.hpp"
#include <format>
#include <glm/gtc/matrix_inverse.hpp>
#include <tracy/Tracy.hpp>

namespace Physbuzz {

RenderBatch::RenderBatch(const Info &info)
    : m_Info(info) {}

bool RenderBatch::build(const std::vector<Renderable> &renderables) {
    auto instance = ResourceRegistry<DynamicBuffer>::insert(
        std::format("{}instance", m_Info.resourceNamePrefix),
        {{
            .type = DynamicBuffer::Type::Structured,
        }},
        sizeof(InstanceData));

    if (!instance) {
        return false;
    }

    auto indirect = ResourceRegistry<DynamicBuffer>::insert(
        std::format("{}indirect", m_Info.resourceNamePrefix),
        {{
            .type = DynamicBuffer::Type::Indirect,
        }},
        sizeof(vk::DrawIndexedIndirectCommand));

    if (!indirect) {
        return false;
    }

    m_Instance = std::move(*instance);
    m_Indirect = std::move(*indirect);

    m_RenderNode = {
        .description = {
            .buffers = {
                .output = {
                    {
                        m_Instance,
                        {
                            .stage = RenderNode::Stage::Transfer,
                        },
                    },
                    {
                        m_Indirect,
                        {
                            .stage = RenderNode::Stage::Transfer,
                        },
                    },
                },
            },
        },
        .runtimeDescription = {
            .buffers = {
                .input = {
                    {
                        "builtin/animated_meshes",
                        {
                            {
                                .type = DynamicBuffer::Type::Structured,
                            },
                            {
                                .stage = RenderNode::Stage::Transfer,
                            },
                        },
                    },
                },
            },
        },
        .runtimeAssociate = [this, &renderables]() {
            ZoneScopedN("BatchGenerator/RuntimeAssociate");

            std::vector<const DynamicBuffer *> animatedMeshes;
            animatedMeshes.reserve(renderables.size());

            for (const auto &renderable : renderables) {
                if (renderable.animatedMesh.exists()) {
                    animatedMeshes.emplace_back(&renderable.animatedMesh.get());
                }
            }

            return RenderNode::RuntimeAssociations{
                .buffers = {
                    {
                        "builtin/animated_meshes",
                        std::move(animatedMeshes),
                    },
                },
            };
        },
        .prepare = [this, &renderables](const RenderContext &context) {
            ZoneScopedN("BatchGenerator/Prepare");

            std::size_t instanceBufferCount = 0;

            std::unordered_map<const Buffer *, std::tuple<const Mesh::Info *, std::vector<std::size_t>>> meshes;

            for (std::size_t i = 0; i < renderables.size(); i++) {
                const Renderable &renderable = renderables[i];

                Resource<Mesh> mesh = renderable.model->getInfo().mesh;

                const Buffer *buffer = nullptr;
                const Mesh::Info &meshInfo = mesh->getInfo();

                // TODO use cpp23 transfrom().value_or()
                if (renderable.animatedMesh.exists()) {
                    buffer = &renderable.animatedMesh->getData(context.frameInFlight).buffer;
                } else {
                    buffer = &mesh->getBuffer();
                }

                auto &[_, instances] = meshes.try_emplace(buffer, &meshInfo, std::vector<std::size_t>{}).first->second;
                instances.emplace_back(i);

                instanceBufferCount += meshInfo.submeshes.size();
            }

            std::size_t indirectBufferCount = 0;
            for (const auto &[_, entry] : meshes) {
                auto [meshInfo, _1] = entry;
                indirectBufferCount += meshInfo->submeshes.size();
            }

            m_InstanceObjects.clear();
            m_InstanceObjects.reserve(instanceBufferCount);

            m_InstanceBuffer.clear();
            m_InstanceBuffer.reserve(instanceBufferCount);

            m_IndirectBuffer.clear();
            m_IndirectBuffer.reserve(indirectBufferCount);

            m_IndirectMeshes.clear();
            m_IndirectMeshes.reserve(meshes.size());

            std::size_t meshOffset = 0;
            std::size_t indirectOffset = 0;

            // prepare buffers for execution
            for (const auto &[buffer, list] : meshes) {
                auto [meshInfo, instances] = list;

                std::uint32_t instanceCount = instances.size();
                std::size_t submeshCount = meshInfo->submeshes.size();

                // calculate each submeshes draw calls and store them
                for (std::size_t submeshIdx = 0; submeshIdx < submeshCount; submeshIdx++) {
                    const Mesh::SubMesh &submesh = meshInfo->submeshes[submeshIdx];

                    // use the firstInstance to lookup the correct object data in the buffer
                    std::uint32_t firstInstance = submeshIdx * instanceCount + meshOffset;

                    m_IndirectBuffer.emplace_back<vk::DrawIndexedIndirectCommand>({
                        .indexCount = submesh.indexCount,
                        .instanceCount = instanceCount,
                        .firstIndex = submesh.firstIndex,
                        .vertexOffset = submesh.vertexOffset,
                        .firstInstance = firstInstance,
                    });
                }

                // store as planar SoA so all index information can be stored in baseInstance during draw
                for (const auto &instance : instances) {
                    const Renderable &renderable = renderables[instance];

                    const Model::Info &modelInfo = renderable.model->getInfo();
                    const Skeleton::Info &skeletonInfo = modelInfo.skeleton->getInfo();

                    std::fill_n(std::back_inserter(m_InstanceObjects), submeshCount, instance);

                    for (std::size_t submeshIdx = 0; submeshIdx < submeshCount; submeshIdx++) {
                        const Mesh::SubMesh &submesh = meshInfo->submeshes[submeshIdx];

                        const glm::mat4 &transform = renderable.transform->getModel() * skeletonInfo.nodes[submesh.nodeIndex].transform;
                        const glm::mat4 &normalTransform = renderable.transform->getNormal() * skeletonInfo.nodes[submesh.nodeIndex].normalTransform;

                        const AABB::Info &aabb = submesh.bounding.withTransform(*renderable.transform).getInfo();

                        // equivalent to instanceIdx + (submeshIdx * instanceCount + meshOffset) (aka firstInstance)
                        m_InstanceBuffer.emplace_back<InstanceData>({
                            .model = transform,
                            .normal = normalTransform,
                            .materialIdx = context.materialAllocator->query(modelInfo.materials[modelInfo.submeshMaterialIndices[submeshIdx]]),
                            .bounding = {
                                .min = aabb.min,
                                .max = aabb.max,
                            },
                        });
                    }
                }

                // mesh has been evaluated, own this resource ref for execute()
                m_IndirectMeshes.emplace_back(std::make_tuple(buffer, meshInfo, indirectOffset));

                meshOffset += instanceCount * submeshCount;
                indirectOffset += submeshCount;
            }

            std::size_t requiredInstanceSize = instanceBufferCount * sizeof(InstanceData);
            if (m_Instance->getSize(context.frameInFlight) < requiredInstanceSize) {
                m_Instance->rebuild(context, requiredInstanceSize);
            }

            std::size_t requiredIndirectSize = indirectBufferCount * sizeof(vk::DrawIndexedIndirectCommand);
            if (m_Indirect->getSize(context.frameInFlight) < requiredIndirectSize) {
                m_Indirect->rebuild(context, requiredIndirectSize);
            }
        },
        .execute = [this](const RenderContext &context) {
            ZoneScopedN("BatchGenerator/Execute");
            TracyVkZone(context.tracy, context.command, "BatchGenerator");

            m_Indirect->update(context, std::as_bytes(std::span(m_IndirectBuffer)), 0);
            m_Instance->update(context, m_InstanceBuffer);
        },
    };

    return true;
}

bool RenderBatch::destroy() {
    m_IndirectMeshes.clear();
    m_InstanceBuffer.clear();
    m_IndirectBuffer.clear();

    return true;
}

void RenderBatch::draw(const RenderContext &context) const {
    draw(context, m_Indirect, 0);
}

void RenderBatch::draw(const RenderContext &context, const Resource<DynamicBuffer> &indirect, std::uint64_t offset) const {
    ZoneScopedN("BatchGenerator/Draw");

    for (const auto &[buffer, meshInfo, indirectOffset] : m_IndirectMeshes) {
        std::uint64_t vertexSize = meshInfo->vertexCount * sizeof(std::byte) * meshInfo->description->getInfo().size;

        context.command.bindVertexBuffers(0, buffer->getData().buffer, {0});
        context.command.bindIndexBuffer(buffer->getData().buffer, vertexSize, vk::IndexType::eUint32);

        context.command.drawIndexedIndirect(
            indirect->getData(context.frameInFlight).buffer.getData().buffer,
            indirectOffset * sizeof(vk::DrawIndexedIndirectCommand) + offset,
            meshInfo->submeshes.size(),
            sizeof(vk::DrawIndexedIndirectCommand));
    }
}

const Resource<DynamicBuffer> &RenderBatch::getInstanceBuffer() const {
    return m_Instance;
}

const Resource<DynamicBuffer> &RenderBatch::getIndirectBuffer() const {
    return m_Indirect;
}

const std::vector<std::size_t> &RenderBatch::getInstanceObjects() const {
    return m_InstanceObjects;
}

const std::vector<RenderBatch::InstanceData> &RenderBatch::getInstanceData() const {
    return m_InstanceBuffer;
}

const RenderNode &RenderBatch::getRenderNode() const {
    return m_RenderNode;
}

const RenderBatch::Info &RenderBatch::getInfo() const {
    return m_Info;
}

std::size_t RenderBatch::getObjectCount(std::uint32_t frameInFlight) const {
    return m_Instance->getSize(frameInFlight) / sizeof(RenderBatch::InstanceData);
}

std::size_t RenderBatch::getDrawCount(std::uint32_t frameInFlight) const {
    return m_Indirect->getSize(frameInFlight) / sizeof(vk::DrawIndexedIndirectCommand);
}

} // namespace Physbuzz
