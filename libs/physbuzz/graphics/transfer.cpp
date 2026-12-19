#include "transfer.hpp"

#include "../app/application.hpp"
#include <condition_variable>
#include <tracy/Tracy.hpp>
#include <vulkan/vulkan_core.h>

namespace Physbuzz {

template <>
bool TransferBatch::add<TransferBufferCopy>(TransferBufferCopy &&transfer) {
    if (transfer.regions.empty()) {
        Logger::WARNING("[TransferBatch] Trying to copy empty regions");
        return false;
    }

    for (const auto &region : transfer.regions) {
        if (transfer.srcBuffer.getData().bufferInfo.size < region.size + region.srcOffset) {
            Logger::ERROR(
                "[TransferBatch] Failed to copy srcBuffer using bytes ({}) and offset ({}) of size ({})",
                region.size,
                region.srcOffset,
                transfer.srcBuffer.getData().bufferInfo.size);

            return false;
        }

        if (transfer.dstBuffer.getData().bufferInfo.size < region.size + region.dstOffset) {
            Logger::ERROR(
                "[TransferBatch] Failed to copy dstBuffer using bytes ({}) and offset ({}) of size ({})",
                region.size,
                region.dstOffset,
                transfer.dstBuffer.getData().bufferInfo.size);

            return false;
        }
    }

    m_BufferCopies.emplace_back(transfer);

    return true;
}

template <>
bool TransferBatch::add<TransferBufferWrite>(TransferBufferWrite &&transfer) {
    if (transfer.buffer.getData().bufferInfo.size < transfer.bytes.size() + transfer.offset) {
        Logger::ERROR(
            "[TransferBatch] Failed to map buffer using bytes ({}) and offset ({}) of size ({})",
            transfer.bytes.size(),
            transfer.offset,
            transfer.buffer.getData().bufferInfo.size);

        return false;
    }

    m_BufferWrites.emplace_back(transfer);

    return true;
}

template <>
bool TransferBatch::add<TransferImageWrite>(TransferImageWrite &&transfer) {
    // TODO bounds checking

    m_ImageWrites.emplace_back(transfer);

    return true;
}

template <>
bool TransferBatch::add<TransferImageFileWrite>(TransferImageFileWrite &&transfer) {
    ImageFile file = {transfer.imageFile};

    if (!file.readMeta()) {
        return false;
    }

    const ImageFile::Data &imageFileData = file.getData();
    const Image::Data &imageData = transfer.image.getData();

    if (imageData.imageInfo.extent.width != imageFileData.meta.resolution.x ||
        imageData.imageInfo.extent.height != imageFileData.meta.resolution.y ||
        imageData.imageInfo.extent.depth != 1) {
        Logger::ERROR("[Transfer] invalid image extent.");
        return false;
    }

    if (transfer.image.getInfo().arrayLayers != transfer.imageFile.files.size()) {
        Logger::ERROR("[TransferBatch] Image needs {} array layers to be written.", transfer.image.getInfo().arrayLayers);
        return false;
    }

    m_ImageFileWrites.emplace_back(transfer);

    return true;
}

template <>
const std::vector<TransferBufferCopy> &TransferBatch::get() const {
    return m_BufferCopies;
}

template <>
const std::vector<TransferBufferWrite> &TransferBatch::get() const {
    return m_BufferWrites;
}

template <>
const std::vector<TransferImageWrite> &TransferBatch::get() const {
    return m_ImageWrites;
}

template <>
const std::vector<TransferImageFileWrite> &TransferBatch::get() const {
    return m_ImageFileWrites;
}

Transfer::Transfer(Scene *scene, const Info &info)
    : System<>(scene),
      m_Info(info) {}

bool Transfer::build() {
    m_Command.pool = PBZ_VK_CHECK(App::Device.createCommandPool({
        .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
        .queueFamilyIndex = App::Indices.graphics,
    }));

    m_Fences.submit = PBZ_VK_CHECK(App::Device.createFence({
        .flags = vk::FenceCreateFlagBits::eSignaled,
    }));

    m_Fences.immediate = PBZ_VK_CHECK(App::Device.createFence({
        .flags = vk::FenceCreateFlagBits::eSignaled,
    }));

    return true;
}

bool Transfer::destroy() {
    App::Device.destroyFence(m_Fences.submit);
    App::Device.destroyFence(m_Fences.immediate);

    App::Device.destroyCommandPool(m_Command.pool);
    m_Command.pool = nullptr;

    return true;
}

template <typename T>
void Transfer::submit(
    const TransferBatch &batch,
    std::function<std::size_t(vk::CommandBuffer, DeletionQueue &, const T &)> record) {

    DeletionQueue transientQueue;

    const std::vector<T> &processes = batch.get<T>();

    std::size_t idx = 0;
    while (idx < processes.size()) {
        ZoneScopedN("Transfer/Submit/Batch");
        std::size_t chunkSize = 0;
        vk::CommandBuffer submit = nullptr;

        // prepare a buffer for this chunk
        vk::CommandBufferAllocateInfo allocateInfo = {
            .commandPool = m_Command.pool,
            .level = vk::CommandBufferLevel::ePrimary,
            .commandBufferCount = 1,
        };

        PBZ_VK_CHECK_RESULT(App::Device.allocateCommandBuffers(&allocateInfo, &submit));
        PBZ_VK_CHECK_RESULT(App::Device.resetFences(m_Fences.submit));

        PBZ_VK_CHECK_RESULT(submit.begin({
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
        }));

        while (idx < processes.size() && chunkSize < m_Info.maxChunkSize) {
            chunkSize += record(submit, transientQueue, processes.at(idx));
            idx++;
        }

        PBZ_VK_CHECK_RESULT(submit.end());

        // submit
        const vk::SubmitInfo submitInfo = {
            .commandBufferCount = 1,
            .pCommandBuffers = &submit,
        };

        PBZ_VK_CHECK_RESULT(App::Queues.graphics.submit(submitInfo, m_Fences.submit));

        // wait for submission
        PBZ_VK_CHECK_RESULT(App::Device.waitForFences(m_Fences.submit, vk::True, std::numeric_limits<std::uint64_t>::max()));
        PBZ_VK_CHECK_RESULT(App::Device.resetFences(m_Fences.submit));

        // free the buffer
        App::Device.freeCommandBuffers(m_Command.pool, 1, &submit);
        submit = nullptr;

        transientQueue.flush();
    }
}

template <typename T, typename Result>
void Transfer::submit(
    const TransferBatch &batch,
    std::function<std::optional<Result>(const T &)> prepare,
    std::function<std::size_t(vk::CommandBuffer, DeletionQueue &, const T &, const Result &)> record) {

    DeletionQueue transientQueue;
    std::vector<std::jthread> threads;

    std::mutex completedMutex;
    std::condition_variable completedCondition;
    std::vector<std::tuple<std::size_t, std::optional<Result>>> completed;

    const std::vector<T> processes = batch.get<T>();

    for (std::size_t i = 0; i < batch.get<T>().size(); i++) {
        threads.push_back(
            std::jthread([&prepare, &processes, &completed, &completedCondition, &completedMutex, i]() {
                const T &write = processes.at(i);
                const std::optional<Result> &result = prepare(write);

                {
                    std::lock_guard lock(completedMutex);
                    completed.emplace_back(std::make_tuple(i, std::move(result)));
                }

                completedCondition.notify_one();
            }));
    }

    std::size_t threadIdx = 0;
    while (threadIdx < threads.size()) {
        ZoneScopedN("Transfer/Submit/Batch");
        std::size_t chunkSize = 0;
        vk::CommandBuffer submit = nullptr;

        // prepare a buffer for this chunk
        vk::CommandBufferAllocateInfo allocateInfo = {
            .commandPool = m_Command.pool,
            .level = vk::CommandBufferLevel::ePrimary,
            .commandBufferCount = 1,
        };

        PBZ_VK_CHECK_RESULT(App::Device.allocateCommandBuffers(&allocateInfo, &submit));
        PBZ_VK_CHECK_RESULT(App::Device.resetFences(m_Fences.submit));

        PBZ_VK_CHECK_RESULT(submit.begin({
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
        }));

        while (threadIdx < threads.size() && chunkSize < m_Info.maxChunkSize) {
            std::unique_lock lock(completedMutex);
            completedCondition.wait(lock, [&completed] {
                return !completed.empty();
            });

            auto [index, result] = std::move(completed.back());

            completed.pop_back();

            if (result) {
                chunkSize += record(submit, transientQueue, processes.at(index), *result);
            }

            threadIdx++;
        }

        PBZ_VK_CHECK_RESULT(submit.end());

        // submit
        const vk::SubmitInfo submitInfo = {
            .commandBufferCount = 1,
            .pCommandBuffers = &submit,
        };

        PBZ_VK_CHECK_RESULT(App::Queues.graphics.submit(submitInfo, m_Fences.submit));

        // wait for submission
        PBZ_VK_CHECK_RESULT(App::Device.waitForFences(m_Fences.submit, vk::True, std::numeric_limits<std::uint64_t>::max()));
        PBZ_VK_CHECK_RESULT(App::Device.resetFences(m_Fences.submit));

        // free the buffer
        App::Device.freeCommandBuffers(m_Command.pool, 1, &submit);
        submit = nullptr;

        transientQueue.flush();
    }
}

void Transfer::submit(const TransferBatch &batch) {
    ZoneScopedN("Transfer/Submit");

    submit<TransferBufferWrite>(
        batch,
        [](vk::CommandBuffer submit, DeletionQueue &transientQueue, const TransferBufferWrite &write) {
            ZoneScopedN("Transfer/Buffer");
            vk::BufferMemoryBarrier2 barrier = {
                .srcStageMask = vk::PipelineStageFlagBits2::eHost,
                .srcAccessMask = vk::AccessFlagBits2::eHostWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .buffer = write.buffer.getData().buffer,
                .offset = write.offset,
                .size = write.bytes.size(),
            };

            submit.pipelineBarrier2({
                .dependencyFlags = {},
                .bufferMemoryBarrierCount = 1,
                .pBufferMemoryBarriers = &barrier,
            });

            if (!write.buffer.map(submit, &transientQueue, write.bytes, write.offset)) {
                Logger::ERROR(
                    "[Transfer] Failed to map buffer using bytes ({}) and offset ({}) of size ({})",
                    write.bytes.size(),
                    write.offset,
                    write.buffer.getData().bufferInfo.size);

                return 0ul;
            }

            return write.bytes.size();
        });

    submit<TransferBufferCopy>(
        batch,
        [](vk::CommandBuffer submit, DeletionQueue &transientQueue, const TransferBufferCopy &copy) {
            ZoneScopedN("Transfer/Copy");
            std::vector<vk::BufferCopy> regions;
            regions.reserve(copy.regions.size());

            std::vector<vk::BufferMemoryBarrier2> barriers;
            barriers.reserve(copy.regions.size() * 2);

            for (const auto &region : copy.regions) {
                regions.emplace_back<vk::BufferCopy>({
                    .srcOffset = region.srcOffset,
                    .dstOffset = region.dstOffset,
                    .size = region.size,
                });

                barriers.insert(
                    barriers.end(),
                    {
                        vk::BufferMemoryBarrier2{
                            .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
                            .buffer = copy.srcBuffer.getData().buffer,
                            .offset = region.srcOffset,
                            .size = region.size,
                        },
                        vk::BufferMemoryBarrier2{
                            .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                            .buffer = copy.dstBuffer.getData().buffer,
                            .offset = region.dstOffset,
                            .size = region.size,
                        },
                    });
            }

            submit.pipelineBarrier2({
                .dependencyFlags = {},
                .bufferMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size()),
                .pBufferMemoryBarriers = barriers.data(),
            });

            submit.copyBuffer(
                copy.srcBuffer.getData().buffer,
                copy.dstBuffer.getData().buffer,
                regions);

            // Note: technically chunksize is irrelevant here since there is no host copy here.
            return 0;
        });

