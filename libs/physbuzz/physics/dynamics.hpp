#pragma once

#include "../ecs/system.hpp"
#include "../misc/clock.hpp"
#include "../render/defines.hpp"
#include "components/rigidbody.hpp"

namespace Physbuzz {

class Dynamics : public System<TransformComponent, RigidBodyComponent> {
  public:
    struct Info {
        Clock::Duration deltaTime = std::chrono::duration<int, std::milli>(10);
        glm::vec3 gravity = {0.0f, 0.0f, 0.0f};
    };

    Dynamics(Scene *scene, const Info &info);
    ~Dynamics();

    void tick();

  private:
    Info m_Info;

    Clock m_Clock;
    Clock::Duration m_AccumulatedTime = {};

    void tickMotion(ObjectID object, float deltaTime) const;
};

} // namespace Physbuzz
