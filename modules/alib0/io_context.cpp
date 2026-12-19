#include <alib0/io.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

#if defined(__ANDROID__)
    #include <android/asset_manager.h>
#endif

#if defined(__linux__) && !defined(__ANDROID__) && defined(ALIB0_HAS_IO_URING) && ALIB0_HAS_IO_URING
    #include <liburing.h>
    #define ALIB0_INTERNAL_IO_URING_ENABLED 1
#else
    #define ALIB0_INTERNAL_IO_URING_ENABLED 0
#endif

namespace alib0 {

    namespace {

        constexpr std::uint8_t kSlotFree = 0;
        constexpr std::uint8_t kSlotPending = 1;
        constexpr std::uint8_t kSlotCompleted = 2;

        inline bool mode_can_read(OpenMode m) noexcept {
            return m == OpenMode::Read || m == OpenMode::ReadWrite || m == OpenMode::ReadWriteCreate;
        }

        inline bool mode_can_write(OpenMode m) noexcept {
            return m == OpenMode::Write || m == OpenMode::Append ||
                   m == OpenMode::ReadWrite || m == OpenMode::ReadWriteCreate;
        }

        inline const char* mode_to_fopen_str(OpenMode m) noexcept {
            switch (m) {
            case OpenMode::Read:            return "rb";
            case OpenMode::Write:           return "wb";
            case OpenMode::Append:          return "ab";
            case OpenMode::ReadWrite:       return "r+b";
            case OpenMode::ReadWriteCreate: return "w+b";
            default:                        return "rb";
            }
        }

#if !defined(_WIN32)
        inline int mode_to_posix_flags(OpenMode m) noexcept {
            int flags = O_CLOEXEC;
            switch (m) {
            case OpenMode::Read:            return flags | O_RDONLY;
            case OpenMode::Write:           return flags | O_WRONLY | O_CREAT | O_TRUNC;
            case OpenMode::Append:          return flags | O_WRONLY | O_CREAT | O_APPEND;
            case OpenMode::ReadWrite:       return flags | O_RDWR;
            case OpenMode::ReadWriteCreate: return flags | O_RDWR | O_CREAT | O_TRUNC;
            default:                        return flags | O_RDONLY;
            }
        }
#endif

        inline int seek_file_64(std::FILE* fp, std::uint64_t offset, int origin) noexcept {
#if defined(_WIN32)
            return _fseeki64(fp, static_cast<__int64>(offset), origin);
#else
            return fseeko(fp, static_cast<off_t>(offset), origin);
#endif
        }

        inline std::int64_t tell_file_64(std::FILE* fp) noexcept {
#if defined(_WIN32)
            return static_cast<std::int64_t>(_ftelli64(fp));
#else
            return static_cast<std::int64_t>(ftello(fp));
#endif
        }

        inline IOResult make_error_result(ErrorIO err, int sys_err = 0) noexcept {
            IOResult r;
            r.bytes = 0;
            r.error_code = static_cast<std::int64_t>(err);
            r.sys_errno = sys_err;
            r.eof = false;
            return r;
        }

        inline std::uint64_t pack_user_data(std::uint32_t slot, std::uint32_t gen) noexcept {
            return (static_cast<std::uint64_t>(gen) << 32) | static_cast<std::uint64_t>(slot);
        }

        inline std::uint32_t unpack_slot(std::uint64_t ud) noexcept {
            return static_cast<std::uint32_t>(ud & 0xFFFF'FFFFULL);
        }

        inline std::uint32_t unpack_gen(std::uint64_t ud) noexcept {
            return static_cast<std::uint32_t>(ud >> 32);
        }

        struct AsyncSlot {
            std::atomic<std::uint8_t> state { kSlotFree };
            std::uint32_t generation = 1;
            IOOpKind kind = IOOpKind::None;
            std::size_t requested = 0;
            IOResult result {};
#if defined(_WIN32)
            OVERLAPPED overlapped {};
            HANDLE event_handle = nullptr;
#endif
        };

        // 轻量级共享异步工作线程池（Android 默认异步后端 & 跨平台无 io_uring 回退）
        class AsyncWorkerPool {
        public:
            struct Job {
                AsyncSlot* slot = nullptr;
                IOOpKind kind = IOOpKind::None;
                void* buf = nullptr;
                std::size_t len = 0;
                std::uint64_t offset = 0;
                bool is_append = false;
#if !defined(_WIN32)
                int fd = -1;
#else
                std::FILE* fp = nullptr;
                std::mutex* fp_mtx = nullptr;
#endif
            };

            static AsyncWorkerPool& instance() {
                static AsyncWorkerPool pool;
                return pool;
            }

            void enqueue(Job job) {
                {
                    std::lock_guard<std::mutex> lock(m_mtx);
                    ensure_started_locked();
                    m_queue.push_back(job);
                }
                m_cv.notify_one();
            }

            void wait_slot(AsyncSlot& slot) noexcept {
                if (slot.state.load(std::memory_order_acquire) != kSlotPending) {
                    return;
                }
                std::unique_lock<std::mutex> lock(m_done_mtx);
                m_done_cv.wait(lock, [&slot]() {
                    return slot.state.load(std::memory_order_acquire) != kSlotPending;
                });
            }

        private:
            AsyncWorkerPool() = default;

            ~AsyncWorkerPool() {
                {
                    std::lock_guard<std::mutex> lock(m_mtx);
                    m_stopping = true;
                }
                m_cv.notify_all();
                for (auto& t : m_workers) {
                    if (t.joinable()) {
                        t.join();
                    }
                }
            }

            void ensure_started_locked() {
                if (!m_workers.empty()) {
                    return;
                }
                constexpr std::size_t kWorkerCount = 2;
                m_workers.reserve(kWorkerCount);
                for (std::size_t i = 0; i < kWorkerCount; ++i) {
                    m_workers.emplace_back([this]() { worker_loop(); });
                }
            }

            void execute_job(const Job& job) noexcept {
                IOResult res;
#if !defined(_WIN32)
                if (job.kind == IOOpKind::Read) {
                    ssize_t n = 0;
                    do {
                        n = ::pread(job.fd, job.buf, job.len, static_cast<off_t>(job.offset));
                    } while (n < 0 && errno == EINTR);
                    if (n < 0) {
                        res = make_error_result(ErrorIO::ReadFailed, errno);
                    } else {
                        res.bytes = static_cast<std::size_t>(n);
                        res.eof = (job.len > 0 && n == 0);
                    }
                } else {
                    ssize_t n = 0;
                    if (job.is_append) {
                        do {
                            n = ::write(job.fd, job.buf, job.len);
                        } while (n < 0 && errno == EINTR);
                    } else {
                        do {
                            n = ::pwrite(job.fd, job.buf, job.len, static_cast<off_t>(job.offset));
                        } while (n < 0 && errno == EINTR);
                    }
                    if (n < 0) {
                        res = make_error_result(ErrorIO::WriteFailed, errno);
                    } else {
                        res.bytes = static_cast<std::size_t>(n);
                    }
                }
#else
                std::lock_guard<std::mutex> f_lock(*job.fp_mtx);
                if (job.kind == IOOpKind::Read) {
                    if (seek_file_64(job.fp, job.offset, SEEK_SET) != 0) {
                        res = make_error_result(ErrorIO::ReadFailed, errno);
                    } else {
                        const std::size_t n = std::fread(job.buf, 1, job.len, job.fp);
                        if (n == 0 && job.len > 0 && std::ferror(job.fp)) {
                            res = make_error_result(ErrorIO::ReadFailed, errno);
                            std::clearerr(job.fp);
                        } else {
                            res.bytes = n;
                            res.eof = (job.len > 0 && n == 0);
                        }
                    }
                } else {
                    if (!job.is_append && seek_file_64(job.fp, job.offset, SEEK_SET) != 0) {
                        res = make_error_result(ErrorIO::WriteFailed, errno);
                    } else {
                        const std::size_t n = std::fwrite(job.buf, 1, job.len, job.fp);
                        if (n < job.len && std::ferror(job.fp)) {
                            res = make_error_result(ErrorIO::WriteFailed, errno);
                            std::clearerr(job.fp);
                        } else {
                            res.bytes = n;
                        }
                    }
                }
#endif
                job.slot->result = res;
                {
                    std::lock_guard<std::mutex> lock(m_done_mtx);
                    job.slot->state.store(kSlotCompleted, std::memory_order_release);
                }
                m_done_cv.notify_all();
            }

            void worker_loop() {
                for (;;) {
                    Job job;
                    {
                        std::unique_lock<std::mutex> lock(m_mtx);
                        m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
                        if (m_stopping && m_queue.empty()) {
                            return;
                        }
                        job = m_queue.front();
                        m_queue.pop_front();
                    }
                    execute_job(job);
                }
            }

            std::mutex m_mtx;
            std::condition_variable m_cv;
            std::mutex m_done_mtx;
            std::condition_variable m_done_cv;
            std::deque<Job> m_queue;
            std::vector<std::thread> m_workers;
            bool m_stopping = false;
        };

#if defined(_WIN32)
        inline std::wstring utf8_to_wide(std::string_view sv) {
            if (sv.empty()) {
                return {};
            }
            const int len = MultiByteToWideChar(
                CP_UTF8, 0, sv.data(), static_cast<int>(sv.size()), nullptr, 0
            );
            if (len <= 0) {
                return {};
            }
            std::wstring out(static_cast<std::size_t>(len), L'\0');
            MultiByteToWideChar(
                CP_UTF8, 0, sv.data(), static_cast<int>(sv.size()), out.data(), len
            );
            return out;
        }
#endif

    } // namespace

    // ==================== IOContext::Impl ====================

    struct IOContext::Impl {
        // 后端可能在 open 时回退；按实际打开的后端绑定一次读写操作表。
        struct Stream {
            virtual IORequest read(Impl&, std::span<std::byte>, std::uint64_t, bool, Reporter) const = 0;
            virtual IORequest write(Impl&, std::span<const std::byte>, std::uint64_t, bool, Reporter) const = 0;
        protected:
            ~Stream() = default;
        };
        template<IOBackend Backend>
        struct Operations final : Stream {
            IORequest read(Impl&, std::span<std::byte>, std::uint64_t, bool, Reporter) const override;
            IORequest write(Impl&, std::span<const std::byte>, std::uint64_t, bool, Reporter) const override;
        };
        template<IOBackend Backend>
        void bind() noexcept {
            static const Operations<Backend> operations;
            backend = Backend;
            stream = &operations;
        }
        const Stream* stream = nullptr;
        std::move_only_function<IOResult(std::span<std::byte>)> reader;

        std::string path;
        IOBackend backend = IOBackend::Std;
        OpenMode mode = OpenMode::Read;
        std::uint32_t queue_depth = io_default_queue_depth;
        std::uint64_t cursor = 0;
        bool open = false;

        Entry writer;