    submit<TransferImageWrite>(
        batch,
        [](vk::CommandBuffer submit, DeletionQueue &transientQueue, const TransferImageWrite &write) {
            ZoneScopedN("Transfer/Image");
            const Image::Data &imageData = write.image.getData();
            const Image::Info &imageInfo = write.image.getInfo();

            vk::ImageMemoryBarrier2 barrierPre = {
                .srcStageMask = vk::PipelineStageFlagBits2::eHost,
                .srcAccessMask = vk::AccessFlagBits2::eHostWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eTransferDstOptimal,
                .image = imageData.image,
                .subresourceRange = {
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = imageInfo.mipLevels,
                    .baseArrayLayer = 0,
                    .layerCount = imageInfo.arrayLayers,
                },
            };

            submit.pipelineBarrier2({
                .imageMemoryBarrierCount = 1,
                .pImageMemoryBarriers = &barrierPre,
            });

            if (!write.image.map(submit, &transientQueue, write.bytes)) {
                Logger::ERROR("[Transfer] Failed to map image.");
                return 0ul;
            }

            glm::ivec2 mipResolution = {imageData.imageInfo.extent.width, imageData.imageInfo.extent.height};

            for (uint32_t i = 1; i < imageInfo.mipLevels; i++) {
                vk::ImageMemoryBarrier2 barrierPre = {
                    .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                    .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
                    .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                    .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .image = imageData.image,
                    .subresourceRange = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .baseMipLevel = i - 1,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                };

                submit.pipelineBarrier2({
                    .imageMemoryBarrierCount = 1,
                    .pImageMemoryBarriers = &barrierPre,
                });

                glm::ivec2 nextMipResolution = glm::max(glm::ivec2{1}, mipResolution / 2);

                vk::ImageBlit2 blit = {
                    .srcSubresource = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .mipLevel = i - 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                    .srcOffsets = {{vk::Offset3D{0, 0, 0}, vk::Offset3D{mipResolution.x, mipResolution.y, 1}}},
                    .dstSubresource = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .mipLevel = i,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                    .dstOffsets = {{vk::Offset3D{0, 0, 0}, vk::Offset3D{nextMipResolution.x, nextMipResolution.y, 1}}},
                };

                submit.blitImage2({
                    .srcImage = imageData.image,
                    .srcImageLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .dstImage = imageData.image,
                    .dstImageLayout = vk::ImageLayout::eTransferDstOptimal,
                    .regionCount = 1,
                    .pRegions = &blit,
                    .filter = vk::Filter::eLinear,
                });

                vk::ImageMemoryBarrier2 barrierPost = {
                    .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
                    .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                    .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
                    .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                    .image = imageData.image,
                    .subresourceRange = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .baseMipLevel = i - 1,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                };

                submit.pipelineBarrier2({
                    .imageMemoryBarrierCount = 1,
                    .pImageMemoryBarriers = &barrierPost,
                });

                mipResolution = nextMipResolution;
            }

            vk::ImageMemoryBarrier2 barrierPost = {
                .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
                .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = imageData.image,
                .subresourceRange = {
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = imageInfo.mipLevels - 1,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = imageInfo.arrayLayers,
                },
            };

            submit.pipelineBarrier2({
                .imageMemoryBarrierCount = 1,
                .pImageMemoryBarriers = &barrierPost,
            });

            return write.bytes.size();
        });

