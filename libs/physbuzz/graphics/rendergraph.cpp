#include "rendergraph.hpp"

#include "../resources/registry.hpp"
#include <tracy/Tracy.hpp>
#include <unordered_map>

namespace Physbuzz {

template <>
void Barriers::writeBarrier<DynamicBuffer>(const Resource<DynamicBuffer> &resource, const Barriers::Result<DynamicBuffer> &prev, const Barriers::Result<DynamicBuffer> &next) {
    m_BufferBarriers.emplace_back(std::make_tuple(
        vk::BufferMemoryBarrier2{
            .srcStageMask = prev.flags.stage,
            .srcAccessMask = prev.flags.access,
            .dstStageMask = next.flags.stage,
            .dstAccessMask = next.flags.access,
            .offset = 0,
            .size = vk::WholeSize,
        },
        resource));
}

template <>
void Barriers::writeBarrier<Attachment>(const Resource<Attachment> &resource, const Barriers::Result<Attachment> &prev, const Barriers::Result<Attachment> &next) {
    // FIXME incompatible descriptions are ignored/not-tracked (i.e. subresourceRange)
    for (const auto &subresourceRange : next.description.subresourceRanges) {
        m_AttachmentBarriers.emplace_back(std::make_tuple(
            vk::ImageMemoryBarrier2{
                .srcStageMask = prev.flags.stage,
                .srcAccessMask = prev.flags.access,
                .dstStageMask = next.flags.stage,
                .dstAccessMask = next.flags.access,
                .oldLayout = prev.flags.layout,
                .newLayout = next.flags.layout,
                .subresourceRange = subresourceRange,
            },
            resource));
    }
}

template <>
void Barriers::writeBarrier<Texture>(const Resource<Texture> &resource, const Barriers::Result<Texture> &prev, const Barriers::Result<Texture> &next) {
    // FIXME incompatible descriptions are ignored/not-tracked (i.e. subresourceRange)
    for (const auto &subresourceRange : next.description.subresourceRanges) {
        m_TextureBarriers.emplace_back(std::make_tuple(
            vk::ImageMemoryBarrier2{
                .srcStageMask = prev.flags.stage,
                .srcAccessMask = prev.flags.access,
                .dstStageMask = next.flags.stage,
                .dstAccessMask = next.flags.access,
                .oldLayout = prev.flags.layout,
                .newLayout = next.flags.layout,
                .subresourceRange = subresourceRange,
            },
            resource));
    }
}

template <>
void Barriers::writeRuntimeBarrier<DynamicBuffer>(const std::string &runtimeId, const Barriers::Result<DynamicBuffer> &prev, const Barriers::Result<DynamicBuffer> &next) {
    m_BufferRuntimeBarriers.emplace_back(std::make_tuple(
        vk::BufferMemoryBarrier2{
            .srcStageMask = prev.flags.stage,
            .srcAccessMask = prev.flags.access,
            .dstStageMask = next.flags.stage,
            .dstAccessMask = next.flags.access,
            .offset = 0,
            .size = vk::WholeSize,
        },
        runtimeId));
}

template <>
void Barriers::writeRuntimeBarrier<Attachment>(const std::string &runtimeId, const Barriers::Result<Attachment> &prev, const Barriers::Result<Attachment> &next) {
    // FIXME incompatible descriptions are ignored/not-tracked (i.e. subresourceRange)
    for (const auto &subresourceRange : next.description.subresourceRanges) {
        m_AttachmentRuntimeBarriers.emplace_back(std::make_tuple(
            vk::ImageMemoryBarrier2{
                .srcStageMask = prev.flags.stage,
                .srcAccessMask = prev.flags.access,
                .dstStageMask = next.flags.stage,
                .dstAccessMask = next.flags.access,
                .oldLayout = prev.flags.layout,
                .newLayout = next.flags.layout,
                .subresourceRange = subresourceRange,
            },
            runtimeId));
    }
}

template <>
void Barriers::writeRuntimeBarrier<Texture>(const std::string &runtimeId, const Barriers::Result<Texture> &prev, const Barriers::Result<Texture> &next) {
    // FIXME incompatible descriptions are ignored/not-tracked (i.e. subresourceRange)
    for (const auto &subresourceRange : next.description.subresourceRanges) {
        m_TextureRuntimeBarriers.emplace_back(std::make_tuple(
            vk::ImageMemoryBarrier2{
                .srcStageMask = prev.flags.stage,
                .srcAccessMask = prev.flags.access,
                .dstStageMask = next.flags.stage,
                .dstAccessMask = next.flags.access,
                .oldLayout = prev.flags.layout,
                .newLayout = next.flags.layout,
                .subresourceRange = subresourceRange,
            },
            runtimeId));
    }
}

void Barriers::apply(const RenderContext &context, const RenderNode::RuntimeAssociations &runtimeAssociations) const {
    std::vector<vk::BufferMemoryBarrier2> bufferBarriers;
    std::vector<vk::ImageMemoryBarrier2> imageBarriers;

    bufferBarriers.reserve(m_BufferBarriers.size());
    imageBarriers.reserve(m_AttachmentBarriers.size() + m_TextureBarriers.size());

    for (const auto &[barrier, buffer] : m_BufferBarriers) {
        vk::BufferMemoryBarrier2 &elem = bufferBarriers.emplace_back(barrier);

        elem.buffer = buffer->getData(context.frameInFlight).buffer.getData().buffer;
    }

    for (const auto &[barrier, runtimeId] : m_BufferRuntimeBarriers) {
        for (const auto &buffer : runtimeAssociations.buffers.at(runtimeId)) {
            vk::BufferMemoryBarrier2 &elem = bufferBarriers.emplace_back(barrier);

            elem.buffer = buffer->getData(context.frameInFlight).buffer.getData().buffer;
        }
    }

    for (const auto &[barrier, attachment] : m_AttachmentBarriers) {
        vk::ImageMemoryBarrier2 &elem = imageBarriers.emplace_back(barrier);

        elem.image = attachment->getData(context.frameInFlight).image.getData().image;
    }

    for (const auto &[barrier, runtimeId] : m_AttachmentRuntimeBarriers) {
        for (const auto &attachment : runtimeAssociations.attachments.at(runtimeId)) {
            vk::ImageMemoryBarrier2 &elem = imageBarriers.emplace_back(barrier);

            elem.image = attachment->getData(context.frameInFlight).image.getData().image;
        }
    }

    for (const auto &[barrier, texture] : m_TextureBarriers) {
        vk::ImageMemoryBarrier2 &elem = imageBarriers.emplace_back(barrier);

        elem.image = texture->getData().image.getData().image;
    }

    for (const auto &[barrier, runtimeId] : m_TextureRuntimeBarriers) {
        for (const auto &texture : runtimeAssociations.textures.at(runtimeId)) {
            vk::ImageMemoryBarrier2 &elem = imageBarriers.emplace_back(barrier);

            elem.image = texture->getData().image.getData().image;
        }
    }

    context.command.pipelineBarrier2({
        .dependencyFlags = {},
        .bufferMemoryBarrierCount = static_cast<std::uint32_t>(bufferBarriers.size()),
        .pBufferMemoryBarriers = bufferBarriers.data(),
        .imageMemoryBarrierCount = static_cast<std::uint32_t>(imageBarriers.size()),
        .pImageMemoryBarriers = imageBarriers.data(),
    });
}

RenderGraph::RenderGraph(const Info &info)
    : m_Info(info) {
    // constructing a new graph will have only one output, if the output is empty
    // the graph is considered invalid
    if (!info.output.empty()) {
        m_OutputNodes = {info.output};
    }
}

const RenderNode &RenderGraph::add(const RenderNodeID &id, const RenderNode &node) {
    m_Nodes[id] = node;
    m_OrderedNodes.emplace_back(id);
    return m_Nodes.at(id);
}

const RenderNode &RenderGraph::get(const RenderNodeID &id) const {
    PBZ_ASSERT(m_Nodes.contains(id), std::format("[RenderGraph] RenderNodeID {} does not exist in this graph.", id));
    return m_Nodes.at(id);
}

bool RenderGraph::contains(const RenderNodeID &id) const {
    return m_Nodes.contains(id);
}

void RenderGraph::merge(const RenderGraph &graph) {
    for (const auto &nodeId : graph.m_OrderedNodes) {
        if (!m_Nodes.contains(nodeId)) {
            m_Nodes.emplace(nodeId, graph.m_Nodes.at(nodeId));
            m_OrderedNodes.emplace_back(nodeId);
        }
    }

    if (!graph.m_Info.output.empty()) {
        m_Info.output = graph.m_Info.output;
        m_OutputNodes.emplace_back(graph.m_Info.output);
    }

    // merging requires a recompile
    m_Graph.clear();
    m_ExecutableNodes.clear();
    m_ExecutableNodeIds.clear();
    m_ExecutableNodeBarriers.clear();
    m_Resources.buffers.clear();
    m_Resources.attachments.clear();
    m_Resources.textures.clear();
}

bool RenderGraph::compile() {
    PBZ_ASSERT(m_Nodes.contains(m_Info.output), std::format("[RenderGraph] Graph's outputId '{}' is not present.", m_Info.output));

    m_Graph.clear();
    m_ExecutableNodes.clear();
    m_ExecutableNodeIds.clear();
    m_ExecutableNodeBarriers.clear();
    m_Resources.buffers.clear();
    m_Resources.attachments.clear();
    m_Resources.textures.clear();

    setupGraphForResource(&RenderNode::Descriptions::buffers);
    setupGraphForResource(&RenderNode::Descriptions::attachments);
    setupGraphForResource(&RenderNode::Descriptions::textures);

    setupGraphForRuntimeResource(&RenderNode::RuntimeDescriptions::buffers);
    setupGraphForRuntimeResource(&RenderNode::RuntimeDescriptions::attachments);
    setupGraphForRuntimeResource(&RenderNode::RuntimeDescriptions::textures);

    // if there are any merged graphs, respect the output order and add edges
    for (std::size_t i = 0; i < m_OutputNodes.size() - 1; i++) {
        m_Graph.insertEdge(m_OutputNodes[i], m_OutputNodes[i + 1]);
    }

    // eliminate nodes that do not contribute to the executable graph
    std::vector<RenderNodeID> culled = m_Graph.cull(m_Info.output);

    for (const auto &nodeId : culled) {
        Logger::WARNING("[RenderGraph] Culled render node '{}'", nodeId);
    }

    bool success = true;

    m_ExecutableNodeIds = m_Graph.sort();

    m_ExecutableNodes.reserve(m_ExecutableNodeIds.size());
    m_ExecutableNodeBarriers.reserve(m_ExecutableNodeIds.size());

    // build node resources
    for (const auto &id : m_ExecutableNodeIds) {
        RenderNode &node = m_Nodes.at(id);

        for (auto &[resource, data] : node.description.buffers.output) {
            if (!ResourceRegistry<DynamicBuffer>::contains(resource)) {
                Logger::ERROR("[RenderGraph] DynamicBuffer '{}' does not exist required by node '{}'", resource, id);
                return false;
            }

            m_Resources.buffers.emplace(resource);
        }

        for (auto &[resource, data] : node.description.attachments.output) {
            if (!ResourceRegistry<Attachment>::contains(resource)) {
                Logger::ERROR("[RenderGraph] Attachment '{}' does not exist required by node '{}'", resource, id);
                return false;
            }

            m_Resources.attachments.emplace(resource);
        }

        for (auto &[resource, data] : node.description.textures.output) {
            if (!ResourceRegistry<Texture>::contains(resource)) {
                Logger::ERROR("[RenderGraph] Texture '{}' does not exist required by node '{}'", resource, id);
                return false;
            }

            m_Resources.textures.emplace(resource);
        }
    }

    // build executable vector
    m_ExecutableNodeBarriers.resize(m_ExecutableNodeIds.size(), {});
    m_ExecutableNodes.reserve(m_ExecutableNodeIds.size());

    for (const auto &id : m_ExecutableNodeIds) {
        RenderNode &node = m_ExecutableNodes.emplace_back(m_Nodes.at(id));

        // give invalid functions a noop
        if (!node.runtimeAssociate) {
            node.runtimeAssociate = []() {
                return RenderNode::RuntimeAssociations{};
            };
        }

        if (!node.prepare) {
            node.prepare = [](const RenderContext &context) {
            };
        }

        if (!node.execute) {
            node.execute = [](const RenderContext &context) {
            };
        }
    }

    std::unordered_map<Resource<DynamicBuffer>, Barriers::Result<DynamicBuffer>> bufferTransientBarriers;
    std::unordered_map<Resource<Attachment>, Barriers::Result<Attachment>> attachmentTransientBarriers;
    std::unordered_map<Resource<Texture>, Barriers::Result<Texture>> textureTransientBarriers;

    std::unordered_map<std::string, Barriers::Result<DynamicBuffer>> bufferTransientRuntimeBarriers;
    std::unordered_map<std::string, Barriers::Result<Attachment>> attachmentTransientRuntimeBarriers;
    std::unordered_map<std::string, Barriers::Result<Texture>> textureTransientRuntimeBarriers;

    for (std::size_t i = 0; i < m_ExecutableNodeIds.size(); i++) {
        const RenderNodeID &id = m_ExecutableNodeIds.at(i);
        Barriers &barriers = m_ExecutableNodeBarriers.at(i);

        RenderNode &node = m_Nodes.at(id);

        success &= prepareBarriers(node.description.buffers, bufferTransientBarriers, barriers);
        success &= prepareBarriers(node.description.attachments, attachmentTransientBarriers, barriers);
        success &= prepareBarriers(node.description.textures, textureTransientBarriers, barriers);

        success &= prepareRuntimeBarriers(node.runtimeDescription.buffers, bufferTransientRuntimeBarriers, barriers);
        success &= prepareRuntimeBarriers(node.runtimeDescription.attachments, attachmentTransientRuntimeBarriers, barriers);
        success &= prepareRuntimeBarriers(node.runtimeDescription.textures, textureTransientRuntimeBarriers, barriers);

        if (!success) {
            Logger::ERROR("[RenderGraph] Failed to prepare barriers for node '{}'", id);
            return false;
        }
    }

    return success;
}

void RenderGraph::execute(const RenderContext &context) const {
    // prepare runtime associations to apply in execute phase
    std::vector<RenderNode::RuntimeAssociations> runtimeAssociations(m_ExecutableNodeIds.size());

    {
        ZoneScopedN("RenderGraph/RuntimeAssociate");
        for (std::size_t i = 0; i < m_ExecutableNodeIds.size(); i++) {
            runtimeAssociations[i] = m_ExecutableNodes[i].runtimeAssociate();
        }
    }

    // prepare any nodes for rebuilding, validating, etc
    {
        ZoneScopedN("RenderGraph/Prepare");
        for (std::size_t i = 0; i < m_ExecutableNodeIds.size(); i++) {
            m_ExecutableNodes[i].prepare(context);
        }
    }

    // insert barriers and execute
    {
        ZoneScopedN("RenderGraph/Execute");
        for (std::size_t i = 0; i < m_ExecutableNodeIds.size(); i++) {
            m_ExecutableNodeBarriers[i].apply(context, runtimeAssociations[i]);
            m_ExecutableNodes[i].execute(context);
        }
    }
}

const std::vector<RenderNodeID> &RenderGraph::getExecutableNodes() const {
    return m_ExecutableNodeIds;
}

const RenderGraph::Resources &RenderGraph::getResources() const {
    return m_Resources;
}

const RenderGraph::Info &RenderGraph::getInfo() const {
    return m_Info;
}

template <ResourceType T>
void RenderGraph::setupGraphForResource(RenderNode::DescriptionMap<T> RenderNode::Descriptions::*member) {
    enum class UsageFlagBits : uint32_t {
        Read = 1 << 0,
        Write = 1 << 1,
    };

    std::unordered_map<ResourceID, std::unordered_map<RenderNodeID, vk::Flags<UsageFlagBits>>> usageUnordered;
    std::unordered_map<ResourceID, std::vector<std::tuple<RenderNodeID, vk::Flags<UsageFlagBits>>>> usageOrdered;

    // invert the stored nodes to lookup by resource usage
    for (const auto &[nodeId, node] : m_Nodes) {
        const RenderNode::DescriptionMap<T> &map = node.description.*member;

        for (auto &[resource, desc] : map.input) {
            usageUnordered[resource][nodeId] |= UsageFlagBits::Read;
        }

        for (auto &[resource, desc] : map.output) {
            usageUnordered[resource][nodeId] |= UsageFlagBits::Write;
        }
    }

    // reserve allocations
    for (auto &[resource, nodeUsage] : usageUnordered) {
        usageOrdered[resource].reserve(nodeUsage.size());
    }

    // since its an unordered map, turn it into a vector that can preserve
    // the initial order that the graph will use to build the map
    for (const auto &nodeId : m_OrderedNodes) {
        for (auto &[resource, nodeUsage] : usageUnordered) {
            if (nodeUsage.contains(nodeId)) {
                usageOrdered[resource].emplace_back(nodeId, nodeUsage.at(nodeId));
            }
        }
    }

    // build the graph
    for (const auto &[resource, nodeUsage] : usageOrdered) {
        RenderNodeID lastWriterId;

        for (const auto &[nodeId, usage] : nodeUsage) {
            // track this node if future reads's current node doesnt write this resource
            if (usage & UsageFlagBits::Read) {
                // cannot build a relationship if the first node needs a read
                if (lastWriterId.empty()) {
                    continue;
                }

                m_Graph.insertEdge(lastWriterId, nodeId);
            }

            if (usage & UsageFlagBits::Write) {
                lastWriterId = nodeId;

                if (m_Info.output == nodeId) {
                    m_Graph.insertNode(nodeId);
                }
            }
        }
    }
}

template <ResourceType T>
inline void RenderGraph::setupGraphForRuntimeResource(RenderNode::RuntimeDescriptionMap<T> RenderNode::RuntimeDescriptions::*member) {
    enum class UsageFlagBits : uint32_t {
        Read = 1 << 0,
        Write = 1 << 1,
    };

    std::unordered_map<std::string, std::unordered_map<RenderNodeID, vk::Flags<UsageFlagBits>>> usageUnordered;
    std::unordered_map<std::string, std::vector<std::tuple<RenderNodeID, vk::Flags<UsageFlagBits>>>> usageOrdered;

    // invert the stored nodes to lookup by resource usage
    for (const auto &[nodeId, node] : m_Nodes) {
        const RenderNode::RuntimeDescriptionMap<T> &map = node.runtimeDescription.*member;

        for (auto &[resource, desc] : map.input) {
            usageUnordered[resource][nodeId] |= UsageFlagBits::Read;
        }

        for (auto &[resource, desc] : map.output) {
            usageUnordered[resource][nodeId] |= UsageFlagBits::Write;
        }
    }

    // reserve allocations
    for (auto &[resource, nodeUsage] : usageUnordered) {
        usageOrdered[resource].reserve(nodeUsage.size());
    }

    // since its an unordered map, turn it into a vector that can preserve
    // the initial order that the graph will use to build the map
    for (const auto &nodeId : m_OrderedNodes) {
        for (auto &[resource, nodeUsage] : usageUnordered) {
            if (nodeUsage.contains(nodeId)) {
                usageOrdered[resource].emplace_back(nodeId, nodeUsage.at(nodeId));
            }
        }
    }

    // build the graph
    for (const auto &[resource, nodeUsage] : usageOrdered) {
        RenderNodeID lastWriterId;

        for (const auto &[nodeId, usage] : nodeUsage) {
            // track this node if future reads's current node doesnt write this resource
            if (usage & UsageFlagBits::Read) {
                // cannot build a relationship if the first node needs a read
                if (lastWriterId.empty()) {
                    continue;
                }

                m_Graph.insertEdge(lastWriterId, nodeId);
            }

            if (usage & UsageFlagBits::Write) {
                lastWriterId = nodeId;

                if (m_Info.output == nodeId) {
                    m_Graph.insertNode(nodeId);
                }
            }
        }
    }
}

template <ResourceType T>
bool RenderGraph::prepareBarriers(const RenderNode::DescriptionMap<T> &map, std::unordered_map<Resource<T>, Barriers::Result<T>> &transientBarriers, Barriers &barriers) {
    auto processResources = [&]<typename F>(const auto &resources, F &&getNextBarrierFlags) {
        for (const auto &[resource, desc] : resources) {
            // https://stackoverflow.com/questions/2333728/stdmap-default-value
            Barriers::Result<T> prev = {
                .flags = {},
                .description = desc,
            };

            if (transientBarriers.contains(resource)) {
                prev = transientBarriers.at(resource);
            }

            // cycle next barrier
            auto nextFlags = std::invoke(getNextBarrierFlags, prev.flags, resource->getInfo(), desc);
            if (!nextFlags) {
                return false;
            }

            // skip empty ones
            if (*nextFlags == typename RenderNode::Description<T>::BarrierFlags{}) {
                continue;
            }

            Barriers::Result<T> next = {
                .flags = *nextFlags,
                .description = desc,
            };

            // update and store barrier
            barriers.writeBarrier(resource, prev, next);
            transientBarriers.insert_or_assign(resource, next);
        }

        return true;
    };

    return processResources(map.input, getNextReadBarrierFlags<T>) && processResources(map.output, getNextWriteBarrierFlags<T>);
}

template <ResourceType T>
bool RenderGraph::prepareRuntimeBarriers(const RenderNode::RuntimeDescriptionMap<T> &runtimeMap, std::unordered_map<std::string, Barriers::Result<T>> &transientRuntimeBarriers, Barriers &barriers) {
    auto processResources = [&]<typename F>(const auto &runtimeIds, F &&getNextBarrierFlags) {
        for (const auto &[runtimeId, entry] : runtimeIds) {
            const auto &[info, desc] = entry;

            // https://stackoverflow.com/questions/2333728/stdmap-default-value
            Barriers::Result<T> prev = {
                .flags = {},
                .description = desc,
            };

            if (transientRuntimeBarriers.contains(runtimeId)) {
                prev = transientRuntimeBarriers.at(runtimeId);
            }

            // cycle next barrier
            auto nextFlags = std::invoke(getNextBarrierFlags, prev.flags, info, desc);
            if (!nextFlags) {
                return false;
            }

            // skip empty ones
            if (*nextFlags == typename RenderNode::Description<T>::BarrierFlags{}) {
                continue;
            }

            Barriers::Result<T> next = {
                .flags = *nextFlags,
                .description = desc,
            };

            // update and store barrier
            barriers.writeRuntimeBarrier(runtimeId, prev, next);
            transientRuntimeBarriers.insert_or_assign(runtimeId, next);
        }

        return true;
    };

    return processResources(runtimeMap.input, getNextReadBarrierFlags<T>) && processResources(runtimeMap.output, getNextWriteBarrierFlags<T>);
}

template <>
std::optional<RenderNode::Description<DynamicBuffer>::BarrierFlags> RenderGraph::getNextReadBarrierFlags<DynamicBuffer>(
    const RenderNode::Description<DynamicBuffer>::BarrierFlags &prev,
    const RenderNode::Description<DynamicBuffer>::Info &info,
    const RenderNode::Description<DynamicBuffer>::Desc &desc) {
    RenderNode::Description<DynamicBuffer>::BarrierFlags next;

    // select pipeline stage flags
    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        next.stage = vk::PipelineStageFlagBits2::eDrawIndirect;
        break;

    case RenderNode::Stage::Vertex:
        next.stage = vk::PipelineStageFlagBits2::eVertexShader;
        break;

    case RenderNode::Stage::Fragment:
        next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
        break;

    case RenderNode::Stage::Compute:
        next.stage = vk::PipelineStageFlagBits2::eComputeShader;
        break;

    case RenderNode::Stage::Transfer:
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;

    case RenderNode::Stage::Graphics:
        next.stage = vk::PipelineStageFlagBits2::eAllGraphics;
        break;
    }

