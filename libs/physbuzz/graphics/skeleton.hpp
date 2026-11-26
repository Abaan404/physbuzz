#pragma once

#include "../resources/defines.hpp"
#include "memory.hpp"

namespace Physbuzz {

class TransferBatch;
struct RenderContext;

class Skeleton {
  public:
    struct VertexSkin {
        std::array<int, 4> joints = {-1, -1, -1, -1};
        std::array<float, 4> weights = {0.0f, 0.0f, 0.0f, 0.0f};
    };

    struct Node {
        int parent;
        int joint;

        glm::mat4 transform;
        glm::mat4 normalTransform;
    };

    struct Joint {
        glm::mat4 offset;
    };

    struct Info {
        std::vector<Node> nodes;
        std::vector<Joint> joints;

        std::unordered_map<std::string, std::size_t> nodeIdxByNames;
        std::unordered_map<std::string, std::size_t> jointIdxByName;
    };

    Skeleton(const Info &info);

    bool build();
    bool destroy();

    bool write(std::vector<VertexSkin> &&skins, TransferBatch &batch);
    bool write(std::vector<std::byte> &&skins, TransferBatch &batch);

    const Buffer &getBuffer() const;
    const Info &getInfo() const;

  private:
    Info m_Info;

    Buffer m_Buffer = {{}};
};

template <>
struct IsResource<Skeleton> : std::true_type {};

} // namespace Physbuzz
