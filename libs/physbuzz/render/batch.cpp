#include "batch.hpp"

#include "../graphics/descriptors/dynamic.hpp"
#include "../graphics/material.hpp"
#include "../graphics/mesh.hpp"
#include "../graphics/model.hpp"
#include "../graphics/pipeline.hpp"
#include <format>
#include <glm/gtc/matrix_inverse.hpp>
#include <ranges>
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
        .prepare = [this, &renderables](const RenderContext &context) {
            ZoneScopedN("BatchGenerator/Prepare");

            std::size_t instanceBufferCount = 0;

            // store a map of each mesh to the objects it corresponds to
            std::unordered_map<Resource<Mesh>, std::vector<std::size_t>> meshes;
            for (std::size_t i = 0; i < renderables.size(); i++) {
                const Model::Info &info = renderables[i].model->getInfo();

                meshes[info.mesh].emplace_back(i);
                instanceBufferCount += info.mesh->getInfo().submeshes.size();
            }

            std::size_t indirectBufferCount = 0;
            for (const auto &[mesh, instances] : meshes) {
                indirectBufferCount += mesh->getInfo().submeshes.size();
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
            for (const auto &[mesh, instances] : meshes) {
                std::uint32_t instanceCount = instances.size();
                std::size_t submeshCount = mesh->getInfo().submeshes.size();

                // calculate each submeshes draw calls and store them
                for (std::size_t submeshIdx = 0; submeshIdx < submeshCount; submeshIdx++) {
                    const Mesh::SubMesh &submesh = mesh->getInfo().submeshes[submeshIdx];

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

                    const Model::Info &info = renderable.model->getInfo();
                    const Skeleton::Info &skeletonInfo = info.skeleton->getInfo();

                    std::fill_n(std::back_inserter(m_InstanceObjects), submeshCount, instance);

                    for (std::size_t submeshIdx = 0; submeshIdx < submeshCount; submeshIdx++) {
                        const Mesh::SubMesh &submesh = mesh->getInfo().submeshes[submeshIdx];

                        const glm::mat4 &transform = renderable.transform->getModel() * skeletonInfo.nodes[submesh.nodeIndex].transform;
                        const glm::mat4 &normalTransform = renderable.transform->getNormal() * skeletonInfo.nodes[submesh.nodeIndex].normalTransform;

                        const AABB::Info &aabb = submesh.bounding.withTransform(transform).getInfo();

                        // equivalent to instanceIdx + (submeshIdx * instanceCount + meshOffset) (aka firstInstance)
                        m_InstanceBuffer.emplace_back<InstanceData>({
                            .model = transform,
                            .normal = normalTransform,
                            .materialIdx = context.materialAllocator->query(info.materials[info.submeshMaterialIndices[submeshIdx]]),
                            .bounding = {
                                .min = aabb.min,
                                .max = aabb.max,
                            },
                        });
                    }
                }

                // mesh has been evaluated, own this resource ref for execute()
                m_IndirectMeshes.emplace_back(std::make_tuple(std::move(mesh), indirectOffset));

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
    ZoneScopedN("BatchGenerator/Draw");

    for (const auto &[mesh, indirectOffset] : m_IndirectMeshes) {
        mesh->bind(context);

        context.command.drawIndexedIndirect(
            m_Indirect->getRingData()[context.frameInFlight].buffer.getData().buffer,
            indirectOffset * sizeof(vk::DrawIndexedIndirectCommand),
            mesh->getInfo().submeshes.size(),
            sizeof(vk::DrawIndexedIndirectCommand));
    }
}

void RenderBatch::draw(const RenderContext &context, const Resource<DynamicBuffer> &indirect, std::uint64_t offset) const {
    ZoneScopedN("BatchGenerator/Draw");

    for (const auto &[mesh, indirectOffset] : m_IndirectMeshes) {
        mesh->bind(context);

        context.command.drawIndexedIndirect(
            indirect->getRingData()[context.frameInFlight].buffer.getData().buffer,
            indirectOffset * sizeof(vk::DrawIndexedIndirectCommand) + offset,
            mesh->getInfo().submeshes.size(),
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