    // select access flags
    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
    case RenderNode::Stage::Vertex:
    case RenderNode::Stage::Fragment:
    case RenderNode::Stage::Graphics:
        switch (info.type) {
        case DynamicBuffer::Type::Indirect:
            next.access = vk::AccessFlagBits2::eIndirectCommandRead;
            break;

        case DynamicBuffer::Type::Constant:
        case DynamicBuffer::Type::ConstantDynamic:
            next.access = vk::AccessFlagBits2::eUniformRead;
            break;

        case DynamicBuffer::Type::Structured:
        case DynamicBuffer::Type::StructuredDynamic:
            next.access = vk::AccessFlagBits2::eShaderStorageRead;
            break;

        case DynamicBuffer::Type::Mesh:
            next.access = vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead;
            break;
        }
        break;
    case RenderNode::Stage::Compute:
        switch (info.type) {
        case DynamicBuffer::Type::Constant:
        case DynamicBuffer::Type::ConstantDynamic:
            next.access = vk::AccessFlagBits2::eUniformRead;
            break;

        case DynamicBuffer::Type::Mesh:
        case DynamicBuffer::Type::Indirect:
        case DynamicBuffer::Type::Structured:
        case DynamicBuffer::Type::StructuredDynamic:
            next.access = vk::AccessFlagBits2::eShaderStorageRead;
            break;
        }
        break;

