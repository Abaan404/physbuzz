#include "animator.hpp"

#include "../../app/application.hpp"
#include "../../ecs/scene.hpp"
#include "../../graphics/layout.hpp"
#include "../../graphics/pipeline.hpp"
#include <tracy/Tracy.hpp>

namespace Physbuzz {

Animator::Animator(Scene *scene, const Info &info)
    : System<AnimationComponent, RenderComponent>(scene),
      m_Info(info) {}

bool Animator::build() {
    bool success = true;

    success &= buildResources();

    m_Graph.add(
        std::format("{}/joint_matrices", Output),
        {
            .description = {
                .buffers = {
                    .output = {
                        {
                            m_Resources.jointMatrices,
                            {
                                .stage = RenderNode::Stage::Transfer,
                            },
                        },
                    },
                },
            },
            .prepare = [this](const RenderContext &context) {
                ZoneScopedN("Animator/JointMatrices/Prepare");

                std::chrono::seconds m_DeltaTime = std::chrono::duration_cast<std::chrono::seconds>(m_Clock.getDelta());

                m_JointMatricesBuffer.clear();

                for (const auto &object : m_Objects) {
                    const auto [animation] = m_Scene->getComponent<AnimationComponent>(object);
                    std::vector<glm::mat4> jointMatrices = animation.animation->interpolate(m_DeltaTime.count());

                    m_JointMatricesBuffer.insert(m_JointMatricesBuffer.end(), jointMatrices.cbegin(), jointMatrices.cend());
                }

                std::size_t requiredJointMatricesSize = m_JointMatricesBuffer.size() * sizeof(glm::mat4);
                if (m_Resources.jointMatrices->getSize(context.frameInFlight) < requiredJointMatricesSize) {
                    m_Resources.jointMatrices->rebuild(context, requiredJointMatricesSize);
                }
            },
            .execute = [this](const RenderContext &context) {
                ZoneScopedN("Animator/JointMatrices/Execute");
                TracyVkZone(context.tracy, context.command, "Animator");

                m_Resources.jointMatrices->update(context, m_JointMatricesBuffer);
            },
        });

    m_Graph.add(
        Output,
        {
            .description = {
                .buffers = {
                    .input = {
                        {
                            m_Resources.jointMatrices,
                            {
                                .stage = RenderNode::Stage::Compute,
                            },
                        },
                    },
                },
            },
            .runtimeDescription = {
                .buffers = {
                    .output = {
                        {
                            "builtin/animated_meshes",
                            {
                                {
                                    .type = DynamicBuffer::Type::Structured,
                                },
                                {
                                    .stage = RenderNode::Stage::Compute,
                                },
                            },
                        },
                    },
                },
            },
            .runtimeAssociate = [this]() {
                ZoneScopedN("Animator/RuntimeAssociate");

                std::vector<const DynamicBuffer *> animatedMeshes;
                animatedMeshes.reserve(m_Objects.size());

                for (const auto &object : m_Objects) {
                    const auto [animation] = m_Scene->getComponent<AnimationComponent>(object);
                    animatedMeshes.emplace_back(&animation.animatedMesh.get());
                }

                return RenderNode::RuntimeAssociations{
                    .buffers = {
                        {
                            "builtin/animated_meshes",
                            animatedMeshes,
                        },
                    },
                };
            },
            .prepare = [this](const RenderContext &context) {
                ZoneScopedN("Animator/Prepare");

                m_PushConstants.clear();
                m_PushConstants.reserve(m_Objects.size());

                std::uint32_t jointMatricesTotalBufferCount = 0;

                for (const auto &object : m_Objects) {
                    const auto [render, animation] = m_Scene->getComponent<RenderComponent, AnimationComponent>(object);

                    const Model::Info &modelInfo = render.model.getInfo();

                    const Buffer &animatedBuffer = animation.animatedMesh->getData(context.frameInFlight).buffer;
                    const Buffer &restBuffer = modelInfo.mesh->getBuffer();
                    const Buffer &skinBuffer = modelInfo.mesh->getSkinBuffer();

                    std::uint32_t jointMatricesCurrentBufferCount = animation.animation->getInfo().channels.size();

                    m_PushConstants.emplace_back<Resources::PushConstants>({
                        .jointMatricesOffset = static_cast<std::uint32_t>(jointMatricesTotalBufferCount * sizeof(glm::mat4)),
                        .jointMatricesCount = jointMatricesCurrentBufferCount + jointMatricesTotalBufferCount,
                        .restBufferAddress = restBuffer.getData().address,
                        .skinBufferAddress = skinBuffer.getData().address,
                        .animatedBufferAddress = animatedBuffer.getData().address,
                    });

                    jointMatricesTotalBufferCount += animation.animation->getInfo().channels.size();
                }
            },
            .execute = [this](const RenderContext &context) {
                ZoneScopedN("Animator/Execute");

                // bind resources
                m_Resources.pipeline->bind(context);
                App::LayoutAllocator.bind(context, m_Resources.pipeline);

                for (std::size_t i = 0; i < m_Objects.size(); i++) {
                    const Resources::PushConstants &pushConstants = m_PushConstants[i];
                    m_Resources.pipeline->updatePushConstants(
                        context,
                        ComputePipeline::PushConstantsStageFlags::eCompute,
                        std::as_bytes(std::span(&pushConstants, 1)),
                        0);

                    const auto [render] = m_Scene->getComponent<RenderComponent>(m_Objects[i]);

                    Resource<Mesh> mesh = render.model.getInfo().mesh;
                    std::uint32_t vertexCount = mesh->getInfo().vertexCount;

                    glm::vec3 totalCount = {vertexCount, 1, 1};
                    glm::vec3 groupSize = {64, 1, 1};
                    glm::vec3 groupCount = glm::ceil(totalCount / groupSize);

                    context.command.dispatch(groupCount.x, groupCount.y, groupCount.z);
                }
            },
        });

    if (success) {
        success &= App::LayoutAllocator.write(
            m_Resources.layout,
            m_Resources.jointMatrices,
            0);
    }

    return success;
}

bool Animator::destroy() {
    m_PushConstants.clear();
    m_JointMatricesBuffer.clear();

    return true;
}

void Animator::tick() {
    m_Clock.tick();
}

const RenderGraph &Animator::getGraph() const {
    return m_Graph;
}

const Animator::Resources &Animator::getResources() const {
    return m_Resources;
}

const Animator::Info &Animator::getInfo() const {
    return m_Info;
}

bool Animator::buildResources() {
    auto jointMatrices = ResourceRegistry<DynamicBuffer>::insert(
        "builtin/animator/joint_matrices",
        {{
            .type = DynamicBuffer::Type::Structured,
        }},
        sizeof(glm::mat4));

    if (!jointMatrices) {
        return false;
    }

    auto layout = ResourceRegistry<DescriptorLayout>::insert(
        "builtin/animator/layout",
        {{
            .bindings = {
                {
                    // buffer addresses
                    .type = DescriptorLayout::Type::eStorageBuffer,
                },
                {
                    // joint matrices
                    .type = DescriptorLayout::Type::eStorageBuffer,
                },
            },
        }});

    if (!layout) {
        return false;
    }

    auto pipeline = ResourceRegistry<ComputePipeline>::insert(
        "builtin/animator/pipeline",
        {
            {
                .module = "builtin/compute/skinning",
            },
            {
                .layouts = {
                    .resources = {
                        *layout,
                    },
                    .pushConstantRanges = {
                        {
                            .stageFlags = GraphicsPipeline::PushConstantsStageFlags::eCompute,
                            .size = sizeof(Resources::PushConstants),
                        },
                    },
                },
            },
        });

    if (!pipeline) {
        return false;
    }

    m_Resources = {
        .jointMatrices = std::move(*jointMatrices),
        .layout = std::move(*layout),
        .pipeline = std::move(*pipeline),
    };

    return true;
}

} // namespace Physbuzz
