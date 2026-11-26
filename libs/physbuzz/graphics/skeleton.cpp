#include "skeleton.hpp"

#include "transfer.hpp"

namespace Physbuzz {

Skeleton::Skeleton(const Info &info)
    : m_Info(info) {}

bool Skeleton::build() {
    bool success = true;

    std::uint64_t skinSize = m_Info.joints.size() * sizeof(VertexSkin);

    if (skinSize > 0) {
        success &= m_Buffer.build(skinSize);
    }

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

bool Skeleton::write(std::vector<VertexSkin> &&skinning, TransferBatch &batch) {
    std::vector<std::byte> skinsBytes(
        reinterpret_cast<std::byte *>(skinning.data()),
        reinterpret_cast<std::byte *>(skinning.data() + skinning.size()));

    return write(std::move(skinsBytes), batch);
}

bool Skeleton::write(std::vector<std::byte> &&skins, TransferBatch &batch) {
    return batch.add(m_Buffer, std::move(skins), 0);
}

const Buffer &Skeleton::getBuffer() const {
    return m_Buffer;
}

const Skeleton::Info &Skeleton::getInfo() const {
    return m_Info;
}

} // namespace Physbuzz