    case RenderNode::Stage::Transfer:
        next.access = vk::AccessFlagBits2::eTransferRead;
        break;
    }

    // skip read-on-read hazards
    bool prevIsRead = !static_cast<bool>(prev.access & (vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite));

    // dont do anything
    if (prevIsRead) {
        return RenderNode::Description<DynamicBuffer>::BarrierFlags{};
    }

    return next;
}

template <>
std::optional<RenderNode::Description<DynamicBuffer>::BarrierFlags> RenderGraph::getNextWriteBarrierFlags<DynamicBuffer>(
    const RenderNode::Description<DynamicBuffer>::BarrierFlags &prev,
    const RenderNode::Description<DynamicBuffer>::Info &info,
    const RenderNode::Description<DynamicBuffer>::Desc &desc) {
    RenderNode::Description<DynamicBuffer>::BarrierFlags next;

    // select pipeline stage flags
    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        next.stage = vk::PipelineStageFlagBits2::eDrawIndirect;
        break;

    case RenderNode::Stage::Vertex:
        next.stage = vk::PipelineStageFlagBits2::eVertexShader;
        break;

    case RenderNode::Stage::Fragment:
        next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
        break;

    case RenderNode::Stage::Compute:
        next.stage = vk::PipelineStageFlagBits2::eComputeShader;
        break;

    case RenderNode::Stage::Transfer:
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;

    case RenderNode::Stage::Graphics:
        next.stage = vk::PipelineStageFlagBits2::eAllGraphics;
        break;
    }

    // select access flags
    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
    case RenderNode::Stage::Vertex:
    case RenderNode::Stage::Fragment:
    case RenderNode::Stage::Graphics:
    case RenderNode::Stage::Compute:
        switch (info.type) {
        case DynamicBuffer::Type::Constant:
        case DynamicBuffer::Type::ConstantDynamic:
            Logger::ERROR("[RenderGraph] Cannot write to a uniform buffer");
            return std::nullopt;

        case DynamicBuffer::Type::Mesh:
        case DynamicBuffer::Type::Indirect:
        case DynamicBuffer::Type::Structured:
        case DynamicBuffer::Type::StructuredDynamic:
            next.access = vk::AccessFlagBits2::eShaderStorageWrite;
            break;
        }
        break;

    case RenderNode::Stage::Transfer:
        next.access = vk::AccessFlagBits2::eTransferWrite;
        break;
    }

    return next;
}