        // Std 后端状态
        std::FILE* fp = nullptr;
        IOOpKind last_std_op = IOOpKind::None;
#if defined(_WIN32)
        std::mutex win_std_mtx;
#endif

        // POSIX / io_uring 状态
#if !defined(_WIN32)
        int fd = -1;
#endif
#if ALIB0_INTERNAL_IO_URING_ENABLED
        io_uring ring {};
        bool ring_initialized = false;
#endif

        // Windows Overlapped 状态
#if defined(_WIN32)
        HANDLE win_handle = INVALID_HANDLE_VALUE;
        HANDLE win_mapping = nullptr;
#endif

        // Mmap 状态（POSIX/Android mmap / Windows MapViewOfFile）
        std::byte* mapped_ptr = nullptr;
        std::size_t mapped_size = 0;
        bool mapped_writable = false;

        // Memory 后端状态（拥有型共享 pmr::vector<std::byte> 或只读外部视图）
        std::shared_ptr<std::pmr::vector<std::byte>> mem_buf;
        const std::byte* mem_view_ptr = nullptr;
        std::size_t mem_view_size = 0;
        std::size_t mem_max_bytes = 0;
        bool mem_owned = false;

        // Android Asset 状态
#if defined(__ANDROID__)
        AAsset* android_asset = nullptr;
#endif

        // 异步槽位表（std::deque 保证指针地址稳定，安全支持 atomic 与后台线程引用）
        std::deque<AsyncSlot> slots;
        std::vector<std::uint32_t> free_slots;
        std::size_t in_flight = 0;

        ~Impl() {
            close_internal(Reporter::silent());
            writer.invalidate_metadata();
        }

        std::uint32_t alloc_slot(std::uint32_t& out_gen, IOOpKind kind, std::size_t requested) {
            std::uint32_t idx = 0;
            if (!free_slots.empty()) {
                idx = free_slots.back();
                free_slots.pop_back();
            } else {
                idx = static_cast<std::uint32_t>(slots.size());
                slots.emplace_back();
#if defined(_WIN32)
                if (backend == IOBackend::WinAsync) {
                    slots[idx].event_handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                }
#endif
            }
            auto& s = slots[idx];
            s.generation = (s.generation == 0) ? 1 : (s.generation + 1);
            if (s.generation == 0) {
                s.generation = 1;
            }
            s.kind = kind;
            s.requested = requested;
            s.result = {};
            s.state.store(kSlotPending, std::memory_order_release);
            out_gen = s.generation;
            ++in_flight;
            return idx;
        }

        void release_slot(std::uint32_t idx) {
            auto& s = slots[idx];
            s.state.store(kSlotFree, std::memory_order_release);
            s.kind = IOOpKind::None;
            free_slots.push_back(idx);
            if (in_flight > 0) {
                --in_flight;
            }
        }

#if ALIB0_INTERNAL_IO_URING_ENABLED
        void handle_uring_cqe(io_uring_cqe* cqe) noexcept {
            const std::uint32_t idx = unpack_slot(cqe->user_data);
            const std::uint32_t gen = unpack_gen(cqe->user_data);
            const int res = cqe->res;
            io_uring_cqe_seen(&ring, cqe);

            if (idx >= slots.size()) {
                return;
            }
            auto& s = slots[idx];
            if (s.generation != gen || s.state.load(std::memory_order_acquire) != kSlotPending) {
                return;
            }

            IOResult out;
            if (res < 0) {
                const ErrorIO err = (s.kind == IOOpKind::Read)
                    ? ErrorIO::ReadFailed
                    : ErrorIO::WriteFailed;
                out = make_error_result(err, -res);
            } else {
                out.bytes = static_cast<std::size_t>(res);
                out.eof = (s.kind == IOOpKind::Read && s.requested > 0 && res == 0);
            }
            s.result = out;
            s.state.store(kSlotCompleted, std::memory_order_release);
        }

        std::size_t drain_uring_nonblocking() noexcept {
            if (!ring_initialized) {
                return 0;
            }
            std::size_t count = 0;
            io_uring_cqe* cqe = nullptr;
            while (io_uring_peek_cqe(&ring, &cqe) == 0 && cqe != nullptr) {
                handle_uring_cqe(cqe);
                ++count;
                cqe = nullptr;
            }
            return count;
        }
#endif

#if defined(_WIN32)
        bool check_win_slot(AsyncSlot& s, bool wait) noexcept {
            if (s.state.load(std::memory_order_acquire) == kSlotCompleted) {
                return true;
            }
            DWORD transferred = 0;
            const BOOL ok = GetOverlappedResult(
                win_handle, &s.overlapped, &transferred, wait ? TRUE : FALSE
            );
            if (ok) {
                IOResult out;
                out.bytes = static_cast<std::size_t>(transferred);
                out.eof = (s.kind == IOOpKind::Read && s.requested > 0 && transferred == 0);
                s.result = out;
                s.state.store(kSlotCompleted, std::memory_order_release);
                return true;
            }
            const DWORD err = GetLastError();
            if (!wait && err == ERROR_IO_INCOMPLETE) {
                return false;
            }
            if (err == ERROR_HANDLE_EOF) {
                IOResult out;
                out.bytes = 0;
                out.eof = true;
                s.result = out;
                s.state.store(kSlotCompleted, std::memory_order_release);
                return true;
            }
            const ErrorIO code = (s.kind == IOOpKind::Read)
                ? ErrorIO::ReadFailed
                : ErrorIO::WriteFailed;
            s.result = make_error_result(code, static_cast<int>(err));
            s.state.store(kSlotCompleted, std::memory_order_release);
            return true;
        }
#endif

