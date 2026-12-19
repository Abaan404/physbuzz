#pragma once

#include "../app/deletion.hpp"
#include "../ecs/system.hpp"
#include "../io/image.hpp"

namespace Physbuzz {

struct TransferBufferCopy {
    struct Region {
        std::uint64_t srcOffset;
        std::uint64_t dstOffset;
        std::uint64_t size;
    };

    Buffer srcBuffer;
    Buffer dstBuffer;
    std::vector<Region> regions;
};

struct TransferBufferWrite {
    Buffer buffer;
    std::vector<std::byte> bytes;
    std::uint64_t offset;
};

struct TransferImageWrite {
    Image image;
    std::vector<std::byte> bytes;
};

struct TransferImageFileWrite {
    Image image;
    ImageFile::Info imageFile;
};

template <typename T>
concept TransferType = std::same_as<T, TransferBufferCopy> ||
                       std::same_as<T, TransferBufferWrite> ||
                       std::same_as<T, TransferImageWrite> ||
                       std::same_as<T, TransferImageFileWrite>;

class TransferBatch {
  public:
    template <TransferType T>
    bool add(T &&transfer);

    template <TransferType T>
    const std::vector<T> &get() const;

  private:
    std::vector<TransferBufferCopy> m_BufferCopies;
    std::vector<TransferBufferWrite> m_BufferWrites;
    std::vector<TransferImageWrite> m_ImageWrites;
    std::vector<TransferImageFileWrite> m_ImageFileWrites;
};

class Transfer : public System<> {
  public:
    struct Info {
        std::size_t maxChunkSize = 64 * 1024 * 1024;
    };

    Transfer(Scene *scene, const Info &info);

    bool build() override;
    bool destroy() override;

    void submit(const TransferBatch &batch);
    void immediate(const std::function<void(vk::CommandBuffer)> &record);

    const Info getInfo() const;

  private:
    Info m_Info;

    template <typename T>
    void submit(
        const TransferBatch &batch,
        std::function<std::size_t(vk::CommandBuffer, DeletionQueue &, const T &)> record);

    template <typename T, typename Result>
    void submit(
        const TransferBatch &batch,
        std::function<std::optional<Result>(const T &)> prepare,
        std::function<std::size_t(vk::CommandBuffer, DeletionQueue &, const T &, const Result &)> record);

    struct {
        vk::CommandPool pool;
    } m_Command;

    struct {
        vk::Fence submit = nullptr;
        vk::Fence immediate = nullptr;
    } m_Fences;
};

} // namespace Physbuzz