template <>
std::optional<RenderNode::Description<Attachment>::BarrierFlags> RenderGraph::getNextReadBarrierFlags<Attachment>(
    const RenderNode::Description<Attachment>::BarrierFlags &prev,
    const RenderNode::Description<Attachment>::Info &info,
    const RenderNode::Description<Attachment>::Desc &desc) {
    RenderNode::Description<Attachment>::BarrierFlags next;

    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        Logger::ERROR("[RenderGraph] Cannot use attachment in Indirect stage.");
        return std::nullopt;

    case RenderNode::Stage::Vertex:
    case RenderNode::Stage::Compute:
        Logger::ERROR("[RenderGraph] Cannot use attachment in Vertex or Compute stage.");
        return std::nullopt;

    case RenderNode::Stage::Fragment:
    case RenderNode::Stage::Graphics:
        switch (info.usage) {
        case Attachment::Usage::Color:
            next.access = vk::AccessFlagBits2::eInputAttachmentRead;
            break;

        case Attachment::Usage::Depth:
        case Attachment::Usage::Stencil:
        case Attachment::Usage::DepthStencil:
            next.access = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
            break;
        }

        switch (info.usage) {
        case Attachment::Usage::Color:
            next.layout = vk::ImageLayout::eShaderReadOnlyOptimal;
            next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
            break;

        case Attachment::Usage::Depth:
            next.layout = vk::ImageLayout::eDepthReadOnlyOptimal;
            next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
            break;

        case Attachment::Usage::Stencil:
            next.layout = vk::ImageLayout::eStencilReadOnlyOptimal;
            next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
            break;

        case Attachment::Usage::DepthStencil:
            next.layout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
            next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
            break;
        }

        if (info.sampler.getInfo().type != Sampler::Type::None) {
            next.layout = vk::ImageLayout::eShaderReadOnlyOptimal;
            next.access = vk::AccessFlagBits2::eShaderRead;
        }
        break;

    case RenderNode::Stage::Transfer:
        next.access = vk::AccessFlagBits2::eTransferRead;
        next.layout = vk::ImageLayout::eTransferSrcOptimal;
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;
    }

    // skip read-on-read hazards
    if (prev == next) {
        return RenderNode::Description<Attachment>::BarrierFlags{};
    }

    return next;
}

