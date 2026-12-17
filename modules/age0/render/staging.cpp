#include "../internal/context_state.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace age0::internal {

ThreadUploadSlot* ContextState::lease_upload_slot(Reporter rep) {
    if (!device.valid()) {
        rep.report(ErrorAge::NotInitialized, "ContextState::lease_upload_slot requires initialized Device");
        return nullptr;
    }

    {
        std::lock_guard lock(upload_pool_mutex);
        if (!free_upload_slots.empty()) {
            ThreadUploadSlot* reused = free_upload_slots.back();
            free_upload_slots.pop_back();
            return reused;
        }
    }

    auto slot = std::make_unique<ThreadUploadSlot>();
    slot->device_state = device.shared_state();

    const auto graphics_family = physical_device.info().indices.graphics.value_or(0);
    if (!slot->cmd_pool.create(device, ave0::CommandPoolCreateInfo { .queue_family_index = graphics_family }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to create pooled upload command pool");
        return nullptr;
    }

    auto cmds = slot->cmd_pool.allocate(1, VK_COMMAND_BUFFER_LEVEL_PRIMARY, rep);
    if (cmds.empty()) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to allocate pooled upload command buffer");
        return nullptr;
    }
    slot->cmd = cmds[0];

    VkFenceCreateInfo fci {};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device.handle(), &fci, nullptr, &slot->fence) != VK_SUCCESS) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to create pooled upload fence");
        return nullptr;
    }

    const usize chunk_bytes = std::max<usize>(config.staging_chunk_bytes, 64u * 1024u);
    if (!slot->staging.create(device, ave0::BufferCreateInfo {
            .size           = static_cast<VkDeviceSize>(chunk_bytes),
            .usage          = ave0::BufferUsage::TransferSrc,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to allocate pooled persistent staging buffer ({} bytes)", chunk_bytes);
        return nullptr;
    }
    slot->staging_ptr = slot->staging.map(rep);
    if (!slot->staging_ptr) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to map pooled staging buffer");
        return nullptr;
    }
    slot->staging_size = chunk_bytes;

    ThreadUploadSlot* raw = slot.get();
    {
        std::lock_guard lock(upload_pool_mutex);
        // 预先扩容空闲链表容量，确保 noexcept 的 release_upload_slot 永不分配或抛出异常
        free_upload_slots.reserve(upload_pool.size() + 1);
        upload_pool.push_back(std::move(slot));
    }
    return raw;
}

void ContextState::release_upload_slot(ThreadUploadSlot* slot) noexcept {
    if (!slot) return;
    std::unique_ptr<ThreadUploadSlot> retired {};
    {
        std::lock_guard lock(upload_pool_mutex);
        if (slot->fence == VK_NULL_HANDLE) {
            // 异常失效槽位：从池中摘除并在解锁后销毁，避免再次借出或析构永久等待
            for (usize i = 0; i < upload_pool.size(); ++i) {
                if (upload_pool[i].get() == slot) {
                    retired = std::move(upload_pool[i]);
                    if (i + 1 < upload_pool.size()) {
                        upload_pool[i] = std::move(upload_pool.back());
                    }
                    upload_pool.pop_back();
                    break;
                }
            }
        } else if (free_upload_slots.size() < free_upload_slots.capacity()) {
            free_upload_slots.push_back(slot);
        }
    }
    // retired 在锁外析构（其 fence 已为 VK_NULL_HANDLE）
}

