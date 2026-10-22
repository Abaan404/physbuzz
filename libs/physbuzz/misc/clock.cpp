#include "clock.hpp"

#include <tracy/Tracy.hpp>

namespace Physbuzz {

Clock::Clock() {
    m_Init = std::chrono::steady_clock::now();
    m_Prev = m_Init;
}

Clock::Duration Clock::getTime() const {
    auto now = std::chrono::steady_clock::now();
    return now - m_Init;
}

Clock::Duration Clock::getDelta() const {
    return m_Delta;
}

Clock::Duration Clock::tick() {
    auto now = std::chrono::steady_clock::now();
    m_Delta = now - m_Prev;
    m_Prev = now;

    return m_Delta;
}

} // namespace Physbuzz