template <>
std::optional<RenderNode::Description<Attachment>::BarrierFlags> RenderGraph::getNextWriteBarrierFlags<Attachment>(
    const RenderNode::Description<Attachment>::BarrierFlags &prev,
    const RenderNode::Description<Attachment>::Info &info,
    const RenderNode::Description<Attachment>::Desc &desc) {
    RenderNode::Description<Attachment>::BarrierFlags next;

    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        Logger::ERROR("[RenderGraph] Cannot use attachment in Indirect stage.");
        return std::nullopt;

    case RenderNode::Stage::Vertex:
    case RenderNode::Stage::Compute:
        Logger::ERROR("[RenderGraph] Cannot use attachment in Vertex or Compute stage.");
        return std::nullopt;

    case RenderNode::Stage::Graphics:
    case RenderNode::Stage::Fragment:
        switch (info.usage) {
        case Attachment::Usage::Color:
            next.access = vk::AccessFlagBits2::eColorAttachmentWrite;
            break;

        case Attachment::Usage::Depth:
        case Attachment::Usage::Stencil:
        case Attachment::Usage::DepthStencil:
            next.access = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
            break;
        }

        switch (info.usage) {
        case Attachment::Usage::Color:
            next.layout = vk::ImageLayout::eAttachmentOptimal;
            next.stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
            break;

        case Attachment::Usage::Depth:
            next.layout = vk::ImageLayout::eDepthAttachmentOptimal;
            next.stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
            break;

        case Attachment::Usage::Stencil:
            next.layout = vk::ImageLayout::eStencilAttachmentOptimal;
            next.stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
            break;

        case Attachment::Usage::DepthStencil:
            next.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
            next.stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
            break;
        }

        break;

    case RenderNode::Stage::Transfer:
        next.access = vk::AccessFlagBits2::eTransferWrite;
        next.layout = vk::ImageLayout::eTransferDstOptimal;
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;
    }

    return next;
}

