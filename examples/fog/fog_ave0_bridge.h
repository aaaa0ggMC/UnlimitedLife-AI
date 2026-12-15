#pragma once

#include <ave0/ave0.h>
#include <alib0/data.h>
#include <alib0/data/reflect.h>
#include <alib0/io.h>
#include <alib0/log.h>
#include <alib0/clock.h>
#include <alib0/storage.h>

#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fog_bridge {

    template<class... Args>
    [[noreturn]] inline void panicf(std::format_string<Args...> fmt, Args&&... args) {
        throw std::runtime_error(std::format(fmt, std::forward<Args>(args)...));
    }

    struct LoadConfigResult {
        bool success { false };
        std::vector<std::string> recorded_errors {};
    };

    inline std::string format_load_result(const LoadConfigResult& res) {
        if (res.success) return "ok";
        if (res.recorded_errors.empty()) return "unknown error";
        std::string out;
        for (std::size_t i = 0; i < res.recorded_errors.size(); ++i) {
            if (i > 0) out += "; ";
            out += res.recorded_errors[i];
        }
        return out;
    }

    inline alib0::IOContext open_read_io(std::string_view path, alib0::Reporter rep = alib0::Reporter::silent()) {
        auto entry = alib0::load_entry(path, rep);
        if (!entry.valid()) return {};
        return entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, rep);
    }

    template<class T>
    [[nodiscard]] inline LoadConfigResult load_config_from_file(std::string_view path, T& out) {
        LoadConfigResult res;
        alib0::Error err;
        alib0::Reporter rep(err);

        auto io = open_read_io(path, rep);
        if (!io.is_open()) {
            res.recorded_errors.push_back(std::format("Cannot open '{}'", path));
            return res;
        }

        alib0::Data doc;
        if (!doc.load(io, alib0::data::JSON{}, rep)) {
            for (const auto& rec : err.records) res.recorded_errors.push_back(std::string(rec.message));
            if (res.recorded_errors.empty()) res.recorded_errors.push_back(std::format("JSON parse failed for '{}'", path));
            return res;
        }

        err.clear();
        alib0::Validator validator;
        if (!validator.validate(doc, alib0::compiled_schema_v<T>, rep)) {
            for (const auto& rec : err.records) res.recorded_errors.push_back(std::string(rec.message));
            if (res.recorded_errors.empty()) res.recorded_errors.push_back(std::format("Schema validation failed for '{}'", path));
            return res;
        }

        err.clear();
        if (!alib0::from_data(out, doc, rep)) {
            for (const auto& rec : err.records) res.recorded_errors.push_back(std::string(rec.message));
            if (res.recorded_errors.empty()) res.recorded_errors.push_back(std::format("Deserialization failed for '{}'", path));
            return res;
        }

        res.success = true;
        return res;
    }

    inline std::shared_ptr<ave0::Image> load_image_from_path(
        const ave0::Device& device,
        const ave0::UploadContext& upload,
        std::string_view path,
        VkFormat format = VK_FORMAT_R8G8B8A8_SRGB
    ) {
        alib0::Error err;
        alib0::Reporter rep(err);
        auto io = open_read_io(path, rep);
        if (!io.is_open()) return nullptr;
        auto img = std::make_shared<ave0::Image>(
            ave0::Image::create_from_io(device, upload, io, format, rep)
        );
        return img->valid() ? img : nullptr;
    }

    /// 组合 ave0::Buffer + ave0::LinearBufferArena，简化几何与 UBO/SSBO 上传
    struct GpuBuffer {
        ave0::Buffer buf;
        ave0::LinearBufferArena arena;

        bool create(
            const ave0::Device& dev,
            VkDeviceSize size,
            VkBufferUsageFlags usage,
            ave0::MemoryUsage mem_usage,
            bool persistent_map = false
        ) {
            ave0::BufferCreateInfo ci {};
            ci.size           = size;
            ci.usage          = usage;
            ci.memory_usage   = mem_usage;
            ci.persistent_map = persistent_map;
            if (!buf.create(dev, ci)) return false;
            arena = ave0::LinearBufferArena(buf.handle(), size, 0);
            return true;
        }

        template<class T>
        bool upload(const T& value) {
            return buf.write(&value, sizeof(T), 0);
        }

        template<class T>
        ave0::BufferSlice alloc_and_upload(
            const std::vector<T>& items,
            const ave0::UploadContext& upload_ctx
        ) {
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(items.size()) * sizeof(T);
            auto slice_opt = arena.allocate(bytes, 16);
            if (!slice_opt) panicf("GpuBuffer arena out of space (need {} bytes)", bytes);
            if (!upload_ctx.upload_buffer(items.data(), bytes, buf, slice_opt->offset)) {
                panicf("GpuBuffer upload_buffer failed ({} bytes)", bytes);
            }
            return *slice_opt;
        }
    };

    template<class ViewT>
    [[nodiscard]] inline std::size_t view_count(const ViewT& v) noexcept {
        std::size_t n = 0;
        v.each([&](auto&...) { ++n; });
        return n;
    }

    inline bool same_slice(const ave0::BufferSlice& a, const ave0::BufferSlice& b) noexcept {
        return a.buffer == b.buffer && a.offset == b.offset && a.size == b.size;
    }

    template<class T>
    [[nodiscard]] inline std::string to_json_str(const T& value) {
        auto doc = alib0::to_data(value);
        auto out_io = alib0::IOContext::from_memory(std::pmr::vector<std::byte>{});
        (void)doc.dump(out_io, alib0::data::JSON{});
        auto bytes = out_io.get();
        if (!bytes) return {};
        return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }

} // namespace fog_bridge
