#pragma once

#include "../resources/defines.hpp"
#include <assimp/scene.h>
#include <glm/glm.hpp>

namespace Physbuzz {

class Model;

class Animation {
  public:
    template <typename T>
    struct Key {
        float timestamp;
        T value;
    };

    template <typename T>
    struct Segment {
        float factor;
        Key<T> prev;
        Key<T> next;
    };

    struct Channel {
        int node = -1;

        std::vector<Key<glm::vec3>> positions;
        std::vector<Key<glm::quat>> rotations;
        std::vector<Key<glm::vec3>> scales;
    };

    struct Info {
        std::string name;

        double duration;
        double ticksPerSecond;

        std::vector<Channel> channels;
        std::vector<int> channelByNodeIdx;
    };

    Animation(const Info &info);

    bool build();
    bool destroy();

    std::vector<glm::mat4> interpolate(float deltaTime) const;
    glm::mat4 interpolate(const Channel &channel, float deltaTime) const;

    const Info &getInfo() const;

  private:
    Info m_Info;

    template <typename T>
    Segment<T> findSegment(const std::vector<Key<T>> &keys, float deltaTime) const;

    glm::mat4 interpolatePosition(const Channel &channel, float deltaTime) const;
    glm::mat4 interpolateRotation(const Channel &channel, float deltaTime) const;
    glm::mat4 interpolateScale(const Channel &channel, float deltaTime) const;
};

template <>
struct IsResource<Animation> : std::true_type {};

} // namespace Physbuzz