template <>
std::optional<RenderNode::Description<Texture>::BarrierFlags> RenderGraph::getNextReadBarrierFlags<Texture>(
    const RenderNode::Description<Texture>::BarrierFlags &prev,
    const RenderNode::Description<Texture>::Info &info,
    const RenderNode::Description<Texture>::Desc &desc) {
    RenderNode::Description<Texture>::BarrierFlags next;

    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        Logger::ERROR("[RenderGraph] Cannot use texture in Indirect stage.");
        return std::nullopt;

    case RenderNode::Stage::Vertex:
        Logger::ERROR("[RenderGraph] Cannot use texture in Vertex stage.");
        return std::nullopt;

    case RenderNode::Stage::Compute:
        next.access = vk::AccessFlagBits2::eShaderRead;
        next.layout = vk::ImageLayout::eShaderReadOnlyOptimal;
        next.stage = vk::PipelineStageFlagBits2::eComputeShader;
        break;

    case RenderNode::Stage::Fragment:
    case RenderNode::Stage::Graphics:
        next.access = vk::AccessFlagBits2::eShaderRead;
        next.layout = vk::ImageLayout::eShaderReadOnlyOptimal;
        next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
        break;

    case RenderNode::Stage::Transfer:
        next.access = vk::AccessFlagBits2::eTransferRead;
        next.layout = vk::ImageLayout::eTransferSrcOptimal;
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;
    }

    // skip read-on-read hazards
    if (prev == next) {
        return RenderNode::Description<Texture>::BarrierFlags{};
    }

    return next;
}