    submit<TransferImageFileWrite, ImageFile::Data>(
        batch,
        [](const TransferImageFileWrite &write) -> std::optional<ImageFile::Data> {
            ZoneScopedN("Transfer/ImageFile/Read");

            for (const auto &file : write.imageFile.files) {
                ZoneText(file.path.c_str(), file.path.string().size());
            }

            ImageFile imageFile = {write.imageFile};

            if (!imageFile.read()) {
                return std::nullopt;
            }

            return std::make_optional(imageFile.getData());
        },
        [](vk::CommandBuffer submit, DeletionQueue &transientQueue, const TransferImageFileWrite &write, const ImageFile::Data &data) {
            ZoneScopedN("Transfer/ImageFile");

            for (const auto &file : write.imageFile.files) {
                ZoneText(file.path.c_str(), file.path.string().size());
            }

            const Image::Data &imageData = write.image.getData();
            const Image::Info &imageInfo = write.image.getInfo();

            vk::ImageMemoryBarrier2 barrierPre = {
                .srcStageMask = vk::PipelineStageFlagBits2::eHost,
                .srcAccessMask = vk::AccessFlagBits2::eHostWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eTransferDstOptimal,
                .image = imageData.image,
                .subresourceRange = {
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = imageInfo.mipLevels,
                    .baseArrayLayer = 0,
                    .layerCount = imageInfo.arrayLayers,
                },
            };

            submit.pipelineBarrier2({
                .imageMemoryBarrierCount = 1,
                .pImageMemoryBarriers = &barrierPre,
            });

            if (!write.image.map(submit, &transientQueue, data.image)) {
                Logger::ERROR("[Transfer] Failed to map image.");
                return 0ul;
            }

            glm::ivec2 mipResolution = {imageData.imageInfo.extent.width, imageData.imageInfo.extent.height};

            for (uint32_t i = 1; i < imageInfo.mipLevels; i++) {
                vk::ImageMemoryBarrier2 barrierPre = {
                    .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                    .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
                    .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                    .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .image = imageData.image,
                    .subresourceRange = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .baseMipLevel = i - 1,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                };

                submit.pipelineBarrier2({
                    .imageMemoryBarrierCount = 1,
                    .pImageMemoryBarriers = &barrierPre,
                });

                glm::ivec2 nextMipResolution = glm::max(glm::ivec2{1}, mipResolution / 2);

                vk::ImageBlit2 blit = {
                    .srcSubresource = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .mipLevel = i - 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                    .srcOffsets = {{vk::Offset3D{0, 0, 0}, vk::Offset3D{mipResolution.x, mipResolution.y, 1}}},
                    .dstSubresource = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .mipLevel = i,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                    .dstOffsets = {{vk::Offset3D{0, 0, 0}, vk::Offset3D{nextMipResolution.x, nextMipResolution.y, 1}}},
                };

                submit.blitImage2({
                    .srcImage = imageData.image,
                    .srcImageLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .dstImage = imageData.image,
                    .dstImageLayout = vk::ImageLayout::eTransferDstOptimal,
                    .regionCount = 1,
                    .pRegions = &blit,
                    .filter = vk::Filter::eLinear,
                });

                vk::ImageMemoryBarrier2 barrierPost = {
                    .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                    .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
                    .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                    .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
                    .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                    .image = imageData.image,
                    .subresourceRange = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .baseMipLevel = i - 1,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = imageInfo.arrayLayers,
                    },
                };

                submit.pipelineBarrier2({
                    .imageMemoryBarrierCount = 1,
                    .pImageMemoryBarriers = &barrierPost,
                });

                mipResolution = nextMipResolution;
            }

            vk::ImageMemoryBarrier2 barrierPost = {
                .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
                .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = imageData.image,
                .subresourceRange = {
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = imageInfo.mipLevels - 1,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = imageInfo.arrayLayers,
                },
            };

            submit.pipelineBarrier2({
                .imageMemoryBarrierCount = 1,
                .pImageMemoryBarriers = &barrierPost,
            });

            return data.meta.size;
        });
}

