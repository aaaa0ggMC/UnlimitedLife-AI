#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include <ave0/image/pixels.h>

#include <algorithm>
#include <cstring>
#include <limits>

namespace ave0 {

Pixels Pixels::create(u32 width, u32 height, u8 channels, u8 fill_byte) {
    Pixels p;
    if (width == 0 || height == 0 || channels < 1 || channels > 4) {
        return p;
    }
    p.m_width    = width;
    p.m_height   = height;
    p.m_channels = channels;
    p.m_data.assign(static_cast<usize>(width) * height * channels, fill_byte);
    return p;
}

Pixels Pixels::from_bytes(
    u32 width,
    u32 height,
    u8 channels,
    std::span<const u8> bytes,
    bool source_bgra
) {
    Pixels p;
    if (width == 0 || height == 0 || channels < 1 || channels > 4) {
        return p;
    }
    const usize expected = static_cast<usize>(width) * height * channels;
    if (bytes.size() < expected) {
        return p;
    }
    p.m_width    = width;
    p.m_height   = height;
    p.m_channels = channels;
    p.m_data.assign(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(expected));
    if (source_bgra) {
        p.swap_rb();
    }
    return p;
}

Pixels Pixels::load(alib0::IOContext& io, u8 desired_channels, Reporter rep) {
    if (!io.is_open()) {
        rep.report(ErrorAve::VkImageUpload, "Pixels::load: IOContext is not open");
        return {};
    }
    if (desired_channels > 4) {
        rep.report(ErrorAve::InvalidArgument, "Pixels::load: desired_channels ({}) must be 0..4", desired_channels);
        return {};
    }
    const auto bytes = io.read_all_bytes(rep);
    if (!bytes || bytes->empty() || bytes->size() > static_cast<usize>(std::numeric_limits<int>::max())) {
        rep.report(ErrorAve::VkImageUpload, "Pixels::load: invalid encoded image buffer");
        return {};
    }

    int w = 0, h = 0, src_ch = 0;
    stbi_uc* decoded = stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(bytes->data()),
        static_cast<int>(bytes->size()),
        &w, &h, &src_ch,
        static_cast<int>(desired_channels)
    );
    if (!decoded || w <= 0 || h <= 0) {
        rep.report(ErrorAve::VkImageUpload, "Pixels::load: stbi_load_from_memory failed");
        return {};
    }

    const u8 actual_ch = desired_channels != 0 ? desired_channels : static_cast<u8>(std::clamp(src_ch, 1, 4));
    const usize total  = static_cast<usize>(w) * static_cast<usize>(h) * actual_ch;
    Pixels p = Pixels::from_bytes(
        static_cast<u32>(w),
        static_cast<u32>(h),
        actual_ch,
        std::span<const u8>(decoded, total),
        false
    );
    stbi_image_free(decoded);
    return p;
}

bool Pixels::save(
    alib0::IOContext& io,
    ImageFileFormat format,
    int jpg_quality,
    Reporter rep
) const {
    if (!valid()) {
        rep.report(ErrorAve::InvalidArgument, "Pixels::save: empty or invalid Pixels");
        return false;
    }
    if (!io.is_open()) {
        rep.report(ErrorAve::InvalidArgument, "Pixels::save: IOContext is not open");
        return false;
    }

    struct WriteSink {
        std::vector<std::byte> buf;
    } sink;
    sink.buf.reserve(m_data.size());

    const auto write_cb = [](void* context, void* data, int size) {
        if (!context || !data || size <= 0) return;
        auto* s = static_cast<WriteSink*>(context);
        const auto* src = static_cast<const std::byte*>(data);
        s->buf.insert(s->buf.end(), src, src + size);
    };

    const int w  = static_cast<int>(m_width);
    const int h  = static_cast<int>(m_height);
    const int ch = static_cast<int>(m_channels);
    int ok = 0;
    switch (format) {
    case ImageFileFormat::Png:
        ok = stbi_write_png_to_func(write_cb, &sink, w, h, ch, m_data.data(), w * ch);
        break;
    case ImageFileFormat::Tga:
        ok = stbi_write_tga_to_func(write_cb, &sink, w, h, ch, m_data.data());
        break;
    case ImageFileFormat::Jpg: {
        const int q = std::clamp(jpg_quality, 1, 100);
        ok = stbi_write_jpg_to_func(write_cb, &sink, w, h, ch, m_data.data(), q);
        break;
    }
    case ImageFileFormat::Bmp:
        ok = stbi_write_bmp_to_func(write_cb, &sink, w, h, ch, m_data.data());
        break;
    }

    if (ok == 0 || sink.buf.empty()) {
        rep.report(ErrorAve::VkImageUpload, "Pixels::save: stbi_write failed");
        return false;
    }
    return io.write_all(std::span<const std::byte>(sink.buf.data(), sink.buf.size()), rep);
}

void Pixels::fill(u8 r, u8 g, u8 b, u8 a) noexcept {
    if (!valid()) return;
    const usize count = static_cast<usize>(m_width) * m_height;
    u8* p = m_data.data();
    for (usize i = 0; i < count; ++i) {
        if (m_channels >= 1) p[0] = r;
        if (m_channels >= 2) p[1] = g;
        if (m_channels >= 3) p[2] = b;
        if (m_channels >= 4) p[3] = a;
        p += m_channels;
    }
}

void Pixels::swap_rb() noexcept {
    if (!valid() || m_channels < 3) return;
    const usize count = static_cast<usize>(m_width) * m_height;
    u8* p = m_data.data();
    for (usize i = 0; i < count; ++i) {
        std::swap(p[0], p[2]);
        p += m_channels;
    }
}

Pixels Pixels::convert_channels(u8 target_channels) const {
    if (!valid() || target_channels < 1 || target_channels > 4) {
        return {};
    }
    if (target_channels == m_channels) {
        return *this;
    }
    Pixels out = Pixels::create(m_width, m_height, target_channels, 0);
    const usize count = static_cast<usize>(m_width) * m_height;
    const u8* src = m_data.data();
    u8* dst       = out.m_data.data();
    for (usize i = 0; i < count; ++i) {
        const u8 r = (m_channels >= 1) ? src[0] : 0;
        const u8 g = (m_channels >= 2) ? src[1] : 0;
        const u8 b = (m_channels >= 3) ? src[2] : 0;
        const u8 a = (m_channels >= 4) ? src[3] : 255;
        if (target_channels >= 1) dst[0] = r;
        if (target_channels >= 2) dst[1] = g;
        if (target_channels >= 3) dst[2] = b;
        if (target_channels >= 4) dst[3] = a;
        src += m_channels;
        dst += target_channels;
    }
    return out;
}

} // namespace ave0
