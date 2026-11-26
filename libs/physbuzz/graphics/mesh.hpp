#pragma once

#include "../math/bounding.hpp"
#include "../resources/defines.hpp"
#include "memory.hpp"

namespace Physbuzz {

class TransferBatch;
struct RenderContext;

template <typename T>
concept VertexAttributeFormatType =
    std::is_class_v<T> &&
    std::is_trivial_v<T> &&
    std::is_standard_layout_v<T>;

using Index = std::uint32_t;

template <typename T>
struct Geometry {
    std::vector<T> vertices;
    std::vector<Index> indices;
};

class VertexDescription {
  public:
    using Format = vk::Format;
    using InputRate = vk::VertexInputRate;

    struct Attribute {
        Format format;
        std::uint32_t size;
        std::uint32_t offset;
    };

    struct Info {
        std::vector<Attribute> attributes;
        std::uint32_t size;
        std::uint32_t binding = 0;
        InputRate inputRate = InputRate::eVertex;
    };

    struct Data {
        vk::VertexInputBindingDescription binding;
        std::vector<vk::VertexInputAttributeDescription> attributes;
    };

    VertexDescription(const Info &info);

    const Info &getInfo() const;
    const Data &getData() const;

  private:
    Info m_Info;
    Data m_Data;
};

class Mesh {
  public:
    struct SubMesh {
        AABB bounding;
        std::uint32_t nodeIndex;
        std::uint32_t indexCount;
        std::uint32_t firstIndex;
        std::int32_t vertexOffset;
    };

    struct Info {
        const VertexDescription *description;
        std::uint32_t vertexCount;
        std::uint32_t indexCount;

        std::vector<SubMesh> submeshes;
    };

    Mesh(const Info &info);

    bool build();
    bool destroy();

    template <typename T>
    bool write(Geometry<T> &&geometry, TransferBatch &batch) {
        std::vector<std::byte> vertexBytes(
            reinterpret_cast<std::byte *>(geometry.vertices.data()),
            reinterpret_cast<std::byte *>(geometry.vertices.data() + geometry.vertices.size()));

        std::vector<std::byte> indexBytes(
            reinterpret_cast<std::byte *>(geometry.indices.data()),
            reinterpret_cast<std::byte *>(geometry.indices.data() + geometry.indices.size()));

        return write(std::move(vertexBytes), std::move(indexBytes), batch);
    }

    bool write(std::vector<std::byte> &&vertices, std::vector<std::byte> &&indices, TransferBatch &batch);

    void bind(const RenderContext &context) const;

    const Info &getInfo() const;
    const Buffer &getBuffer() const;

  private:
    Info m_Info;

    Buffer m_Buffer = {{
        .usage = Buffer::UsageFlags::eVertexBuffer |
                 Buffer::UsageFlags::eIndexBuffer,
    }};
};

template <>
struct IsResource<Mesh> : std::true_type {};

} // namespace Physbuzz
