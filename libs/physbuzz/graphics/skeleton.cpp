#include "skeleton.hpp"

namespace Physbuzz {

Skeleton::Skeleton(const Info &info)
    : m_Info(info) {}

const Skeleton::Info &Skeleton::getInfo() const {
    return m_Info;
}

} // namespace Physbuzz