void Transfer::immediate(const std::function<void(vk::CommandBuffer)> &record) {
    // prepare the command buffer
    vk::CommandBuffer immediate = nullptr;

    // create immediate buffers
    vk::CommandBufferAllocateInfo allocateInfo = {
        .commandPool = m_Command.pool,
        .commandBufferCount = 1,
    };

    PBZ_VK_CHECK_RESULT(App::Device.allocateCommandBuffers(&allocateInfo, &immediate));
    PBZ_VK_CHECK_RESULT(App::Device.resetFences(m_Fences.immediate));

    PBZ_VK_CHECK_RESULT(immediate.begin({
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    }));

    record(immediate);

    PBZ_VK_CHECK_RESULT(immediate.end());

    vk::SubmitInfo submitInfo = {
        .commandBufferCount = 1,
        .pCommandBuffers = &immediate,
    };

    PBZ_VK_CHECK_RESULT(App::Queues.graphics.submit(submitInfo, m_Fences.immediate));
    PBZ_VK_CHECK_RESULT(App::Device.waitForFences(m_Fences.immediate, vk::True, std::numeric_limits<std::uint64_t>::max()));

    App::Device.freeCommandBuffers(m_Command.pool, 1, &immediate);
    immediate = nullptr;
}

const Transfer::Info Transfer::getInfo() const {
    return m_Info;
}

} // namespace Physbuzz
