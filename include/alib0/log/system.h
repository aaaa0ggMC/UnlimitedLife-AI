#pragma once

#include <alib0/error.h>
#include <alib0/log/config.h>
#include <alib0/log/mod.h>
#include <alib0/log/record.h>
#include <alib0/log/streamed_context.h>
#include <alib0/storage.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <iterator>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace alib0 {

    namespace internal {

        struct TransparentStringHash {
            using is_transparent = void;
            [[nodiscard]] inline std::size_t operator()(std::string_view sv) const noexcept {
                return std::hash<std::string_view>{}(sv);
            }
            [[nodiscard]] inline std::size_t operator()(const std::string& s) const noexcept {
                return std::hash<std::string_view>{}(s);
            }
        };

        struct TransparentStringEqual {
            using is_transparent = void;
            [[nodiscard]] inline bool operator()(std::string_view a, std::string_view b) const noexcept {
                return a == b;
            }
        };

        /// 分段只增指针数组：供 locked 快路径无锁遍历，永不重分配既有块
        template<class T>
        struct AppendOnlyPtrArray {
            static constexpr std::size_t kChunkBits = 4;
            static constexpr std::size_t kChunkSize = std::size_t{1} << kChunkBits;
            static constexpr std::size_t kChunkMask = kChunkSize - 1;
            static constexpr std::size_t kMaxChunks = 32;
            static constexpr std::size_t kMaxItems = kChunkSize * kMaxChunks;

            using Chunk = std::array<T*, kChunkSize>;

            std::array<std::atomic<Chunk*>, kMaxChunks> chunks {};
            std::atomic<std::size_t> count { 0 };

            AppendOnlyPtrArray() noexcept = default;
            AppendOnlyPtrArray(const AppendOnlyPtrArray&) = delete;
            AppendOnlyPtrArray& operator=(const AppendOnlyPtrArray&) = delete;

            ~AppendOnlyPtrArray() {
                for (auto& slot : chunks) {
                    delete slot.load(std::memory_order_relaxed);
                }
            }

            /// 仅在持有 mod_lock 时调用
            [[nodiscard]] inline bool push(T* ptr) {
                const std::size_t idx = count.load(std::memory_order_relaxed);
                if (idx >= kMaxItems) {
                    return false;
                }
                const std::size_t cidx = idx >> kChunkBits;
                Chunk* chunk = chunks[cidx].load(std::memory_order_relaxed);
                if (chunk == nullptr) {
                    chunk = new Chunk {};
                    chunks[cidx].store(chunk, std::memory_order_release);
                }
                (*chunk)[idx & kChunkMask] = ptr;
                count.store(idx + 1, std::memory_order_release);
                return true;
            }

            /// 仅在持有 mod_lock 且 mods_locked == false（无快路径读者）时调用
            inline void rebuild(const std::vector<std::shared_ptr<T>>& items) {
                const std::size_t n = items.size() < kMaxItems ? items.size() : kMaxItems;
                for (std::size_t i = 0; i < n; ++i) {
                    const std::size_t cidx = i >> kChunkBits;
                    Chunk* chunk = chunks[cidx].load(std::memory_order_relaxed);
                    if (chunk == nullptr) {
                        chunk = new Chunk {};
                        chunks[cidx].store(chunk, std::memory_order_release);
                    }
                    (*chunk)[i & kChunkMask] = items[i].get();
                }
                count.store(n, std::memory_order_release);
            }

            template<class Fn>
            inline void for_each(Fn&& fn) const {
                const std::size_t n = count.load(std::memory_order_acquire);
                for (std::size_t i = 0; i < n; ++i) {
                    Chunk* chunk = chunks[i >> kChunkBits].load(std::memory_order_relaxed);
                    fn((*chunk)[i & kChunkMask]);
                }
            }
        };

        /// RAII 快路径读者计数守卫
        struct FastReaderGuard {
            std::atomic<std::uint32_t>& counter;
            inline explicit FastReaderGuard(std::atomic<std::uint32_t>& c) noexcept : counter(c) {
                counter.fetch_add(1, std::memory_order_seq_cst);
            }
            inline ~FastReaderGuard() {
                counter.fetch_sub(1, std::memory_order_release);
            }
            FastReaderGuard(const FastReaderGuard&) = delete;
            FastReaderGuard& operator=(const FastReaderGuard&) = delete;
        };

    }

    struct Logger;

    /// 核心日志引擎：管理消息队列、消费者线程、Targets / Filters 与内存池
    struct LogSystem {
        using TargetSnapshot = std::vector<std::shared_ptr<LogTarget>>;
        using FilterSnapshot = std::vector<std::shared_ptr<LogFilter>>;

        LogSystemConfig config;

    private:
        friend struct Logger;

        // ===== 内存池声明最前，确保析构最晚 =====
        std::pmr::synchronized_pool_resource msg_buf;
    public:
        std::pmr::synchronized_pool_resource msg_str_buf;
        std::pmr::polymorphic_allocator<char> msg_str_alloc;

    private:
        // ===== Header 常量池（unordered_set 节点地址稳定） =====
        std::mutex header_lock;
        std::unordered_set<
            std::string,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > header_pool;

        // ===== Modules（Targets / Filters） =====
        mutable std::mutex mod_lock;
        std::atomic<bool> mods_locked { true };
        std::atomic<std::uint32_t> active_fast_readers { 0 };
        std::atomic<bool> has_filters { false };

        internal::AppendOnlyPtrArray<LogTarget> fast_targets;
        internal::AppendOnlyPtrArray<LogFilter> fast_filters;

        std::vector<std::shared_ptr<LogTarget>> targets;
        std::shared_ptr<const TargetSnapshot> targets_snapshot;
        std::unordered_map<
            std::string,
            std::size_t,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > target_index;

        std::vector<std::shared_ptr<LogFilter>> filters;
        std::shared_ptr<const FilterSnapshot> filters_snapshot;
        std::unordered_map<
            std::string,
            std::size_t,
            internal::TransparentStringHash,
            internal::TransparentStringEqual
        > filter_index;

        // ===== 消息队列与线程同步 =====
        using RecordPool = SlotPool<LogRecord, {.use_freelist = false, .use_scan_hint = true, .stable_address = true}>;

        std::mutex msg_lock;
        std::condition_variable cv;
        std::condition_variable flush_cv;
        RecordPool record_pool;
        std::deque<std::size_t> pending_indices;
        std::atomic<std::size_t> message_size { 0 };
        std::uint32_t waiting_consumers { 0 };
        std::uint32_t pending_wakeups { 0 };
        std::uint32_t in_flight_consumers { 0 };
        std::uint64_t back_pressure_threshold { 0 };
        std::atomic<bool> running { true };
        std::timespec start_ts {};

        // ===== 运行期诊断统计 =====
        std::atomic<std::uint64_t> stat_cv_waits { 0 };
        std::atomic<std::uint64_t> stat_cv_notifies { 0 };
        std::atomic<std::uint64_t> stat_empty_wakeups { 0 };
        std::atomic<std::uint64_t> stat_dropped { 0 };
        std::atomic<std::uint64_t> stat_pushed { 0 };
        std::atomic<std::uint64_t> stat_processed { 0 };

        // ===== 消费者线程池声明最后，确保析构时最先 join =====
        std::vector<std::jthread> consumers;

        void setup_consumer_threads();
        void consumer_func();
        std::size_t fetch_indices(std::vector<std::size_t>& batch_indices);
        void write_record_indices(std::span<const std::size_t> indices, bool autoflush);
        void release_record_indices(std::span<const std::size_t> indices);
        std::string_view register_header(std::string_view val);

        void rebuild_target_snapshot_locked();
        void rebuild_filter_snapshot_locked();
        bool run_pre_filters(int level, std::string_view body, const LogMsgConfig& cfg);

    public:
        explicit LogSystem(const LogSystemConfig& cfg = LogSystemConfig{});
        ~LogSystem();

        LogSystem(const LogSystem&) = delete;
        LogSystem& operator=(const LogSystem&) = delete;

        /// 锁定 mods（append-only，零锁快路径）
        void lock_mods();
        /// 解锁 mods（等待在途快路径批次结束后允许 remove / clear）
        void unlock_mods();
        [[nodiscard]] inline bool is_mods_locked() const noexcept {
            return mods_locked.load(std::memory_order_acquire);
        }

        /// 获取当前统计信息快照
        [[nodiscard]] LogStats stats() const noexcept;
        void reset_stats() noexcept;

        /// 推送消息（零拷贝移动 pmr::string）
        bool push_message_pmr(
            int level,
            std::string_view header,
            std::pmr::string&& body,
            const LogMsgConfig& cfg
        );

        /// 推送纯文本消息
        inline bool push_message(
            int level,
            std::string_view header,
            std::string_view body,
            const LogMsgConfig& cfg
        ) {
            std::pmr::string str(msg_str_alloc);
            str.assign(body);
            return push_message_pmr(level, header, std::move(str), cfg);
        }

        /// 将一批消息写入 Targets
        void write_messages(std::span<LogRecord> records, bool autoflush = true);

        /// 刷新所有 Target 缓冲
        void flush_targets();

        /// 强制排空队列并刷新所有 Target
        void flush();

        /// 添加 Target 或 Filter（locked 与 unlocked 均支持新增；locked 下禁止重名覆盖）
        template<IsLogMod T, class... Args>
        inline std::shared_ptr<T> add_mod(
            std::string_view name,
            Reporter rep,
            Args&&... args
        ) {
            auto ptr = std::make_shared<T>(std::forward<Args>(args)...);
            ptr->m_type_id = internal::type_id<T>();

            std::lock_guard<std::mutex> lock(mod_lock);
            const bool locked = mods_locked.load(std::memory_order_relaxed);

            if constexpr (IsLogTarget<T>) {
                auto it = target_index.find(name);
                if (it != target_index.end()) {
                    if (locked) {
                        rep.report(ErrorLog::ModLocked, "Cannot overwrite target '{}' while mods are locked", name);
                        return nullptr;
                    }
                    targets[it->second] = ptr;
                    rebuild_target_snapshot_locked();
                    return ptr;
                }
                if (locked && !fast_targets.push(ptr.get())) {
                    rep.report(ErrorLog::ModCapacityExceeded, "Target capacity exceeded when adding '{}'", name);
                    return nullptr;
                }
                target_index.emplace(std::string(name), targets.size());
                targets.push_back(ptr);
                if (!locked) {
                    rebuild_target_snapshot_locked();
                }
                return ptr;
            } else {
                auto it = filter_index.find(name);
                if (it != filter_index.end()) {
                    if (locked) {
                        rep.report(ErrorLog::ModLocked, "Cannot overwrite filter '{}' while mods are locked", name);
                        return nullptr;
                    }
                    filters[it->second] = ptr;
                    rebuild_filter_snapshot_locked();
                    return ptr;
                }
                if (locked && !fast_filters.push(ptr.get())) {
                    rep.report(ErrorLog::ModCapacityExceeded, "Filter capacity exceeded when adding '{}'", name);
                    return nullptr;
                }
                filter_index.emplace(std::string(name), filters.size());
                filters.push_back(ptr);
                has_filters.store(true, std::memory_order_release);
                if (!locked) {
                    rebuild_filter_snapshot_locked();
                }
                return ptr;
            }
        }

        /// 便捷重载：省略 Reporter（使用默认 Reporter）
        template<IsLogMod T>
        inline std::shared_ptr<T> add_mod(std::string_view name) {
            return add_mod<T>(name, Reporter());
        }

        template<IsLogMod T, class Arg0, class... Args>
            requires (!std::convertible_to<Arg0, Reporter>)
        inline std::shared_ptr<T> add_mod(std::string_view name, Arg0&& arg0, Args&&... args) {
            return add_mod<T>(name, Reporter(), std::forward<Arg0>(arg0), std::forward<Args>(args)...);
        }

        /// 移除指定 Target 或 Filter（需先 unlock_mods）
        template<IsLogMod T = LogTarget>
        inline bool remove_mod(std::string_view name, Reporter rep = Reporter()) {
            std::lock_guard<std::mutex> lock(mod_lock);
            if (mods_locked.load(std::memory_order_relaxed)) {
                rep.report(ErrorLog::ModLocked, "Cannot remove mod '{}' while mods are locked", name);
                return false;
            }
            if constexpr (IsLogTarget<T>) {
                auto it = target_index.find(name);
                if (it == target_index.end()) {
                    rep.report(ErrorLog::ModNotFound, "Target '{}' not found", name);
                    return false;
                }
                const std::size_t idx = it->second;
                target_index.erase(it);
                for (auto& [k, v] : target_index) {
                    if (v > idx) {
                        --v;
                    }
                }
                targets.erase(targets.begin() + static_cast<std::ptrdiff_t>(idx));
                rebuild_target_snapshot_locked();
                return true;
            } else {
                auto it = filter_index.find(name);
                if (it == filter_index.end()) {
                    rep.report(ErrorLog::ModNotFound, "Filter '{}' not found", name);
                    return false;
                }
                const std::size_t idx = it->second;
                filter_index.erase(it);
                for (auto& [k, v] : filter_index) {
                    if (v > idx) {
                        --v;
                    }
                }
                filters.erase(filters.begin() + static_cast<std::ptrdiff_t>(idx));
                has_filters.store(!filters.empty(), std::memory_order_release);
                rebuild_filter_snapshot_locked();
                return true;
            }
        }

        bool clear_targets(Reporter rep = Reporter());
        bool clear_filters(Reporter rep = Reporter());
        bool clear_mods(Reporter rep = Reporter());

        /// 无 RTTI 的安全类型查询（返回 shared_ptr 保持生命周期安全）
        template<IsLogMod T>
        [[nodiscard]] inline std::shared_ptr<T> get_mod(std::string_view name) const {
            std::lock_guard<std::mutex> lock(mod_lock);
            if constexpr (IsLogTarget<T>) {
                auto it = target_index.find(name);
                if (it == target_index.end()) {
                    return nullptr;
                }
                const auto& base = targets[it->second];
                if constexpr (std::same_as<T, LogTarget>) {
                    return base;
                } else {
                    if (base->m_type_id != internal::type_id<T>()) {
                        return nullptr;
                    }
                    return std::static_pointer_cast<T>(base);
                }
            } else {
                auto it = filter_index.find(name);
                if (it == filter_index.end()) {
                    return nullptr;
                }
                const auto& base = filters[it->second];
                if constexpr (std::same_as<T, LogFilter>) {
                    return base;
                } else {
                    if (base->m_type_id != internal::type_id<T>()) {
                        return nullptr;
                    }
                    return std::static_pointer_cast<T>(base);
                }
            }
        }
    };

    /// 轻量模块日志句柄（原 alib5::LogFactory）
    struct Logger {
        LogSystem& system;
        LoggerConfig cfg;

        inline explicit Logger(LogSystem& sys, const LoggerConfig& icfg = LoggerConfig{})
            : system(sys), cfg(icfg) {
            if (!cfg.header.empty()) {
                cfg.header = system.register_header(cfg.header);
            }
        }

        inline Logger(
            LogSystem& sys,
            std::string_view header,
            LogLevel def_level = LogLevel::Info,
            LoggerConfig::LevelKeepFn keep_fn = nullptr,
            const LogMsgConfig& msg_cfg = LogMsgConfig{}
        ) : system(sys)
          , cfg {
                .header = header.empty() ? std::string_view{} : sys.register_header(header),
                .default_level = static_cast<int>(def_level),
                .level_should_keep = keep_fn,
                .msg = msg_cfg
            } {}

        [[nodiscard]] inline bool should_log(int level) const noexcept {
            return !cfg.level_should_keep || cfg.level_should_keep(level);
        }

        [[nodiscard]] inline auto& get_msg_str_alloc() noexcept {
            return system.msg_str_alloc;
        }

        [[nodiscard]] inline const LogMsgConfig& get_msg_config() const noexcept {
            return cfg.msg;
        }

        /// 零拷贝提交已构建在 msg_str_alloc 上的 pmr::string
        inline bool log_pmr(int level, std::pmr::string&& body, const LogMsgConfig& msg_cfg) {
            if (!should_log(level)) {
                return false;
            }
            return system.push_message_pmr(level, cfg.header, std::move(body), msg_cfg);
        }

        /// 流式上下文入口：log() / log(level) / log << ... << endlog
        [[nodiscard]] inline StreamedContext<Logger> operator()() {
            return StreamedContext<Logger>(cfg.default_level, *this, should_log(cfg.default_level));
        }

        [[nodiscard]] inline StreamedContext<Logger> operator()(int level) {
            return StreamedContext<Logger>(level, *this, should_log(level));
        }

        [[nodiscard]] inline StreamedContext<Logger> operator()(LogLevel level) {
            const int lvl = static_cast<int>(level);
            return StreamedContext<Logger>(lvl, *this, should_log(lvl));
        }

        template<class T>
        inline auto operator<<(T&& val) {
            return (*this)() << std::forward<T>(val);
        }

        inline bool log(int level, std::string_view message) {
            if (!should_log(level)) {
                return false;
            }
            return system.push_message(level, cfg.header, message, cfg.msg);
        }

        inline bool log(LogLevel level, std::string_view message) {
            return log(static_cast<int>(level), message);
        }

        template<class Arg0, class... Args>
        inline bool log(int level, std::format_string<Arg0, Args...> fmt, Arg0&& arg0, Args&&... args) {
            if (!should_log(level)) {
                return false;
            }
            std::pmr::string str(system.msg_str_alloc);
            try {
                std::format_to(
                    std::back_inserter(str),
                    fmt,
                    std::forward<Arg0>(arg0),
                    std::forward<Args>(args)...
                );
            } catch (...) {
                str.assign(error_failed_format_message);
            }
            return system.push_message_pmr(level, cfg.header, std::move(str), cfg.msg);
        }

        template<class Arg0, class... Args>
        inline bool log(LogLevel level, std::format_string<Arg0, Args...> fmt, Arg0&& arg0, Args&&... args) {
            return log(static_cast<int>(level), fmt, std::forward<Arg0>(arg0), std::forward<Args>(args)...);
        }

        /// 运行期动态格式串（安全截获 std::format_error 并经由 Reporter 上报）
        template<class... Args>
        inline bool log_dynamic(
            int level,
            Reporter rep,
            std::string_view fmt,
            Args&&... args
        ) {
            if (!should_log(level)) {
                return false;
            }
            std::pmr::string str(system.msg_str_alloc);
            try {
                std::format_to(
                    std::back_inserter(str),
                    std::dynamic_format(fmt),
                    std::forward<Args>(args)...
                );
            } catch (const std::exception& ex) {
                rep.report_exception(ErrorLog::FormatFailed, ex);
                return false;
            }
            return system.push_message_pmr(level, cfg.header, std::move(str), cfg.msg);
        }

        template<class... Args>
        inline bool log_dynamic(
            LogLevel level,
            Reporter rep,
            std::string_view fmt,
            Args&&... args
        ) {
            return log_dynamic(static_cast<int>(level), rep, fmt, std::forward<Args>(args)...);
        }

        // ===== 常用级别快捷入口 =====
        inline bool trace(std::string_view msg) { return log(LogLevel::Trace, msg); }
        inline bool debug(std::string_view msg) { return log(LogLevel::Debug, msg); }
        inline bool info(std::string_view msg)  { return log(LogLevel::Info, msg); }
        inline bool warn(std::string_view msg)  { return log(LogLevel::Warn, msg); }
        inline bool error(std::string_view msg) { return log(LogLevel::Error, msg); }
        inline bool critical(std::string_view msg) { return log(LogLevel::Critical, msg); }

        template<class Arg0, class... Args>
        inline bool trace(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Trace, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
        template<class Arg0, class... Args>
        inline bool debug(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Debug, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
        template<class Arg0, class... Args>
        inline bool info(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Info, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
        template<class Arg0, class... Args>
        inline bool warn(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Warn, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
        template<class Arg0, class... Args>
        inline bool error(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Error, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
        template<class Arg0, class... Args>
        inline bool critical(std::format_string<Arg0, Args...> fmt, Arg0&& a0, Args&&... args) {
            return log(LogLevel::Critical, fmt, std::forward<Arg0>(a0), std::forward<Args>(args)...);
        }
    };

}