        void wait_all_internal(Reporter rep) {
            if (!open || in_flight == 0) {
                return;
            }
#if ALIB0_INTERNAL_IO_URING_ENABLED
            if (backend == IOBackend::IOUring && ring_initialized) {
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    auto& s = slots[i];
                    while (s.state.load(std::memory_order_acquire) == kSlotPending) {
                        if (drain_uring_nonblocking() > 0 &&
                            s.state.load(std::memory_order_acquire) != kSlotPending) {
                            break;
                        }
                        io_uring_cqe* cqe = nullptr;
                        const int rc = io_uring_wait_cqe(&ring, &cqe);
                        if (rc == 0 && cqe != nullptr) {
                            handle_uring_cqe(cqe);
                        } else if (rc == -EINTR) {
                            continue;
                        } else {
                            rep.report(ErrorIO::ReadFailed, "io_uring_wait_cqe failed: {}", -rc);
                            break;
                        }
                    }
                    if (s.state.load(std::memory_order_acquire) == kSlotCompleted) {
                        release_slot(static_cast<std::uint32_t>(i));
                    }
                }
                return;
            }
#endif
            if (backend == IOBackend::AsyncWorker) {
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    auto& s = slots[i];
                    if (s.state.load(std::memory_order_acquire) == kSlotPending) {
                        AsyncWorkerPool::instance().wait_slot(s);
                    }
                    if (s.state.load(std::memory_order_acquire) == kSlotCompleted) {
                        release_slot(static_cast<std::uint32_t>(i));
                    }
                }
                return;
            }
#if defined(_WIN32)
            if (backend == IOBackend::WinAsync) {
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    auto& s = slots[i];
                    if (s.state.load(std::memory_order_acquire) == kSlotPending) {
                        check_win_slot(s, true);
                    }
                    if (s.state.load(std::memory_order_acquire) == kSlotCompleted) {
                        release_slot(static_cast<std::uint32_t>(i));
                    }
                }
                return;
            }
#endif
            (void)rep;
        }

        void close_internal(Reporter rep) {
            if (!open) {
                return;
            }
            wait_all_internal(rep);

            if (fp != nullptr) {
                if (mode_can_write(mode)) {
                    std::fflush(fp);
                }
                std::fclose(fp);
                fp = nullptr;
            }
            if (mapped_ptr != nullptr) {
#if defined(_WIN32)
                if (mapped_writable) {
                    FlushViewOfFile(mapped_ptr, mapped_size);
                }
                UnmapViewOfFile(mapped_ptr);
#else
                if (mapped_writable && mapped_size > 0) {
                    ::msync(mapped_ptr, mapped_size, MS_SYNC);
                }
                ::munmap(mapped_ptr, mapped_size);
#endif
                mapped_ptr = nullptr;
                mapped_size = 0;
                mapped_writable = false;
            }
#if defined(_WIN32)
            if (win_mapping != nullptr) {
                CloseHandle(win_mapping);
                win_mapping = nullptr;
            }
#endif
#if ALIB0_INTERNAL_IO_URING_ENABLED
            if (ring_initialized) {
                io_uring_queue_exit(&ring);
                ring_initialized = false;
            }
#endif
#if !defined(_WIN32)
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
#else
            for (auto& s : slots) {
                if (s.event_handle != nullptr) {
                    CloseHandle(s.event_handle);
                    s.event_handle = nullptr;
                }
            }
            if (win_handle != INVALID_HANDLE_VALUE) {
                CloseHandle(win_handle);
                win_handle = INVALID_HANDLE_VALUE;
            }
#endif
#if defined(__ANDROID__)
            if (android_asset != nullptr) {
                AAsset_close(android_asset);
                android_asset = nullptr;
            }
#endif
            slots.clear();
            free_slots.clear();
            in_flight = 0;
            open = false;
        }

        bool open_std(Reporter rep) {
            fp = std::fopen(path.c_str(), mode_to_fopen_str(mode));
            if (fp == nullptr) {
                rep.report(ErrorIO::OpenFailed, "fopen('{}') failed: {}", path, std::generic_category().message(errno));
                return false;
            }
            bind<IOBackend::Std>();
            last_std_op = IOOpKind::None;
            if (mode == OpenMode::Append) {
                if (seek_file_64(fp, 0, SEEK_END) == 0) {
                    const auto pos = tell_file_64(fp);
                    cursor = (pos > 0) ? static_cast<std::uint64_t>(pos) : 0;
                }
            }
            open = true;
            return true;
        }

        bool open_async_worker(Reporter rep) {
#if !defined(_WIN32)
            fd = ::open(path.c_str(), mode_to_posix_flags(mode), 0644);
            if (fd < 0) {
                rep.report(ErrorIO::OpenFailed, "open('{}') failed: {}", path, std::generic_category().message(errno));
                return false;
            }
            if (mode == OpenMode::Append) {
                struct stat st {};
                if (::fstat(fd, &st) == 0 && st.st_size > 0) {
                    cursor = static_cast<std::uint64_t>(st.st_size);
                }
            }
#else
            fp = std::fopen(path.c_str(), mode_to_fopen_str(mode));
            if (fp == nullptr) {
                rep.report(ErrorIO::OpenFailed, "fopen('{}') failed: {}", path, std::generic_category().message(errno));
                return false;
            }
#endif
            bind<IOBackend::AsyncWorker>();
            open = true;
            return true;
        }

        bool open_io_uring(bool allow_fallback, Reporter rep) {
#if ALIB0_INTERNAL_IO_URING_ENABLED
            // 先确认队列可用，避免严格 IOUring 策略失败时已截断目标文件。
            const unsigned qd = std::clamp<unsigned>(queue_depth, 4u, 4096u);
            const int rc = io_uring_queue_init(qd, &ring, 0);
            if (rc < 0) {
                if (allow_fallback) {
                    return open_async_worker(rep);
                }
                rep.report(ErrorIO::BackendUnavailable, "io_uring_queue_init failed: {}", std::generic_category().message(-rc));
                return false;
            }
            fd = ::open(path.c_str(), mode_to_posix_flags(mode), 0644);
            if (fd < 0) {
                const int err = errno;
                io_uring_queue_exit(&ring);
                rep.report(ErrorIO::OpenFailed, "open('{}') failed for io_uring: {}", path, std::generic_category().message(err));
                return false;
            }
            ring_initialized = true;
            if (mode == OpenMode::Append) {
                struct stat st {};
                if (::fstat(fd, &st) == 0 && st.st_size > 0) {
                    cursor = static_cast<std::uint64_t>(st.st_size);
                }
            }
            bind<IOBackend::IOUring>();
            open = true;
            return true;
#else
            if (allow_fallback) {
                return open_async_worker(rep);
            }
            rep.report(ErrorIO::BackendUnavailable, "IOBackend::IOUring is not available on this platform");
            return false;
#endif
        }

        bool open_win_async(bool allow_fallback, Reporter rep) {
#if defined(_WIN32)
            DWORD access = 0;
            DWORD creation = OPEN_EXISTING;
            switch (mode) {
            case OpenMode::Read:
                access = GENERIC_READ;
                creation = OPEN_EXISTING;
                break;
            case OpenMode::Write:
                access = GENERIC_WRITE;
                creation = CREATE_ALWAYS;
                break;
            case OpenMode::Append:
                access = FILE_APPEND_DATA | GENERIC_WRITE;
                creation = OPEN_ALWAYS;
                break;
            case OpenMode::ReadWrite:
                access = GENERIC_READ | GENERIC_WRITE;
                creation = OPEN_EXISTING;
                break;
            case OpenMode::ReadWriteCreate:
                access = GENERIC_READ | GENERIC_WRITE;
                creation = CREATE_ALWAYS;
                break;
            }
            const std::wstring wpath = utf8_to_wide(path);
            win_handle = CreateFileW(
                wpath.c_str(),
                access,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                creation,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
                nullptr
            );
            if (win_handle == INVALID_HANDLE_VALUE) {
                const DWORD err = GetLastError();
                if (allow_fallback) {
                    return open_std(rep);
                }
                rep.report(ErrorIO::OpenFailed, "CreateFileW('{}') failed with Win32 error {}", path, err);
                return false;
            }
            if (mode == OpenMode::Append) {
                LARGE_INTEGER fsz {};
                if (GetFileSizeEx(win_handle, &fsz) && fsz.QuadPart > 0) {
                    cursor = static_cast<std::uint64_t>(fsz.QuadPart);
                }
            }
            bind<IOBackend::WinAsync>();
            open = true;
            return true;
#else
            if (allow_fallback) {
                return open_async_worker(rep);
            }
            rep.report(ErrorIO::BackendUnavailable, "IOBackend::WinAsync is only available on Windows");
            return false;
#endif
        }

        bool open_android_asset(void* mgr_ptr, Reporter rep) {
#if defined(__ANDROID__)
            if (mode != OpenMode::Read) {
                rep.report(ErrorIO::UnsupportedOperation, "AndroidAsset backend only supports OpenMode::Read");
                return false;
            }
            if (mgr_ptr == nullptr) {
                rep.report(ErrorIO::InvalidArgument, "IOOpenOptions::android_asset_manager is null");
                return false;
            }
            auto* mgr = static_cast<AAssetManager*>(mgr_ptr);
            android_asset = AAssetManager_open(mgr, path.c_str(), AASSET_MODE_RANDOM);
            if (android_asset == nullptr) {
                rep.report(ErrorIO::OpenFailed, "AAssetManager_open('{}') failed", path);
                return false;
            }
            bind<IOBackend::AndroidAsset>();
            open = true;
            return true;
#else
            (void)mgr_ptr;
            rep.report(ErrorIO::BackendUnavailable, "IOBackend::AndroidAsset is only available on Android");
            return false;
#endif
        }

        bool open_mmap(bool allow_fallback, Reporter rep) {
            if (mode != OpenMode::Read && mode != OpenMode::ReadWrite) {
                if (allow_fallback) {
                    return open_std(rep);
                }
                rep.report(
                    ErrorIO::UnsupportedOperation,
                    "IOBackend::Mmap only supports OpenMode::Read or OpenMode::ReadWrite"
                );
                return false;
            }
            const bool writable = (mode == OpenMode::ReadWrite);
#if defined(_WIN32)
            const DWORD access = writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
            const std::wstring wpath = utf8_to_wide(path);
            win_handle = CreateFileW(
                wpath.c_str(),
                access,
                FILE_SHARE_READ | (writable ? FILE_SHARE_WRITE : 0),
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr
            );
            if (win_handle == INVALID_HANDLE_VALUE) {
                rep.report(ErrorIO::OpenFailed, "CreateFileW('{}') failed for mmap", path);
                return false;
            }
            LARGE_INTEGER fsz {};
            if (!GetFileSizeEx(win_handle, &fsz) || fsz.QuadPart < 0) {
                CloseHandle(win_handle);
                win_handle = INVALID_HANDLE_VALUE;
                rep.report(ErrorIO::FilesystemError, "GetFileSizeEx('{}') failed for mmap", path);
                return false;
            }
            mapped_size = static_cast<std::size_t>(fsz.QuadPart);
            mapped_writable = writable;
            if (mapped_size > 0) {
                win_mapping = CreateFileMappingW(
                    win_handle,
                    nullptr,
                    writable ? PAGE_READWRITE : PAGE_READONLY,
                    0,
                    0,
                    nullptr
                );
                if (win_mapping == nullptr) {
                    CloseHandle(win_handle);
                    win_handle = INVALID_HANDLE_VALUE;
                    if (allow_fallback) {
                        return open_std(rep);
                    }
                    rep.report(ErrorIO::OpenFailed, "CreateFileMappingW('{}') failed", path);
                    return false;
                }
                void* view = MapViewOfFile(
                    win_mapping,
                    writable ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ,
                    0,
                    0,
                    0
                );
                if (view == nullptr) {
                    CloseHandle(win_mapping);
                    win_mapping = nullptr;
                    CloseHandle(win_handle);
                    win_handle = INVALID_HANDLE_VALUE;
                    if (allow_fallback) {
                        return open_std(rep);
                    }
                    rep.report(ErrorIO::OpenFailed, "MapViewOfFile('{}') failed", path);
                    return false;
                }
                mapped_ptr = static_cast<std::byte*>(view);
            }
            bind<IOBackend::Mmap>();
            open = true;
            return true;
#else
            fd = ::open(path.c_str(), writable ? (O_RDWR | O_CLOEXEC) : (O_RDONLY | O_CLOEXEC), 0644);
            if (fd < 0) {
                rep.report(ErrorIO::OpenFailed, "open('{}') failed for mmap: {}", path, std::generic_category().message(errno));
                return false;
            }
            struct stat st {};
            if (::fstat(fd, &st) != 0 || st.st_size < 0) {
                const int err = errno;
                ::close(fd);
                fd = -1;
                rep.report(ErrorIO::FilesystemError, "fstat('{}') failed for mmap: {}", path, std::generic_category().message(err));
                return false;
            }
            mapped_size = static_cast<std::size_t>(st.st_size);
            mapped_writable = writable;
            if (mapped_size > 0) {
                const int prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
                const int flags = writable ? MAP_SHARED : MAP_PRIVATE;
                void* view = ::mmap(nullptr, mapped_size, prot, flags, fd, 0);
                if (view == MAP_FAILED) {
                    const int err = errno;
                    ::close(fd);
                    fd = -1;
                    if (allow_fallback) {
                        return open_std(rep);
                    }
                    rep.report(ErrorIO::OpenFailed, "mmap('{}') failed: {}", path, std::generic_category().message(err));
                    return false;
                }
                ::madvise(view, mapped_size, MADV_SEQUENTIAL);
                mapped_ptr = static_cast<std::byte*>(view);
            }
            bind<IOBackend::Mmap>();
            open = true;
            return true;
#endif
        }
    };

    // ==================== IOContext Public API ====================

    IOContext::IOContext() noexcept = default;
    IOContext::~IOContext() = default;
    IOContext::IOContext(IOContext&& other) noexcept = default;
    IOContext& IOContext::operator=(IOContext&& other) noexcept = default;

    IOContext IOContext::open(const Entry& entry, const IOOpenOptions& opts, Reporter rep) {
        IOContext ctx;
        if (entry.is_memory()) return entry.open(opts, rep);
        if (entry.native_path().empty()) {
            rep.report(ErrorIO::InvalidArgument, "IOContext::open called with empty Entry path");
            return ctx;
        }
        if (!entry.check_access(rep)) return ctx;
        const auto kind = opts.backend == IOBackend::AndroidAsset ? EntryType::Regular : entry.type(rep);
        if (kind == EntryType::None) return ctx;
        if (kind == EntryType::Symlink && entry.m_binding) {
            rep.report(ErrorIO::UnsupportedOperation, "Refusing to open link through VFS: '{}'", entry.path());
            return ctx;
        }
        if (kind == EntryType::Directory) {
            rep.report(ErrorIO::InvalidArgument, "IOContext::open cannot open directory '{}'", std::string_view(entry.native_path()));
            return ctx;
        }
        if (opts.mode == OpenMode::Read &&
            opts.backend != IOBackend::AndroidAsset &&
            kind == EntryType::NotFound) {
            rep.report(ErrorIO::NotFound, "IOContext::open cannot read missing entry '{}'", std::string_view(entry.native_path()));
            return ctx;
        }

        auto impl = std::make_unique<Impl>();
        impl->path.assign(entry.native_path().data(), entry.native_path().size());
        impl->mode = opts.mode;
        impl->queue_depth = (opts.queue_depth == 0) ? io_default_queue_depth : opts.queue_depth;

        bool ok = false;
        IOBackend resolved_backend = opts.backend;
        if (resolved_backend == IOBackend::Mixed) {
            if (opts.mode == OpenMode::Read) {
                const auto fsz = entry.file_size(Reporter::silent());
                if (fsz.has_value() && *fsz <= io_mixed_async_threshold) {
                    resolved_backend = IOBackend::Std;
                } else {
                    resolved_backend = IOBackend::Auto;
                }
            } else {
                resolved_backend = IOBackend::Auto;
            }
        }

        switch (resolved_backend) {
        case IOBackend::Auto:
        case IOBackend::Mixed:
#if defined(_WIN32)
            ok = impl->open_win_async(true, rep);
#elif defined(__ANDROID__)
            if (opts.android_asset_manager != nullptr && opts.mode == OpenMode::Read) {
                ok = impl->open_android_asset(opts.android_asset_manager, rep);
            } else {
                ok = impl->open_async_worker(rep);
            }
#elif ALIB0_INTERNAL_IO_URING_ENABLED
            ok = impl->open_io_uring(true, rep);
#else
            ok = impl->open_async_worker(rep);
#endif
            break;
        case IOBackend::Std:
            ok = impl->open_std(rep);
            break;
        case IOBackend::IOUring:
            ok = impl->open_io_uring(opts.allow_fallback, rep);
            break;
        case IOBackend::WinAsync:
            ok = impl->open_win_async(opts.allow_fallback, rep);
            break;
        case IOBackend::AsyncWorker:
            ok = impl->open_async_worker(rep);
            break;
        case IOBackend::AndroidAsset:
            ok = impl->open_android_asset(opts.android_asset_manager, rep);
            break;
        case IOBackend::Mmap:
            ok = impl->open_mmap(opts.allow_fallback, rep);
            break;
        case IOBackend::Sequential:
            rep.report(ErrorIO::UnsupportedOperation, "Use IOContext::from_stream for sequential input");
            break;
        case IOBackend::Memory:
            rep.report(
                ErrorIO::UnsupportedOperation,
                "IOBackend::Memory cannot be opened via Entry; use IOContext::from_memory / from_memory_view"
            );
            ok = false;
            break;
        }

        if (ok) {
            if (opts.mode != OpenMode::Read) {
                impl->writer = entry;
                entry.invalidate_metadata();
            }
            ctx.m_impl = std::move(impl);
        }
        return ctx;
    }

    IOContext IOContext::from_memory(
        OpenMode mode,
        std::pmr::memory_resource* mr,
        std::string_view virtual_path
    ) {
        std::pmr::vector<std::byte> buf(mr ? mr : std::pmr::get_default_resource());
        return from_memory(std::move(buf), mode, virtual_path);
    }

    IOContext IOContext::from_memory(
        std::pmr::vector<std::byte> initial_data,
        OpenMode mode,
        std::string_view virtual_path
    ) {
        auto shared = std::make_shared<std::pmr::vector<std::byte>>(std::move(initial_data));
        return from_shared_memory(std::move(shared), mode, virtual_path);
    }

    IOContext IOContext::from_shared_memory(
        std::shared_ptr<std::pmr::vector<std::byte>> shared_buf,
        OpenMode mode,
        std::string_view virtual_path
    ) {
        IOContext ctx;
        if (!shared_buf) {
            shared_buf = std::make_shared<std::pmr::vector<std::byte>>(std::pmr::get_default_resource());
        }
        auto impl = std::make_unique<Impl>();
        impl->path.assign(virtual_path);
        impl->mode = mode;
        impl->bind<IOBackend::Memory>();
        impl->mem_owned = true;
        impl->mem_buf = std::move(shared_buf);
        if (mode == OpenMode::Write || mode == OpenMode::ReadWriteCreate) {
            impl->mem_buf->clear();
        }
        impl->cursor = (mode == OpenMode::Append) ? impl->mem_buf->size() : 0;
        impl->open = true;
        ctx.m_impl = std::move(impl);
        return ctx;
    }

    IOContext IOContext::from_memory_view(
        std::span<const std::byte> view,
        std::string_view virtual_path
    ) {
        IOContext ctx;
        auto impl = std::make_unique<Impl>();
        impl->path.assign(virtual_path);
        impl->mode = OpenMode::Read;
        impl->bind<IOBackend::Memory>();
        impl->mem_owned = false;
        impl->mem_view_ptr = view.data();
        impl->mem_view_size = view.size();
        impl->cursor = 0;
        impl->open = true;
        ctx.m_impl = std::move(impl);
        return ctx;
    }

    IOContext IOContext::from_stream(
        std::move_only_function<IOResult(std::span<std::byte>)> reader,
        std::string_view virtual_path
    ) {
        IOContext ctx;
        if (!reader) return ctx;
        auto impl = std::make_unique<Impl>();
        impl->path.assign(virtual_path);
        impl->bind<IOBackend::Sequential>();
        impl->reader = std::move(reader);
        impl->open = true;
        ctx.m_impl = std::move(impl);
        return ctx;
    }

    bool IOContext::is_open() const noexcept {
        return m_impl != nullptr && m_impl->open;
    }

    IOBackend IOContext::backend() const noexcept {
        return m_impl ? m_impl->backend : IOBackend::Std;
    }

    OpenMode IOContext::mode() const noexcept {
        return m_impl ? m_impl->mode : OpenMode::Read;
    }

    bool IOContext::is_async() const noexcept {
        if (!is_open()) {
            return false;
        }
        return m_impl->backend == IOBackend::IOUring ||
               m_impl->backend == IOBackend::WinAsync ||
               m_impl->backend == IOBackend::AsyncWorker;
    }

    std::string_view IOContext::path() const noexcept {
        return m_impl ? std::string_view(m_impl->path) : std::string_view{};
    }

    std::uint64_t IOContext::cursor() const noexcept {
        return m_impl ? m_impl->cursor : 0;
    }

    void IOContext::seek(std::uint64_t offset) noexcept {
        if (m_impl && m_impl->backend != IOBackend::Sequential) {
            m_impl->cursor = offset;
            // 失效 Std 后端连续读写缓存，确保下次操作必定执行真实 fseek
            m_impl->last_std_op = IOOpKind::None;
        }
    }

    std::optional<std::uint64_t> IOContext::seek(
        std::int64_t offset,
        SeekOrigin origin,
        Reporter rep
    ) {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::seek called on closed context");
            return std::nullopt;
        }
        if (m_impl->backend == IOBackend::Sequential) {
            rep.report(ErrorIO::UnsupportedOperation, "Sequential input cannot seek");
            return std::nullopt;
        }
        std::uint64_t base = 0;
        switch (origin) {
            case SeekOrigin::Begin:
                base = 0;
                break;
            case SeekOrigin::Current:
                base = m_impl->cursor;
                break;
            case SeekOrigin::End: {
                const auto sz = size(rep);
                if (!sz) {
                    return std::nullopt;
                }
                base = *sz;
                break;
            }
            default:
                rep.report(ErrorIO::InvalidArgument, "IOContext::seek: invalid SeekOrigin");
                return std::nullopt;
        }

        std::uint64_t target = 0;
        if (offset >= 0) {
            const std::uint64_t delta = static_cast<std::uint64_t>(offset);
            if (delta > std::numeric_limits<std::uint64_t>::max() - base) {
                rep.report(ErrorIO::InvalidArgument, "IOContext::seek: offset overflow");
                return std::nullopt;
            }
            target = base + delta;
        } else {
            const std::uint64_t mag = static_cast<std::uint64_t>(-(offset + 1)) + 1ULL;
            if (mag > base) {
                rep.report(ErrorIO::InvalidArgument, "IOContext::seek: negative offset before start of stream");
                return std::nullopt;
            }
            target = base - mag;
        }

        m_impl->cursor = target;
        m_impl->last_std_op = IOOpKind::None;
        return target;
    }

    std::size_t IOContext::pending_count() const noexcept {
        return m_impl ? m_impl->in_flight : 0;
    }

    std::optional<std::uint64_t> IOContext::size(Reporter rep) const {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::size called on closed context");
            return std::nullopt;
        }
        if (m_impl->backend == IOBackend::Sequential) {
            rep.report(ErrorIO::UnsupportedOperation, "Sequential input has no known size");
            return std::nullopt;
        }
        if (m_impl->backend == IOBackend::Mmap) {
            return static_cast<std::uint64_t>(m_impl->mapped_size);
        }
        if (m_impl->backend == IOBackend::Memory) {
            return static_cast<std::uint64_t>(
                m_impl->mem_owned ? m_impl->mem_buf->size() : m_impl->mem_view_size
            );
        }