template <>
std::optional<RenderNode::Description<Texture>::BarrierFlags> RenderGraph::getNextWriteBarrierFlags<Texture>(
    const RenderNode::Description<Texture>::BarrierFlags &prev,
    const RenderNode::Description<Texture>::Info &info,
    const RenderNode::Description<Texture>::Desc &desc) {
    RenderNode::Description<Texture>::BarrierFlags next;

    switch (desc.stage) {
    case RenderNode::Stage::Indirect:
        Logger::ERROR("[RenderGraph] Cannot use texture in Indirect stage.");
        return std::nullopt;

    case RenderNode::Stage::Vertex:
        Logger::ERROR("[RenderGraph] Cannot use texture in Vertex stage.");
        return std::nullopt;

    case RenderNode::Stage::Compute:
        next.access = vk::AccessFlagBits2::eShaderWrite;
        next.layout = vk::ImageLayout::eGeneral;
        next.stage = vk::PipelineStageFlagBits2::eComputeShader;
        break;

    case RenderNode::Stage::Fragment:
    case RenderNode::Stage::Graphics:
        next.access = vk::AccessFlagBits2::eShaderWrite;
        next.layout = vk::ImageLayout::eGeneral;
        next.stage = vk::PipelineStageFlagBits2::eFragmentShader;
        break;

    case RenderNode::Stage::Transfer:
        next.layout = vk::ImageLayout::eTransferDstOptimal;
        next.access = vk::AccessFlagBits2::eTransferWrite;
        next.stage = vk::PipelineStageFlagBits2::eTransfer;
        break;
    }

    return next;
}

} // namespace Physbuzz
