#pragma once

#include <alib0/io.h>

namespace alib0::internal {

    // Canonical paths alone cannot distinguish two names for the same inode.
    inline bool check_transfer_destination(const Entry& src, const Entry& dst, bool overwrite, Reporter rep) {
        if (!dst.is_disk()) return true;
        const std::filesystem::path path{std::string_view(dst.path)};
        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec);
        if (!ec && exists && !overwrite) {
            rep.report(ErrorIO::InvalidArgument, "Destination '{}' already exists", path.string());
            return false;
        }
        if (!ec && exists && src.is_disk() &&
            std::filesystem::equivalent(std::filesystem::path{std::string_view(src.path)}, path, ec)) {
            rep.report(ErrorIO::InvalidArgument, "Source and destination refer to the same file '{}'", path.string());
            return false;
        }
        if (ec) {
            rep.report(ErrorIO::FilesystemError, "Cannot verify destination '{}': {}", path.string(), ec.message());
            return false;
        }
        return true;
    }

    template<class Write>
    bool transfer_pages(IOContext& input, std::size_t chunk, Reporter rep, Write&& write) {
        const auto expected = input.size(rep);
        if (!expected) return false;
        auto pages = input.pages(chunk, rep);
        auto it = pages.begin();
        std::uint64_t total = 0;
        for (; it != pages.end(); ++it) {
            const auto page = *it;
            if (!write(page)) return false;
            total += page.size();
        }
        // A failed begin or increment already compares equal to the sentinel.
        if (it.failed()) return false;
        if (total != *expected) {
            rep.report(ErrorIO::ReadFailed, "Incomplete transfer ({} of {} bytes)", total, *expected);
            return false;
        }
        return true;
    }
}