#if defined(__ANDROID__)
        if (m_impl->backend == IOBackend::AndroidAsset && m_impl->android_asset != nullptr) {
            const off64_t len = AAsset_getLength64(m_impl->android_asset);
            return (len >= 0) ? std::optional<std::uint64_t>(static_cast<std::uint64_t>(len))
                              : std::nullopt;
        }
#endif
#if !defined(_WIN32)
        if (m_impl->fd >= 0) {
            struct stat st {};
            if (::fstat(m_impl->fd, &st) != 0) {
                rep.report(ErrorIO::FilesystemError, "fstat('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(st.st_size);
        }
#else
        if (m_impl->win_handle != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz {};
            if (!GetFileSizeEx(m_impl->win_handle, &sz)) {
                rep.report(ErrorIO::FilesystemError, "GetFileSizeEx('{}') failed", m_impl->path);
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(sz.QuadPart);
        }
#endif
        if (m_impl->fp != nullptr) {
            if (mode_can_write(m_impl->mode)) {
                std::fflush(m_impl->fp);
            }
            const auto saved = tell_file_64(m_impl->fp);
            if (seek_file_64(m_impl->fp, 0, SEEK_END) != 0) {
                rep.report(ErrorIO::FilesystemError, "fseek('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                return std::nullopt;
            }
            const auto end_pos = tell_file_64(m_impl->fp);
            if (saved >= 0) {
                seek_file_64(m_impl->fp, static_cast<std::uint64_t>(saved), SEEK_SET);
            }
            if (end_pos < 0) {
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(end_pos);
        }
        return std::nullopt;
    }

    // ==================== Read / Write ====================

    IORequest IOContext::read(std::span<std::byte> buf, std::uint64_t offset, Reporter rep) {
        IORequest req;
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::read called on closed context");
            req.kind = IOOpKind::Read;
            req.immediate = true;
            req.immediate_result = make_error_result(ErrorIO::NotOpen);
            return req;
        }
        if (!mode_can_read(m_impl->mode)) {
            rep.report(ErrorIO::UnsupportedOperation, "IOContext::read not permitted in mode '{}'", open_mode_name(m_impl->mode));
            req.kind = IOOpKind::Read;
            req.immediate = true;
            req.immediate_result = make_error_result(ErrorIO::UnsupportedOperation);
            return req;
        }

        const bool use_cursor = (offset == io_current_offset);
        const std::uint64_t eff_offset = use_cursor ? m_impl->cursor : offset;

        // 零长度读直接完成
        if (buf.empty()) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            req.immediate_result = IOResult{0, 0, 0, false};
            return req;
        }

        return m_impl->stream->read(*m_impl, buf, eff_offset, use_cursor, rep);
    }

    template<IOBackend Backend>
    IORequest IOContext::Impl::Operations<Backend>::read(
        Impl& state, std::span<std::byte> buf, std::uint64_t eff_offset, bool use_cursor, Reporter rep
    ) const {
        IORequest req;
        if constexpr (Backend == IOBackend::Sequential) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            if (!use_cursor) {
                rep.report(ErrorIO::UnsupportedOperation, "Sequential input requires the current cursor");
                req.immediate_result = make_error_result(ErrorIO::UnsupportedOperation);
                return req;
            }
            auto result = state.reader(buf);
            if (result.bytes > buf.size()) result = make_error_result(ErrorIO::ReadFailed);
            if (!result.ok()) {
                rep.report(result.error(), "Sequential read failed at offset {} (errno {})", eff_offset, result.sys_errno);
            } else {
                state.cursor += result.bytes;
                result.eof = result.bytes == 0;
            }
            req.immediate_result = result;
            return req;
        }
        // ---- Memory 后端（直接内存拷贝，零系统调用） ----
        if constexpr (Backend == IOBackend::Memory) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            const std::byte* src_ptr = state.mem_owned ? state.mem_buf->data() : state.mem_view_ptr;
            const std::size_t total = state.mem_owned ? state.mem_buf->size() : state.mem_view_size;
            if (eff_offset >= total) {
                req.immediate_result = IOResult{0, 0, 0, true};
                return req;
            }
            const std::size_t avail = total - static_cast<std::size_t>(eff_offset);
            const std::size_t n = std::min(buf.size(), avail);
            if (n > 0 && src_ptr != nullptr) {
                std::memcpy(buf.data(), src_ptr + eff_offset, n);
            }
            if (use_cursor) {
                state.cursor = eff_offset + n;
            }
            req.immediate_result = IOResult{n, 0, 0, n == 0};
            return req;
        }

        // ---- Mmap 后端（直接内存拷贝，零系统调用） ----
        if constexpr (Backend == IOBackend::Mmap) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            if (eff_offset >= state.mapped_size) {
                req.immediate_result = IOResult{0, 0, 0, true};
                return req;
            }
            const std::size_t avail = state.mapped_size - static_cast<std::size_t>(eff_offset);
            const std::size_t n = std::min(buf.size(), avail);
            if (n > 0) {
                std::memcpy(buf.data(), state.mapped_ptr + eff_offset, n);
            }
            if (use_cursor) {
                state.cursor = eff_offset + n;
            }
            req.immediate_result = IOResult{n, 0, 0, n == 0};
            return req;
        }

        // ---- Std 后端（同步直通，零槽位开销） ----
        if constexpr (Backend == IOBackend::Std) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            if (!use_cursor || state.last_std_op != IOOpKind::Read) {
                if (seek_file_64(state.fp, eff_offset, SEEK_SET) != 0) {
                    const int err = errno;
                    rep.report(ErrorIO::ReadFailed, "fseek('{}') failed: {}", state.path, std::generic_category().message(err));
                    req.immediate_result = make_error_result(ErrorIO::ReadFailed, err);
                    return req;
                }
            }
            const std::size_t n = std::fread(buf.data(), 1, buf.size(), state.fp);
            state.last_std_op = IOOpKind::Read;
            if (n == 0 && std::ferror(state.fp)) {
                const int err = errno;
                std::clearerr(state.fp);
                rep.report(ErrorIO::ReadFailed, "fread('{}') failed: {}", state.path, std::generic_category().message(err));
                req.immediate_result = make_error_result(ErrorIO::ReadFailed, err);
                return req;
            }
            if (use_cursor) {
                state.cursor = eff_offset + n;
            }
            req.immediate_result = IOResult{n, 0, 0, n == 0};
            return req;
        }

