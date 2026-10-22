#pragma once

#include <chrono>

namespace Physbuzz {

class Scene;

class Clock {
  public:
    using Duration = std::chrono::nanoseconds;

    Clock();

    Duration tick();
    Duration getDelta() const;
    Duration getTime() const;

  private:
    std::chrono::time_point<std::chrono::steady_clock> m_Init;
    std::chrono::time_point<std::chrono::steady_clock> m_Prev;
    std::chrono::steady_clock::duration m_Delta;
};

} // namespace Physbuzz
