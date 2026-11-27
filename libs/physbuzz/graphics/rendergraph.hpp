#pragma once

#include "../containers/directedgraph.hpp"
#include "../resources/registry.hpp"
#include "descriptors/attachment.hpp"
#include "descriptors/dynamic.hpp"
#include "descriptors/texture.hpp"

namespace Physbuzz {

using RenderNodeID = std::string;

struct RenderNode {
    enum class Stage {
        Indirect,
        Vertex,
        Fragment,
        Graphics,
        Compute,
        Transfer,
    };

    template <ResourceType T>
    struct Description;

    template <>
    struct Description<DynamicBuffer> {
        using Info = DynamicBuffer::Info;

        struct Desc {
            Stage stage;
        };

        struct BarrierFlags {
            vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
            vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;

            bool operator==(const BarrierFlags &) const = default;
        };
    };

    template <>
    struct Description<Attachment> {
        using Info = Attachment::Info;

        struct Desc {
            Stage stage;
            std::vector<Image::SubresourceRange> subresourceRanges;
        };

        struct BarrierFlags {
            vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
            vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
            vk::ImageLayout layout = vk::ImageLayout::eUndefined;

            bool operator==(const BarrierFlags &) const = default;
        };
    };

    template <>
    struct Description<Texture> {
        using Info = Texture::Info;

        // reuse attachment description
        using Desc = Description<Attachment>::Desc;
        using BarrierFlags = Description<Attachment>::BarrierFlags;
    };

    template <ResourceType T>
    struct DescriptionMap {
        using InfoType = Description<T>;

        std::unordered_map<Resource<T>, typename InfoType::Desc> input = {};
        std::unordered_map<Resource<T>, typename InfoType::Desc> output = {};
    };

    template <ResourceType T>
    struct RuntimeDescriptionMap {
        using InfoType = Description<T>;

        std::unordered_map<std::string, std::tuple<typename InfoType::Info, typename InfoType::Desc>> input = {};
        std::unordered_map<std::string, std::tuple<typename InfoType::Info, typename InfoType::Desc>> output = {};
    };

    struct Descriptions {
        DescriptionMap<DynamicBuffer> buffers;
        DescriptionMap<Attachment> attachments;
        DescriptionMap<Texture> textures;
    } description = {};

    struct RuntimeDescriptions {
        RuntimeDescriptionMap<DynamicBuffer> buffers;
        RuntimeDescriptionMap<Attachment> attachments;
        RuntimeDescriptionMap<Texture> textures;
    } runtimeDescription = {};

    struct RuntimeAssociations {
        std::unordered_map<std::string, std::vector<Resource<DynamicBuffer>>> buffers;
        std::unordered_map<std::string, std::vector<Resource<Attachment>>> attachments;
        std::unordered_map<std::string, std::vector<Resource<Texture>>> textures;
    };

    std::function<RuntimeAssociations(const RenderContext &)> runtimeAssociate;
    std::function<void(const RenderContext &)> prepare;
    std::function<void(const RenderContext &)> execute;
};

class Barriers {
  public:
    template <ResourceType T>
    struct Result {
        typename RenderNode::Description<T>::BarrierFlags flags;
        typename RenderNode::Description<T>::Desc description;
    };

    template <ResourceType T>
    void writeBarrier(const Resource<T> &resource, const Barriers::Result<T> &prev, const Barriers::Result<T> &next);

    template <ResourceType T>
    void writeRuntimeBarrier(const std::string &runtimeId, const Barriers::Result<T> &prev, const Barriers::Result<T> &next);

    void apply(const RenderContext &context, const RenderNode::RuntimeAssociations &runtimeAssociations) const;

  private:
    // NOTE: replace std::string with an idx in a vec for better locality?
    std::unordered_map<std::string, std::vector<vk::BufferMemoryBarrier2>> m_BufferRuntimeBarriers;
    std::unordered_map<std::string, std::vector<vk::ImageMemoryBarrier2>> m_AttachmentRuntimeBarriers;
    std::unordered_map<std::string, std::vector<vk::ImageMemoryBarrier2>> m_TextureRuntimeBarriers;

    std::vector<std::tuple<vk::BufferMemoryBarrier2, Resource<DynamicBuffer>>> m_BufferBarriers;
    std::vector<std::tuple<vk::ImageMemoryBarrier2, Resource<Attachment>>> m_AttachmentBarriers;
    std::vector<std::tuple<vk::ImageMemoryBarrier2, Resource<Texture>>> m_TextureBarriers;
};

class RenderGraph {
  public:
    struct Info {
        RenderNodeID output;
    };

    RenderGraph(const Info &info);

    struct Resources {
        std::unordered_set<Resource<Attachment>> attachments;
        std::unordered_set<Resource<DynamicBuffer>> buffers;
        std::unordered_set<Resource<Texture>> textures;
    };

    const RenderNode &add(const RenderNodeID &id, const RenderNode &node);
    const RenderNode &get(const RenderNodeID &id) const;
    bool contains(const RenderNodeID &id) const;

    void merge(const RenderGraph &graph);

    bool compile();
    void execute(const RenderContext &context) const;

    const std::vector<RenderNodeID> &getExecutableNodes() const;
    const Resources &getResources() const;
    const Info &getInfo() const;

  private:
    template <ResourceType T>
    using Desc = RenderNode::Description<T>;

    Info m_Info;

    std::unordered_map<RenderNodeID, RenderNode> m_Nodes;
    std::vector<RenderNodeID> m_OrderedNodes;
    std::vector<RenderNodeID> m_OutputNodes;

    DirectedGraph<RenderNodeID> m_Graph;

    std::vector<RenderNode> m_ExecutableNodes;
    std::vector<RenderNodeID> m_ExecutableNodeIds;
    std::vector<Barriers> m_ExecutableNodeBarriers;

    Resources m_Resources;

    // NOTE: The runtime/non-runtime functions share almost identical logic, could be DRY'd if a need arises.

    template <ResourceType T>
    void setupGraphForResource(RenderNode::DescriptionMap<T> RenderNode::Descriptions::*member);

    template <ResourceType T>
    void setupGraphForRuntimeResource(RenderNode::RuntimeDescriptionMap<T> RenderNode::RuntimeDescriptions::*member);

    template <ResourceType T>
    bool prepareBarriers(const RenderNode::DescriptionMap<T> &map, std::unordered_map<Resource<T>, Barriers::Result<T>> &transientBarriers, Barriers &barriers);

    template <ResourceType T>
    bool prepareRuntimeBarriers(const RenderNode::RuntimeDescriptionMap<T> &runtimeMap, std::unordered_map<std::string, Barriers::Result<T>> &transientRuntimeBarriers, Barriers &barriers);

    template <ResourceType T>
    static std::optional<typename Desc<T>::BarrierFlags> getNextReadBarrierFlags(
        const typename Desc<T>::BarrierFlags &prev,
        const typename Desc<T>::Info &info,
        const typename Desc<T>::Desc &desc);

    template <ResourceType T>
    static std::optional<typename Desc<T>::BarrierFlags> getNextWriteBarrierFlags(
        const typename Desc<T>::BarrierFlags &prev,
        const typename Desc<T>::Info &info,
        const typename Desc<T>::Desc &desc);
};

} // namespace Physbuzz
