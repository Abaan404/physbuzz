#pragma once

#include "../resources/defines.hpp"
#include <glm/glm.hpp>

namespace Physbuzz {

class Skeleton {
  public:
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

    const Info &getInfo() const;

  private:
    Info m_Info;
};

template <>
struct IsResource<Skeleton> : std::true_type {};

} // namespace Physbuzz