bool ContextState::upload_chunks(std::span<const BufferUpload> batch, Reporter rep,
                                 ave0::Image* image, std::span<const u8> rgba) {
    VkDeviceSize size = 0;
    usize uploads = 0;
    for (const auto& item : batch) {
        if (item.bytes.empty()) continue;
        if (!item.dst.valid() || item.bytes.size() > item.dst.size() || item.bytes.size() > UINT64_MAX - size) {
            rep.report(ErrorAge::InvalidArgument, "Invalid mesh buffer upload range");
            return false;
        }
        size += item.bytes.size();
        ++uploads;
    }
    if (image) {
        const auto extent = image->extent();
        if (!batch.empty() || !extent.width || !extent.height || rgba.size() % 4 ||
            rgba.size() / 4 != u64{extent.width} * extent.height) {
            rep.report(ErrorAge::InvalidArgument, "Invalid RGBA8 chunk upload");
            return false;
        }
        size = rgba.size();
        uploads = 1;
    }
    if (!size) return true;

    ThreadUploadSlot* slot = lease_upload_slot(rep);
    if (!slot) return false;
    struct SlotGuard {
        ContextState* owner;
        ThreadUploadSlot* slot;
        ~SlotGuard() noexcept { owner->release_upload_slot(slot); }
    } guard { this, slot };

    auto discard_fence = [this](ThreadUploadSlot* s) noexcept {
        if (s->fence != VK_NULL_HANDLE) {
            vkDestroyFence(device.handle(), s->fence, nullptr);
            s->fence = VK_NULL_HANDLE;
        }
    };

    if (slot->fence == VK_NULL_HANDLE) {
        VkFenceCreateInfo fci {};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(device.handle(), &fci, nullptr, &slot->fence) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_chunks: failed to recreate upload fence");
            return false;
        }
    }

    // Each chunk may end in the middle of a buffer or span multiple destinations.
    struct Copy { VkBuffer dst; VkBufferCopy region; };
    std::vector<Copy> copies;
    copies.reserve(uploads);
    usize index = 0;
    usize offset = 0;
    VkDeviceSize uploaded = 0;
    u32 chunk_count = 0;
    const usize cur_staging_size = slot->staging_size; // 仅当前借出线程写入，读取无竞争

    while (uploaded < size) {
        // 对齐到完整像素/索引。超宽纹理允许一行跨多次提交。
        VkDeviceSize chunk = std::min<VkDeviceSize>(size - uploaded, cur_staging_size & ~usize{3});
        VkBufferImageCopy region {};
        if (image) {
            const u32 width = image->extent().width;
            const auto x = static_cast<u32>((uploaded / 4) % width);
            const auto y = static_cast<u32>((uploaded / 4) / width);
            const auto w = static_cast<u32>(std::min<VkDeviceSize>(width - x, chunk / 4));
            const auto h = x ? 1u : static_cast<u32>(chunk / 4 / w);
            chunk = VkDeviceSize{w} * h * 4;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {static_cast<i32>(x), static_cast<i32>(y), 0};
            region.imageExtent = {w, h, 1};
        }
        ++chunk_count;

        // 1. 无锁：写入本线程专属持久映射 staging buffer 并刷新非一致性内存
        copies.clear();
        if (image) {
            std::memcpy(slot->staging_ptr, rgba.data() + uploaded, chunk);
        }
        for (usize cursor = 0; !image && cursor < chunk;) {
            const auto& item = batch[index];
            const auto n = std::min<usize>(item.bytes.size() - offset, chunk - cursor);
            if (n) {
                std::memcpy(static_cast<std::byte*>(slot->staging_ptr) + cursor, item.bytes.data() + offset, n);
                copies.push_back({item.dst.handle(), {cursor, offset, n}});
                cursor += n;
                offset += n;
            }
            if (offset == item.bytes.size()) {
                ++index;
                offset = 0;
            }
        }
        if (!slot->staging.flush(0, chunk, rep)) {
            rep.report(ErrorAge::FrameFailed, "upload_chunks: staging buffer flush failed");
            return false;
        }

        // 2. 无锁：录制本线程专属 CommandBuffer（仅在录制成功后再 reset fence，防止失败留下未提交的 unsignaled fence）
        if (vkResetCommandBuffer(slot->cmd, 0) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkResetCommandBuffer failed");
            return false;
        }

        VkCommandBufferBeginInfo bi {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(slot->cmd, &bi) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkBeginCommandBuffer failed");
            return false;
        }

        if (image) {
            if (!uploaded) {
                ave0::UploadContext::cmd_transition_image_layout(slot->cmd, image->handle(), image->aspect(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            }
            vkCmdCopyBufferToImage(slot->cmd, slot->staging.handle(), image->handle(),
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            if (uploaded + chunk == size) {
                ave0::UploadContext::cmd_transition_image_layout(slot->cmd, image->handle(), image->aspect(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
        }
        for (const auto& copy : copies) {
            vkCmdCopyBuffer(slot->cmd, slot->staging.handle(), copy.dst, 1, &copy.region);
        }

        if (vkEndCommandBuffer(slot->cmd) != VK_SUCCESS) {
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkEndCommandBuffer failed");
            return false;
        }

        if (vkResetFences(device.handle(), 1, &slot->fence) != VK_SUCCESS) {
            discard_fence(slot);
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkResetFences failed");
            return false;
        }

        // 3. 极短锁：仅保护 vkQueueSubmit
        VkSubmitInfo si {};
        si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &slot->cmd;

        VkResult sub = VK_SUCCESS;
        {
            std::lock_guard lock(queue_mutex);
            sub = vkQueueSubmit(device.graphics_queue(), 1, &si, slot->fence);
        }
        if (sub != VK_SUCCESS) {
            // fence 已被 reset 但提交未成功：销毁 fence 并由 release_upload_slot 退役该槽，避免析构永久阻塞
            discard_fence(slot);
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkQueueSubmit failed ({})", static_cast<i32>(sub));
            return false;
        }

        // 4. 无锁：等待本线程专属 Fence 完成本分片拷贝
        const VkResult wait_res = vkWaitForFences(device.handle(), 1, &slot->fence, VK_TRUE, UINT64_MAX);
        if (wait_res != VK_SUCCESS) {
            if (wait_res != VK_ERROR_DEVICE_LOST) {
                std::lock_guard lock(queue_mutex);
                (void)device.wait_idle();
            }
            discard_fence(slot);
            rep.report(ErrorAge::FrameFailed, "upload_chunks: vkWaitForFences failed ({})", static_cast<i32>(wait_res));
            return false;
        }

        uploaded += chunk;
    }


    if (image) image->set_layout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // 5. 自动扩容监测：锁外分配并映射新 Staging，随后在 upload_pool_mutex 下统一发布统计与容量更新（消除数据竞争）
    usize grown_size = 0;
    const usize max_bytes = std::max(config.staging_max_chunk_bytes, cur_staging_size);
    if (config.staging_grow_chunk_threshold > 0 &&
        chunk_count >= config.staging_grow_chunk_threshold &&
        cur_staging_size < max_bytes) {
        const usize needed = (size <= std::numeric_limits<usize>::max() - 65535u)
            ? static_cast<usize>((size + 65535ULL) & ~65535ULL)
            : max_bytes;
        const usize doubled = (cur_staging_size <= std::numeric_limits<usize>::max() / 2u)
            ? (cur_staging_size * 2u)
            : max_bytes;
        const usize next_size = std::min(max_bytes, std::max(doubled, needed));
        if (next_size > cur_staging_size) {
            ave0::Buffer grown {};
            if (grown.create(device, ave0::BufferCreateInfo {
                    .size           = static_cast<VkDeviceSize>(next_size),
                    .usage          = ave0::BufferUsage::TransferSrc,
                    .memory_usage   = ave0::MemoryUsage::CpuToGpu,
                    .persistent_map = true
                }, Reporter::silent())) {
                if (void* mapped = grown.map(Reporter::silent())) {
                    slot->staging     = std::move(grown);
                    slot->staging_ptr = mapped;
                    grown_size        = next_size;
                }
            }
        }
    }

    {
        std::lock_guard lock(upload_pool_mutex);
        slot->total_uploads += uploads;
        slot->total_chunks += chunk_count;
        if (grown_size > 0) {
            slot->staging_size = grown_size;
            ++slot->auto_grows;
        }
    }

    return true;
}

} // namespace age0::internal
