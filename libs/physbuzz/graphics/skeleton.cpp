#include "skeleton.hpp"

#include "transfer.hpp"

namespace Physbuzz {

Skeleton::Skeleton(const Info &info)
    : m_Info(info) {}

bool Skeleton::build() {
    bool success = true;

    std::uint64_t boneSize = m_Info.jointsByName.size() * sizeof(VertexSkin);

    success &= m_Buffer.build(boneSize);

    if (!success) {
        destroy();
        return false;
    }

    return true;
}

bool Skeleton::destroy() {
    bool success = true;

    success &= m_Buffer.destroy();

    return success;
}

bool Skeleton::write(std::vector<VertexSkin> &&bones, TransferBatch &batch) {
    std::vector<std::byte> boneBytes(
        reinterpret_cast<std::byte *>(bones.data()),
        reinterpret_cast<std::byte *>(bones.data() + bones.size()));

    return write(std::move(boneBytes), batch);
}

bool Skeleton::write(std::vector<std::byte> &&bones, TransferBatch &batch) {
    return batch.add(m_Buffer, std::move(bones), 0);
}

const Buffer &Skeleton::getBuffer() const {
    return m_Buffer;
}

const Skeleton::Info &Skeleton::getInfo() const {
    return m_Info;
}

} // namespace Physbuzz
