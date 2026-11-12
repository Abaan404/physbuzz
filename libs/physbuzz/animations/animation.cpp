#include "animation.hpp"

#include "../graphics/model.hpp"
#include "../io/logging.hpp"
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
        transforms.emplace_back(interpolate(channel.node, deltaTime));
    }

    return transforms;
}

glm::mat4 Animation::interpolate(std::uint32_t nodeId, float deltaTime) const {

}

const Animation::Info &Animation::getInfo() const {
    return m_Info;
}

} // namespace Physbuzz