#if defined(__ANDROID__)
        // ---- AndroidAsset 后端（同步直通） ----
        if constexpr (Backend == IOBackend::AndroidAsset) {
            req.kind = IOOpKind::Read;
            req.immediate = true;
            if (AAsset_seek64(state.android_asset, static_cast<off64_t>(eff_offset), SEEK_SET) < 0) {
                rep.report(ErrorIO::ReadFailed, "AAsset_seek64('{}') failed", state.path);
                req.immediate_result = make_error_result(ErrorIO::ReadFailed);
                return req;
            }
            const int n = AAsset_read(state.android_asset, buf.data(), buf.size());
            if (n < 0) {
                rep.report(ErrorIO::ReadFailed, "AAsset_read('{}') failed", state.path);
                req.immediate_result = make_error_result(ErrorIO::ReadFailed);
                return req;
            }
            if (use_cursor) {
                state.cursor = eff_offset + static_cast<std::uint64_t>(n);
            }
            req.immediate_result = IOResult{static_cast<std::size_t>(n), 0, 0, n == 0};
            return req;
        }
#endif

        // ---- Linux io_uring 后端（内核真异步） ----
#if ALIB0_INTERNAL_IO_URING_ENABLED
        if constexpr (Backend == IOBackend::IOUring) {
            const std::size_t clamped = std::min<std::size_t>(
                buf.size(), std::numeric_limits<unsigned>::max()
            );
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Read, clamped);

            io_uring_sqe* sqe = io_uring_get_sqe(&state.ring);
            if (sqe == nullptr) {
                io_uring_submit(&state.ring);
                state.drain_uring_nonblocking();
                sqe = io_uring_get_sqe(&state.ring);
            }
            if (sqe == nullptr) {
                state.release_slot(idx);
                rep.report(ErrorIO::ReadFailed, "io_uring submission queue full");
                req.kind = IOOpKind::Read;
                req.immediate = true;
                req.immediate_result = make_error_result(ErrorIO::ReadFailed, EAGAIN);
                return req;
            }

            io_uring_prep_read(sqe, state.fd, buf.data(), static_cast<unsigned>(clamped), eff_offset);
            io_uring_sqe_set_data64(sqe, pack_user_data(idx, gen));

            const int rc = io_uring_submit(&state.ring);
            if (rc < 0) {
                state.release_slot(idx);
                rep.report(ErrorIO::ReadFailed, "io_uring_submit(read) failed: {}", std::generic_category().message(-rc));
                req.kind = IOOpKind::Read;
                req.immediate = true;
                req.immediate_result = make_error_result(ErrorIO::ReadFailed, -rc);
                return req;
            }

            if (use_cursor) {
                state.cursor = eff_offset + clamped;
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Read;
            req.immediate = false;
            return req;
        }
#endif

        // ---- Windows Overlapped 异步后端 ----
