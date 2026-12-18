#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <zlib.h>

namespace zip_fixture {
    // 供正确性与性能测试构造可控的 ZIP32，包括流式写入器的数据描述符。
    struct Builder {
        std::string local, central;
        std::uint16_t count = 0;

        static void put(std::string& out, std::uint32_t value, int bytes = 4) {
            for (int i = 0; i < bytes; ++i) out += static_cast<char>(value >> (8 * i));
        }

        static std::string compress(std::string_view data) {
            z_stream z {};
            if (deflateInit2(&z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
                throw std::runtime_error("deflate init");
            std::string out(deflateBound(&z, data.size()), '\0');
            z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
            z.avail_in = data.size();
            z.next_out = reinterpret_cast<Bytef*>(out.data());
            z.avail_out = out.size();
            const int rc = deflate(&z, Z_FINISH);
            deflateEnd(&z);
            if (rc != Z_STREAM_END) throw std::runtime_error("deflate");
            out.resize(z.total_out);
            return out;
        }

        void add(std::string_view name, std::string_view data, bool deflated = false, bool descriptor = false) {
            const auto offset = local.size();
            const auto packed = deflated ? compress(data) : std::string(data);
            std::string common, sizes;
            put(common, 20, 2);
            put(common, 0x800 | (descriptor ? 8 : 0), 2);
            put(common, deflated ? 8 : 0, 2);
            put(common, 0x00210000);
            put(sizes, crc32(0, reinterpret_cast<const Bytef*>(data.data()), data.size()));
            put(sizes, packed.size());
            put(sizes, data.size());
            put(local, 0x04034b50);
            local += common + (descriptor ? std::string(12, '\0') : sizes);
            put(local, name.size());
            local += name;
            local += packed;
            if (descriptor) {
                put(local, 0x08074b50);
                local += sizes;
            }
            put(central, 0x02014b50);
            put(central, 0x0314, 2);
            central += common + sizes;
            put(central, name.size());
            central.append(10, '\0');
            put(central, offset);
            central += name;
            ++count;
        }

        std::string finish(std::string_view comment = {}) const {
            std::string zip = local + central;
            put(zip, 0x06054b50);
            put(zip, 0);
            put(zip, count, 2);
            put(zip, count, 2);
            put(zip, central.size());
            put(zip, local.size());
            put(zip, comment.size(), 2);
            zip += comment;
            return zip;
        }
    };
}
