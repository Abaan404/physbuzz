#include "animation.hpp"

#include <glm/ext.hpp>
#include <tracy/Tracy.hpp>

namespace Physbuzz {

Animation::Animation(const Info &info)
    : m_Info(info) {}

bool Animation::build() {
    return true;
}

bool Animation::destroy() {
    return true;
}

std::vector<glm::mat4> Animation::interpolate(float deltaTime) const {
    std::vector<glm::mat4> transforms;
    transforms.reserve(m_Info.channels.size());

    for (const auto &channel : m_Info.channels) {
        transforms.emplace_back(interpolate(channel, deltaTime));
    }

    return transforms;
}

glm::mat4 Animation::interpolate(const Channel &channel, float deltaTime) const {
    const glm::mat4 translation = interpolatePosition(channel, deltaTime);
    const glm::mat4 rotation = interpolateRotation(channel, deltaTime);
    const glm::mat4 stretch = interpolateScale(channel, deltaTime);

    return translation * rotation * stretch;
}

const Animation::Info &Animation::getInfo() const {
    return m_Info;
}

template <typename T>
Animation::Segment<T> Animation::findSegment(const std::vector<Key<T>> &keys, float deltaTime) const {
    auto it = std::upper_bound(keys.begin(), keys.end(), deltaTime, [](float deltaTime, const Key<T> &key) {
        return deltaTime < key.timestamp;
    });

    size_t nextIndex = glm::clamp<size_t>(it - keys.begin(), 1, keys.size() - 1);
    const Key<T> &prev = keys[nextIndex - 1];
    const Key<T> &next = keys[nextIndex];

    return {
        .factor = glm::clamp((deltaTime - prev.timestamp) / (next.timestamp - prev.timestamp), 0.0f, 1.0f),
        .prev = prev,
        .next = next,
    };
}

glm::mat4 Animation::interpolatePosition(const Channel &channel, float deltaTime) const {
    glm::vec3 position = {};

    if (channel.positions.size() == 1) {
        position = channel.positions[0].value;
    } else {
        Segment segment = findSegment(channel.positions, deltaTime);
        position = glm::mix(segment.prev.value, segment.next.value, segment.factor);
    }

    return glm::translate(glm::mat4(1.0f), position);
}

glm::mat4 Animation::interpolateRotation(const Channel &channel, float deltaTime) const {
    glm::quat orientation = {};

    if (channel.rotations.size() == 1) {
        orientation = channel.rotations[0].value;
    } else {
        Segment segment = findSegment(channel.rotations, deltaTime);
        orientation = glm::slerp(segment.prev.value, segment.next.value, segment.factor);
    }

    return glm::toMat4(glm::normalize(orientation));
}

glm::mat4 Animation::interpolateScale(const Channel &channel, float deltaTime) const {
    glm::vec3 scale = {};

    if (channel.scales.size() == 1) {
        scale = channel.scales[0].value;
    } else {
        Segment segment = findSegment(channel.scales, deltaTime);
        scale = glm::mix(segment.prev.value, segment.next.value, segment.factor);
    }

    return glm::scale(glm::mat4(1.0f), scale);
}

} // namespace Physbuzz