#if defined(_WIN32)
        if constexpr (Backend == IOBackend::WinAsync) {
            const DWORD clamped = static_cast<DWORD>(
                std::min<std::size_t>(buf.size(), std::numeric_limits<DWORD>::max())
            );
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Read, clamped);
            auto& s = state.slots[idx];

            ResetEvent(s.event_handle);
            std::memset(&s.overlapped, 0, sizeof(OVERLAPPED));
            s.overlapped.Offset = static_cast<DWORD>(eff_offset & 0xFFFF'FFFFULL);
            s.overlapped.OffsetHigh = static_cast<DWORD>(eff_offset >> 32);
            s.overlapped.hEvent = s.event_handle;

            DWORD bytes_read = 0;
            const BOOL ok = ReadFile(state.win_handle, buf.data(), clamped, &bytes_read, &s.overlapped);
            if (ok) {
                s.result = IOResult{bytes_read, 0, 0, bytes_read == 0};
                s.state.store(kSlotCompleted, std::memory_order_release);
            } else {
                const DWORD err = GetLastError();
                if (err == ERROR_HANDLE_EOF) {
                    s.result = IOResult{0, 0, 0, true};
                    s.state.store(kSlotCompleted, std::memory_order_release);
                } else if (err != ERROR_IO_PENDING) {
                    state.release_slot(idx);
                    rep.report(ErrorIO::ReadFailed, "ReadFile('{}') failed with Win32 error {}", state.path, err);
                    req.kind = IOOpKind::Read;
                    req.immediate = true;
                    req.immediate_result = make_error_result(ErrorIO::ReadFailed, static_cast<int>(err));
                    return req;
                }
            }

            if (use_cursor) {
                state.cursor = eff_offset + clamped;
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Read;
            req.immediate = false;
            return req;
        }
#endif

        // ---- AsyncWorker 后端（Android 默认 / 跨平台回退） ----
        if constexpr (Backend == IOBackend::AsyncWorker) {
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Read, buf.size());

            AsyncWorkerPool::Job job;
            job.slot = &state.slots[idx];
            job.kind = IOOpKind::Read;
            job.buf = buf.data();
            job.len = buf.size();
            job.offset = eff_offset;
            job.is_append = false;
#if !defined(_WIN32)
            job.fd = state.fd;
#else
            job.fp = state.fp;
            job.fp_mtx = &state.win_std_mtx;
#endif
            AsyncWorkerPool::instance().enqueue(job);

            if (use_cursor) {
                state.cursor = eff_offset + buf.size();
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Read;
            req.immediate = false;
            return req;
        }

        rep.report(ErrorIO::BackendUnavailable, "Unsupported IOBackend for read");
        req.kind = IOOpKind::Read;
        req.immediate = true;
        req.immediate_result = make_error_result(ErrorIO::BackendUnavailable);
        return req;
    }

    IORequest IOContext::write(std::span<const std::byte> data, std::uint64_t offset, Reporter rep) {
        IORequest req;
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::write called on closed context");
            req.kind = IOOpKind::Write;
            req.immediate = true;
            req.immediate_result = make_error_result(ErrorIO::NotOpen);
            return req;
        }
        if (!mode_can_write(m_impl->mode)) {
            rep.report(ErrorIO::UnsupportedOperation, "IOContext::write not permitted in mode '{}'", open_mode_name(m_impl->mode));
            req.kind = IOOpKind::Write;
            req.immediate = true;
            req.immediate_result = make_error_result(ErrorIO::UnsupportedOperation);
            return req;
        }

        const bool use_cursor = (offset == io_current_offset);
        const std::uint64_t eff_offset = use_cursor ? m_impl->cursor : offset;

        if (data.empty()) {
            req.kind = IOOpKind::Write;
            req.immediate = true;
            req.immediate_result = IOResult{0, 0, 0, false};
            return req;
        }

        return m_impl->stream->write(*m_impl, data, eff_offset, use_cursor, rep);
    }

    template<IOBackend Backend>
    IORequest IOContext::Impl::Operations<Backend>::write(
        Impl& state, std::span<const std::byte> data, std::uint64_t eff_offset, bool use_cursor, Reporter rep
    ) const {
        IORequest req;
        const bool is_append = state.mode == OpenMode::Append;
        // ---- Memory 后端（拥有型缓冲支持随机/顺序/追加写入与自动扩容，防回绕与 OOM 保护） ----
        if constexpr (Backend == IOBackend::Memory) {
            req.kind = IOOpKind::Write;
            req.immediate = true;
            if (!state.mem_owned || !state.mem_buf) {
                rep.report(ErrorIO::UnsupportedOperation, "IOContext::write not permitted on read-only memory view '{}'", state.path);
                req.immediate_result = make_error_result(ErrorIO::UnsupportedOperation);
                return req;
            }
            if (!is_append && eff_offset > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
                rep.report(ErrorIO::InvalidArgument, "IOContext::write offset {} exceeds addressable size_t on '{}'", eff_offset, state.path);
                req.immediate_result = make_error_result(ErrorIO::InvalidArgument);
                return req;
            }
            const std::size_t write_pos = is_append
                ? state.mem_buf->size()
                : static_cast<std::size_t>(eff_offset);
            const std::size_t max_allowed = (state.mem_max_bytes > 0)
                ? std::min(state.mem_max_bytes, state.mem_buf->max_size())
                : state.mem_buf->max_size();
            if (write_pos > max_allowed || data.size() > max_allowed - write_pos) {
                rep.report(
                    ErrorIO::WriteFailed,
                    "IOContext::write overflow or exceeds memory limit ({} + {} > {}) on '{}'",
                    write_pos,
                    data.size(),
                    max_allowed,
                    state.path
                );
                req.immediate_result = make_error_result(ErrorIO::WriteFailed);
                return req;
            }
            const std::size_t end_pos = write_pos + data.size();
            // 检测输入 span 是否指向当前 mem_buf 内部（防 resize 扩容悬空指针与重叠 memcpy UB）
            const std::byte* base_before = state.mem_buf->data();
            const std::size_t size_before = state.mem_buf->size();
            const bool is_aliased = (base_before != nullptr) &&
                (data.data() >= base_before) &&
                (data.data() <= base_before + size_before);
            const std::size_t alias_off = is_aliased
                ? static_cast<std::size_t>(data.data() - base_before)
                : 0;

            if (end_pos > state.mem_buf->size()) {
                try {
                    state.mem_buf->resize(end_pos, std::byte{0});
                } catch (const std::bad_alloc&) {
                    rep.report(ErrorIO::WriteFailed, "IOContext::write out of memory resizing to {} bytes on '{}'", end_pos, state.path);
                    req.immediate_result = make_error_result(ErrorIO::WriteFailed, ENOMEM);
                    return req;
                } catch (const std::length_error&) {
                    rep.report(ErrorIO::WriteFailed, "IOContext::write length error resizing to {} bytes on '{}'", end_pos, state.path);
                    req.immediate_result = make_error_result(ErrorIO::WriteFailed, ENOMEM);
                    return req;
                }
            }
            const std::byte* src_ptr = is_aliased
                ? (state.mem_buf->data() + alias_off)
                : data.data();
            std::memmove(state.mem_buf->data() + write_pos, src_ptr, data.size());
            if (use_cursor || is_append) {
                state.cursor = static_cast<std::uint64_t>(end_pos);
            }
            req.immediate_result = IOResult{data.size(), 0, 0, false};
            return req;
        }

        // ---- Mmap 后端（仅在 ReadWrite 映射范围内原地写入） ----
        if constexpr (Backend == IOBackend::Mmap) {
            req.kind = IOOpKind::Write;
            req.immediate = true;
            if (!state.mapped_writable || eff_offset >= state.mapped_size) {
                rep.report(ErrorIO::WriteFailed, "Mmap write out of mapped range on '{}'", state.path);
                req.immediate_result = make_error_result(ErrorIO::WriteFailed);
                return req;
            }
            const std::size_t avail = state.mapped_size - static_cast<std::size_t>(eff_offset);
            const std::size_t n = std::min(data.size(), avail);
            if (n > 0) {
                std::memcpy(state.mapped_ptr + eff_offset, data.data(), n);
            }
            if (use_cursor) {
                state.cursor = eff_offset + n;
            }
            req.immediate_result = IOResult{n, 0, 0, false};
            return req;
        }

        // ---- Std 后端（同步直通） ----
        if constexpr (Backend == IOBackend::Std) {
            req.kind = IOOpKind::Write;
            req.immediate = true;
            if (!is_append && (!use_cursor || state.last_std_op != IOOpKind::Write)) {
                if (seek_file_64(state.fp, eff_offset, SEEK_SET) != 0) {
                    const int err = errno;
                    rep.report(ErrorIO::WriteFailed, "fseek('{}') failed: {}", state.path, std::generic_category().message(err));
                    req.immediate_result = make_error_result(ErrorIO::WriteFailed, err);
                    return req;
                }
            }
            const std::size_t n = std::fwrite(data.data(), 1, data.size(), state.fp);
            state.last_std_op = IOOpKind::Write;
            if (n < data.size() && std::ferror(state.fp)) {
                const int err = errno;
                std::clearerr(state.fp);
                rep.report(ErrorIO::WriteFailed, "fwrite('{}') failed: {}", state.path, std::generic_category().message(err));
                req.immediate_result = make_error_result(ErrorIO::WriteFailed, err);
                return req;
            }
            if (use_cursor) {
                state.cursor = eff_offset + n;
            }
            req.immediate_result = IOResult{n, 0, 0, false};
            return req;
        }

        // ---- Linux io_uring 后端 ----
#if ALIB0_INTERNAL_IO_URING_ENABLED
        if constexpr (Backend == IOBackend::IOUring) {
            const std::size_t clamped = std::min<std::size_t>(
                data.size(), std::numeric_limits<unsigned>::max()
            );
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Write, clamped);

            io_uring_sqe* sqe = io_uring_get_sqe(&state.ring);
            if (sqe == nullptr) {
                io_uring_submit(&state.ring);
                state.drain_uring_nonblocking();
                sqe = io_uring_get_sqe(&state.ring);
            }
            if (sqe == nullptr) {
                state.release_slot(idx);
                rep.report(ErrorIO::WriteFailed, "io_uring submission queue full");
                req.kind = IOOpKind::Write;
                req.immediate = true;
                req.immediate_result = make_error_result(ErrorIO::WriteFailed, EAGAIN);
                return req;
            }

            const std::uint64_t uring_off = (is_append && use_cursor)
                ? static_cast<std::uint64_t>(-1)
                : eff_offset;
            io_uring_prep_write(sqe, state.fd, data.data(), static_cast<unsigned>(clamped), uring_off);
            io_uring_sqe_set_data64(sqe, pack_user_data(idx, gen));

            const int rc = io_uring_submit(&state.ring);
            if (rc < 0) {
                state.release_slot(idx);
                rep.report(ErrorIO::WriteFailed, "io_uring_submit(write) failed: {}", std::generic_category().message(-rc));
                req.kind = IOOpKind::Write;
                req.immediate = true;
                req.immediate_result = make_error_result(ErrorIO::WriteFailed, -rc);
                return req;
            }

            if (use_cursor) {
                state.cursor = eff_offset + clamped;
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Write;
            req.immediate = false;
            return req;
        }
#endif

        // ---- Windows Overlapped 异步后端 ----
#if defined(_WIN32)
        if constexpr (Backend == IOBackend::WinAsync) {
            const DWORD clamped = static_cast<DWORD>(
                std::min<std::size_t>(data.size(), std::numeric_limits<DWORD>::max())
            );
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Write, clamped);
            auto& s = state.slots[idx];

            ResetEvent(s.event_handle);
            std::memset(&s.overlapped, 0, sizeof(OVERLAPPED));
            if (is_append && use_cursor) {
                s.overlapped.Offset = 0xFFFF'FFFFUL;
                s.overlapped.OffsetHigh = 0xFFFF'FFFFUL;
            } else {
                s.overlapped.Offset = static_cast<DWORD>(eff_offset & 0xFFFF'FFFFULL);
                s.overlapped.OffsetHigh = static_cast<DWORD>(eff_offset >> 32);
            }
            s.overlapped.hEvent = s.event_handle;

            DWORD bytes_written = 0;
            const BOOL ok = WriteFile(state.win_handle, data.data(), clamped, &bytes_written, &s.overlapped);
            if (ok) {
                s.result = IOResult{bytes_written, 0, 0, false};
                s.state.store(kSlotCompleted, std::memory_order_release);
            } else {
                const DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) {
                    state.release_slot(idx);
                    rep.report(ErrorIO::WriteFailed, "WriteFile('{}') failed with Win32 error {}", state.path, err);
                    req.kind = IOOpKind::Write;
                    req.immediate = true;
                    req.immediate_result = make_error_result(ErrorIO::WriteFailed, static_cast<int>(err));
                    return req;
                }
            }

            if (use_cursor) {
                state.cursor = eff_offset + clamped;
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Write;
            req.immediate = false;
            return req;
        }
#endif

        // ---- AsyncWorker 后端 ----
        if constexpr (Backend == IOBackend::AsyncWorker) {
            std::uint32_t gen = 0;
            const std::uint32_t idx = state.alloc_slot(gen, IOOpKind::Write, data.size());

            AsyncWorkerPool::Job job;
            job.slot = &state.slots[idx];
            job.kind = IOOpKind::Write;
            job.buf = const_cast<std::byte*>(data.data());
            job.len = data.size();
            job.offset = eff_offset;
            job.is_append = (is_append && use_cursor);
#if !defined(_WIN32)
            job.fd = state.fd;
#else
            job.fp = state.fp;
            job.fp_mtx = &state.win_std_mtx;
#endif
            AsyncWorkerPool::instance().enqueue(job);

            if (use_cursor) {
                state.cursor = eff_offset + data.size();
            }
            req.slot = idx;
            req.generation = gen;
            req.kind = IOOpKind::Write;
            req.immediate = false;
            return req;
        }

        rep.report(ErrorIO::BackendUnavailable, "Unsupported IOBackend for write");
        req.kind = IOOpKind::Write;
        req.immediate = true;
        req.immediate_result = make_error_result(ErrorIO::BackendUnavailable);
        return req;
    }

    // ==================== fetch / try_fetch（对症下药） ====================

    IOResult IOContext::fetch(IORequest& req, Reporter rep) {
        if (!req.valid()) {
            rep.report(ErrorIO::InvalidRequest, "IOContext::fetch called with invalid or already-consumed IORequest");
            return make_error_result(ErrorIO::InvalidRequest);
        }

        // 同步后端 / 立即完成：零开销直出
        if (req.immediate) {
            const IOResult r = req.immediate_result;
            req.reset();
            return r;
        }

        if (!is_open() || req.slot >= m_impl->slots.size()) {
            req.reset();
            rep.report(ErrorIO::InvalidRequest, "IOContext::fetch called on closed context or mismatched request");
            return make_error_result(ErrorIO::InvalidRequest);
        }

        auto& s = m_impl->slots[req.slot];
        if (s.generation != req.generation || s.state.load(std::memory_order_acquire) == kSlotFree) {
            req.reset();
            rep.report(ErrorIO::InvalidRequest, "IOContext::fetch generation mismatch");
            return make_error_result(ErrorIO::InvalidRequest);
        }

#if ALIB0_INTERNAL_IO_URING_ENABLED
        if (m_impl->backend == IOBackend::IOUring) {
            while (s.state.load(std::memory_order_acquire) == kSlotPending) {
                m_impl->drain_uring_nonblocking();
                if (s.state.load(std::memory_order_acquire) != kSlotPending) {
                    break;
                }
                io_uring_cqe* cqe = nullptr;
                const int rc = io_uring_wait_cqe(&m_impl->ring, &cqe);
                if (rc == 0 && cqe != nullptr) {
                    m_impl->handle_uring_cqe(cqe);
                } else if (rc == -EINTR) {
                    continue;
                } else {
                    const ErrorIO err = (req.kind == IOOpKind::Read)
                        ? ErrorIO::ReadFailed
                        : ErrorIO::WriteFailed;
                    rep.report(err, "io_uring_wait_cqe failed: {}", std::generic_category().message(-rc));
                    m_impl->release_slot(req.slot);
                    req.reset();
                    return make_error_result(err, -rc);
                }
            }
        }
#endif
#if defined(_WIN32)
        if (m_impl->backend == IOBackend::WinAsync) {
            if (s.state.load(std::memory_order_acquire) == kSlotPending) {
                m_impl->check_win_slot(s, true);
            }
        }
#endif
        if (m_impl->backend == IOBackend::AsyncWorker) {
            AsyncWorkerPool::instance().wait_slot(s);
        }

        const IOResult out = s.result;
        m_impl->release_slot(req.slot);
        req.reset();

        if (!out.ok()) {
            rep.report(
                out.error(),
                "Async IO operation failed on '{}': {}",
                m_impl->path,
                std::generic_category().message(out.sys_errno)
            );
        }
        return out;
    }

    std::optional<IOResult> IOContext::try_fetch(IORequest& req, Reporter rep) {
        if (!req.valid()) {
            rep.report(ErrorIO::InvalidRequest, "IOContext::try_fetch called with invalid or already-consumed IORequest");
            return make_error_result(ErrorIO::InvalidRequest);
        }

        // 同步后端 / 立即完成：零开销直出
        if (req.immediate) {
            const IOResult r = req.immediate_result;
            req.reset();
            return r;
        }

        if (!is_open() || req.slot >= m_impl->slots.size()) {
            req.reset();
            rep.report(ErrorIO::InvalidRequest, "IOContext::try_fetch called on closed context or mismatched request");
            return make_error_result(ErrorIO::InvalidRequest);
        }

        auto& s = m_impl->slots[req.slot];
        if (s.generation != req.generation || s.state.load(std::memory_order_acquire) == kSlotFree) {
            req.reset();
            rep.report(ErrorIO::InvalidRequest, "IOContext::try_fetch generation mismatch");
            return make_error_result(ErrorIO::InvalidRequest);
        }

#if ALIB0_INTERNAL_IO_URING_ENABLED
        if (m_impl->backend == IOBackend::IOUring) {
            if (s.state.load(std::memory_order_acquire) == kSlotPending) {
                m_impl->drain_uring_nonblocking();
            }
        }
#endif
#if defined(_WIN32)
        if (m_impl->backend == IOBackend::WinAsync) {
            if (s.state.load(std::memory_order_acquire) == kSlotPending) {
                m_impl->check_win_slot(s, false);
            }
        }
#endif

        if (s.state.load(std::memory_order_acquire) != kSlotCompleted) {
            return std::nullopt;
        }

        const IOResult out = s.result;
        m_impl->release_slot(req.slot);
        req.reset();

        if (!out.ok()) {
            rep.report(
                out.error(),
                "Async IO operation failed on '{}': {}",
                m_impl->path,
                std::generic_category().message(out.sys_errno)
            );
        }
        return out;
    }

    std::size_t IOContext::poll(Reporter rep) {
        (void)rep;
        if (!is_open()) {
            return 0;
        }
#if ALIB0_INTERNAL_IO_URING_ENABLED
        if (m_impl->backend == IOBackend::IOUring) {
            return m_impl->drain_uring_nonblocking();
        }
#endif
#if defined(_WIN32)
        if (m_impl->backend == IOBackend::WinAsync) {
            std::size_t completed = 0;
            for (auto& s : m_impl->slots) {
                if (s.state.load(std::memory_order_acquire) == kSlotPending &&
                    m_impl->check_win_slot(s, false)) {
                    ++completed;
                }
            }
            return completed;
        }
#endif
        if (m_impl->backend == IOBackend::AsyncWorker) {
            std::size_t ready = 0;
            for (const auto& s : m_impl->slots) {
                if (s.state.load(std::memory_order_acquire) == kSlotCompleted) {
                    ++ready;
                }
            }
            return ready;
        }
        return 0;
    }

    void IOContext::wait_all(Reporter rep) {
        if (m_impl) {
            m_impl->wait_all_internal(rep);
        }
    }

    bool IOContext::flush(Reporter rep) {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::flush called on closed context");
            return false;
        }
        if (m_impl->backend == IOBackend::Memory) {
            return true;
        }
        if (m_impl->backend == IOBackend::Mmap) {
            if (m_impl->mapped_ptr != nullptr && m_impl->mapped_writable && m_impl->mapped_size > 0) {
#if defined(_WIN32)
                if (!FlushViewOfFile(m_impl->mapped_ptr, m_impl->mapped_size)) {
                    rep.report(ErrorIO::FlushFailed, "FlushViewOfFile('{}') failed", m_impl->path);
                    return false;
                }
#else
                if (::msync(m_impl->mapped_ptr, m_impl->mapped_size, MS_SYNC) != 0) {
                    rep.report(ErrorIO::FlushFailed, "msync('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                    return false;
                }
#endif
            }
            return true;
        }
        if (m_impl->backend == IOBackend::Std && m_impl->fp != nullptr) {
            if (std::fflush(m_impl->fp) != 0) {
                rep.report(ErrorIO::FlushFailed, "fflush('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                return false;
            }
            return true;
        }
#if !defined(_WIN32)
        if (m_impl->fd >= 0) {
            if (::fsync(m_impl->fd) != 0) {
                rep.report(ErrorIO::FlushFailed, "fsync('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                return false;
            }
            return true;
        }
#else
        if (m_impl->win_handle != INVALID_HANDLE_VALUE) {
            if (!FlushFileBuffers(m_impl->win_handle)) {
                rep.report(ErrorIO::FlushFailed, "FlushFileBuffers('{}') failed", m_impl->path);
                return false;
            }
            return true;
        }
        if (m_impl->fp != nullptr) {
            std::lock_guard<std::mutex> lock(m_impl->win_std_mtx);
            if (std::fflush(m_impl->fp) != 0) {
                rep.report(ErrorIO::FlushFailed, "fflush('{}') failed: {}", m_impl->path, std::generic_category().message(errno));
                return false;
            }
            return true;
        }
#endif
        return true;
    }

    std::span<const std::byte> IOContext::mapped_span() const noexcept {
        if (!is_open()) {
            return {};
        }
        if (m_impl->backend == IOBackend::Memory) {
            if (m_impl->mem_owned) {
                return std::span<const std::byte>(m_impl->mem_buf->data(), m_impl->mem_buf->size());
            }
            return (m_impl->mem_view_ptr != nullptr)
                ? std::span<const std::byte>(m_impl->mem_view_ptr, m_impl->mem_view_size)
                : std::span<const std::byte>{};
        }
        if (m_impl->backend != IOBackend::Mmap || m_impl->mapped_ptr == nullptr) {
            return {};
        }
        return std::span<const std::byte>(m_impl->mapped_ptr, m_impl->mapped_size);
    }

    std::span<std::byte> IOContext::mapped_mut_span() noexcept {
        if (!is_open()) {
            return {};
        }
        if (m_impl->backend == IOBackend::Memory) {
            if (!m_impl->mem_owned || !mode_can_write(m_impl->mode)) {
                return {};
            }
            return std::span<std::byte>(m_impl->mem_buf->data(), m_impl->mem_buf->size());
        }
        if (m_impl->backend != IOBackend::Mmap ||
            m_impl->mapped_ptr == nullptr || !m_impl->mapped_writable) {
            return {};
        }
        return std::span<std::byte>(m_impl->mapped_ptr, m_impl->mapped_size);
    }

    std::optional<std::pmr::vector<std::byte>> IOContext::take_memory() {
        if (!is_open() || m_impl->backend != IOBackend::Memory || !m_impl->mem_owned ||
            !m_impl->mem_buf || !mode_can_write(m_impl->mode)) {
            return std::nullopt;
        }
        auto* mr = m_impl->mem_buf->get_allocator().resource();
        std::pmr::vector<std::byte> out(std::move(*m_impl->mem_buf));
        *m_impl->mem_buf = std::pmr::vector<std::byte>(mr);
        m_impl->cursor = 0;
        return out;
    }

    void IOContext::clear_memory() noexcept {
        if (is_open() && m_impl->backend == IOBackend::Memory && m_impl->mem_owned &&
            m_impl->mem_buf && mode_can_write(m_impl->mode)) {
            m_impl->mem_buf->clear();
            m_impl->cursor = 0;
        }
    }

    void IOContext::set_memory_limit(std::size_t max_bytes) noexcept {
        if (is_open() && m_impl->backend == IOBackend::Memory) {
            m_impl->mem_max_bytes = max_bytes;
        }
    }

    std::size_t IOContext::memory_limit() const noexcept {
        return (is_open() && m_impl->backend == IOBackend::Memory) ? m_impl->mem_max_bytes : 0;
    }

    void IOContext::close(Reporter rep) {
        if (m_impl) {
            m_impl->close_internal(rep);
            m_impl.reset();
        }
    }

    // ==================== Async Whole-File Futures ====================

    std::optional<IOBytesFuture> IOContext::try_get_async(
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        if (!is_open() || !is_async()) {
            return std::nullopt;
        }
        const auto total_opt = size(rep);
        if (!total_opt.has_value()) {
            return std::nullopt;
        }
        if (*total_opt > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            rep.report(ErrorIO::ReadFailed, "IOContext::try_get_async file size {} exceeds size_t", *total_opt);
            return std::nullopt;
        }
        const std::size_t total = static_cast<std::size_t>(*total_opt);
        std::unique_ptr<std::pmr::vector<std::byte>> buf;
        try {
            buf = std::make_unique<std::pmr::vector<std::byte>>(total, mr ? mr : std::pmr::get_default_resource());
        } catch (const std::bad_alloc&) {
            rep.report(ErrorIO::ReadFailed, "IOContext::try_get_async out of memory for {} bytes", total);
            return std::nullopt;
        }
        IORequest req;
        if (total > 0) {
            req = read(std::span<std::byte>(buf->data(), total), 0, rep);
        }
        return IOBytesFuture(this, std::move(buf), total, std::move(req));
    }

    std::optional<IOTextFuture> IOContext::try_get_text_async(
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        if (!is_open() || !is_async()) {
            return std::nullopt;
        }
        const auto total_opt = size(rep);
        if (!total_opt.has_value()) {
            return std::nullopt;
        }
        if (*total_opt > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            rep.report(ErrorIO::ReadFailed, "IOContext::try_get_text_async file size {} exceeds size_t", *total_opt);
            return std::nullopt;
        }
        const std::size_t total = static_cast<std::size_t>(*total_opt);
        std::unique_ptr<std::pmr::string> buf;
        try {
            // 堆上固定地址：即使短字符串触发 SSO，移动 IODataFuture 时指针仍绝对稳定！
            buf = std::make_unique<std::pmr::string>(total, '\0', mr ? mr : std::pmr::get_default_resource());
        } catch (const std::bad_alloc&) {
            rep.report(ErrorIO::ReadFailed, "IOContext::try_get_text_async out of memory for {} bytes", total);
            return std::nullopt;
        }
        IORequest req;
        if (total > 0) {
            req = read(
                std::span<std::byte>(reinterpret_cast<std::byte*>(buf->data()), total),
                0,
                rep
            );
        }
        return IOTextFuture(this, std::move(buf), total, std::move(req));
    }

    // ==================== Paged Iterator ====================

    struct IOPageIterator::State {
        IOContext* ctx = nullptr;
        std::size_t page_size = io_default_page_size;
        std::uint64_t file_size = 0;
        std::uint64_t cur_offset = 0;
        std::uint64_t next_submit_offset = 0;
        std::span<const std::byte> cur_view {};
        Reporter rep {};
        bool done = true;
        bool had_error = false;
        bool is_mmap = false;
        bool is_async = false;
        bool sequential = false;

        // 非 Mmap 后端使用：同步用 bufs[0]，异步用 bufs[0..1] 双缓冲预取
        std::pmr::vector<std::byte> bufs[2];
        int active_buf = 0;
        IORequest prefetch_req {};
        std::uint64_t prefetch_offset = 0;
        bool has_prefetch = false;

        State(std::pmr::memory_resource* mr)
            : bufs{std::pmr::vector<std::byte>(mr), std::pmr::vector<std::byte>(mr)} {}

        ~State() {
            if (ctx != nullptr && has_prefetch && prefetch_req.valid()) {
                (void)ctx->fetch(prefetch_req, Reporter::silent());
            }
        }

        void submit_prefetch() {
            if (next_submit_offset >= file_size) {
                has_prefetch = false;
                return;
            }
            const int next_buf = active_buf ^ 1;
            const std::size_t chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(page_size, file_size - next_submit_offset)
            );
            bufs[next_buf].resize(chunk);
            prefetch_offset = next_submit_offset;
            prefetch_req = ctx->read(
                std::span<std::byte>(bufs[next_buf].data(), chunk),
                prefetch_offset,
                rep
            );
            next_submit_offset += chunk;
            has_prefetch = true;
        }

        void load_first(std::size_t maximum_count) {
            if (maximum_count == 0 || ctx == nullptr || !ctx->is_open()) {
                done = true;
                return;
            }
            if (page_size == 0) page_size = io_default_page_size;
            const auto limit = maximum_count == std::numeric_limits<std::size_t>::max()
                ? std::numeric_limits<std::uint64_t>::max() : std::uint64_t(maximum_count);
            if (ctx->backend() == IOBackend::Sequential) {
                sequential = true;
                file_size = limit;
                done = false;
                advance();
                return;
            }
            const auto sz_opt = ctx->size(rep);
            if (!sz_opt.has_value() || *sz_opt == 0) {
                had_error = !sz_opt.has_value();
                done = true;
                return;
            }
            file_size = std::min(*sz_opt, limit);
            done = false;
            cur_offset = 0;

            if (ctx->backend() == IOBackend::Mmap || ctx->backend() == IOBackend::Memory) {
                is_mmap = true;
                advance();
                return;
            }

            is_async = ctx->is_async();
            const std::size_t first_chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(page_size, file_size)
            );
            active_buf = 0;
            bufs[0].resize(first_chunk);
            auto req0 = ctx->read(
                std::span<std::byte>(bufs[0].data(), first_chunk),
                0,
                rep
            );
            next_submit_offset = first_chunk;

            // 异步后端立刻预取下一页，与当前页处理重叠！
            if (is_async && next_submit_offset < file_size) {
                submit_prefetch();
            }

            const auto res0 = ctx->fetch(req0, rep);
            if (!res0.ok()) {
                had_error = true;
                done = true;
                cur_view = {};
                return;
            }
            if (res0.bytes != first_chunk) {
                had_error = true;
                rep.report(ErrorIO::ReadFailed, "Short first page");
                done = true;
                cur_view = {};
                return;
            }
            cur_view = std::span<const std::byte>(bufs[0].data(), res0.bytes);
        }

        void advance() {
            if (done) {
                return;
            }
            if (is_mmap) {
                const auto full = ctx->mapped_span();
                const auto live_size = std::min<std::uint64_t>(full.size(), file_size);
                if (next_submit_offset >= live_size) {
                    done = true;
                    cur_view = {};
                    return;
                }
                cur_offset = next_submit_offset;
                const std::size_t chunk = static_cast<std::size_t>(
                    std::min<std::uint64_t>(page_size, live_size - cur_offset)
                );
                cur_view = full.subspan(static_cast<std::size_t>(cur_offset), chunk);
                next_submit_offset += chunk;
                return;
            }

            if (is_async) {
                if (!has_prefetch) {
                    done = true;
                    cur_view = {};
                    return;
                }
                // 切换到预取缓冲并收割预取结果
                active_buf ^= 1;
                cur_offset = prefetch_offset;
                auto req = std::move(prefetch_req);
                has_prefetch = false;

                // 若还有后续页，立刻提交下一页预取
                if (next_submit_offset < file_size) {
                    submit_prefetch();
                }

                const auto res = ctx->fetch(req, rep);
                if (!res.ok()) {
                    had_error = true;
                    done = true;
                    cur_view = {};
                    return;
                }
                if (res.bytes != bufs[active_buf].size()) {
                    had_error = true;
                    rep.report(ErrorIO::ReadFailed, "Short prefetched page");
                    done = true;
                    cur_view = {};
                    return;
                }
                cur_view = std::span<const std::byte>(bufs[active_buf].data(), res.bytes);
                return;
            }

            // 同步后端复用单页缓冲；顺序流仅按实际读取字节数推进。
            if (next_submit_offset >= file_size) {
                done = true;
                cur_view = {};
                return;
            }
            cur_offset = next_submit_offset;
            const std::size_t chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(page_size, file_size - cur_offset)
            );
            bufs[0].resize(chunk);
            auto req = ctx->read(
                std::span<std::byte>(bufs[0].data(), chunk),
                sequential ? io_current_offset : cur_offset,
                rep
            );
            const auto res = ctx->fetch(req, rep);
            if (!res.ok()) {
                had_error = true;
                done = true;
                cur_view = {};
                return;
            }
            if (res.bytes == 0) {
                if (!sequential) {
                    had_error = true;
                    rep.report(ErrorIO::ReadFailed, "Unexpected end of input");
                }
                done = true;
                cur_view = {};
                return;
            }
            next_submit_offset = cur_offset + res.bytes;
            cur_view = std::span<const std::byte>(bufs[0].data(), res.bytes);
        }
    };

    IOPageIterator::IOPageIterator() noexcept = default;
    IOPageIterator::~IOPageIterator() = default;
    IOPageIterator::IOPageIterator(IOPageIterator&& other) noexcept = default;
    IOPageIterator& IOPageIterator::operator=(IOPageIterator&& other) noexcept = default;
    IOPageIterator::IOPageIterator(std::unique_ptr<State> state) noexcept
        : m_state(std::move(state)) {}

    std::span<const std::byte> IOPageIterator::operator*() const noexcept {
        return (m_state && !m_state->done) ? m_state->cur_view : std::span<const std::byte>{};
    }

    std::uint64_t IOPageIterator::offset() const noexcept {
        return (m_state && !m_state->done) ? m_state->cur_offset : 0;
    }

    bool IOPageIterator::at_end() const noexcept {
        return !m_state || m_state->done;
    }

    bool IOPageIterator::failed() const noexcept {
        return m_state != nullptr && m_state->had_error;
    }

    IOPageIterator& IOPageIterator::operator++() {
        if (m_state && !m_state->done) {
            m_state->advance();
        }
        return *this;
    }

    IOPageIterator IOPageRange::begin() const {
        auto state = std::make_unique<IOPageIterator::State>(
            mr ? mr : std::pmr::get_default_resource()
        );
        state->ctx = ctx;
        state->page_size = page_size;
        state->rep = rep;
        state->load_first(maximum_count);
        return IOPageIterator(std::move(state));
    }

    // ==================== High-Level Convenience Helpers ====================

    std::optional<std::pmr::vector<std::byte>> IOContext::read_all_bytes(
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::read_all_bytes called on closed context");
            return std::nullopt;
        }
        const auto total_opt = size(rep);
        if (!total_opt.has_value()) {
            return std::nullopt;
        }
        const std::size_t total = static_cast<std::size_t>(*total_opt);
        std::pmr::vector<std::byte> out(total, mr);
        std::size_t done = 0;
        while (done < total) {
            auto req = read(std::span<std::byte>(out.data() + done, total - done), done, rep);
            const auto res = fetch(req, rep);
            if (!res.ok()) {
                return std::nullopt;
            }
            if (res.bytes == 0) {
                out.resize(done);
                break;
            }
            done += res.bytes;
        }
        return out;
    }

    std::optional<std::pmr::string> IOContext::read_all_text(
        Reporter rep,
        std::pmr::memory_resource* mr
    ) {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::read_all_text called on closed context");
            return std::nullopt;
        }
        const auto total_opt = size(rep);
        if (!total_opt.has_value()) {
            return std::nullopt;
        }
        const std::size_t total = static_cast<std::size_t>(*total_opt);
        std::pmr::string out(total, '\0', mr);
        std::size_t done = 0;
        while (done < total) {
            auto req = read(
                std::span<std::byte>(reinterpret_cast<std::byte*>(out.data() + done), total - done),
                done,
                rep
            );
            const auto res = fetch(req, rep);
            if (!res.ok()) {
                return std::nullopt;
            }
            if (res.bytes == 0) {
                out.resize(done);
                break;
            }
            done += res.bytes;
        }
        return out;
    }

    bool IOContext::write_all(std::span<const std::byte> data, Reporter rep) {
        if (!is_open()) {
            rep.report(ErrorIO::NotOpen, "IOContext::write_all called on closed context");
            return false;
        }
        std::size_t done = 0;
        while (done < data.size()) {
            auto req = write(data.subspan(done), io_current_offset, rep);
            const auto res = fetch(req, rep);
            if (!res.ok() || res.bytes == 0) {
                return false;
            }
            done += res.bytes;
        }
        return true;
    }

}
