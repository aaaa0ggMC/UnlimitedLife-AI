#include <alib0/log.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <ctime>

namespace alib0 {

    namespace {
        inline void monotonic_now(std::timespec& ts) noexcept {
#if defined(__linux__) && defined(CLOCK_MONOTONIC_COARSE)
            clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
#elif defined(__linux__) && defined(CLOCK_MONOTONIC)
            clock_gettime(CLOCK_MONOTONIC, &ts);
#else
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()
            ).count();
            ts.tv_sec = static_cast<std::time_t>(ns / 1'000'000'000LL);
            ts.tv_nsec = static_cast<long>(ns % 1'000'000'000LL);
#endif
        }

        inline void localtime_safe(std::time_t raw, std::tm& out) noexcept {
#if defined(_WIN32)
            localtime_s(&out, &raw);
#else
            localtime_r(&raw, &out);
#endif
        }
    }

    // ==================== LogRecord ====================

    std::string& LogRecord::tls_date() {
        static thread_local std::string s_date;
        return s_date;
    }

    std::string& LogRecord::tls_composed() {
        static thread_local std::string s_composed;
        return s_composed;
    }

    void LogRecord::build_on_producer(const std::timespec& start_ts) noexcept {
        if (cfg.disable_extra_information) {
            return;
        }
        if (cfg.gen_thread_id) {
            thread_id = static_cast<std::uint64_t>(
                std::hash<std::thread::id>{}(std::this_thread::get_id())
            );
        }
        if (cfg.gen_time) {
            std::timespec now {};
            monotonic_now(now);
            timestamp_ms =
                static_cast<double>(now.tv_sec - start_ts.tv_sec) * 1000.0 +
                static_cast<double>(now.tv_nsec - start_ts.tv_nsec) / 1'000'000.0;
        }
    }

    void LogRecord::build_on_consumer() noexcept {
        if (cfg.disable_extra_information || !cfg.gen_date) {
            return;
        }

        static thread_local std::time_t last_sec = 0;
        std::time_t raw_time = 0;
#if defined(__linux__) && defined(CLOCK_REALTIME_COARSE)
        timespec ts {};
        clock_gettime(CLOCK_REALTIME_COARSE, &ts);
        raw_time = ts.tv_sec;
#else
        std::time(&raw_time);
#endif
        if (raw_time != last_sec) {
            std::tm tm_info {};
            localtime_safe(raw_time, tm_info);
            auto& d = tls_date();
            d.resize(log_date_str_reserve);
            const int n = std::snprintf(
                d.data(),
                d.size(),
                "%04d-%02d-%02d %02d:%02d:%02d",
                tm_info.tm_year + 1900,
                tm_info.tm_mon + 1,
                tm_info.tm_mday,
                tm_info.tm_hour,
                tm_info.tm_min,
                tm_info.tm_sec
            );
            d.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
            last_sec = raw_time;
        }
    }

    std::string_view LogRecord::gen_composed() {
        auto& out = tls_composed();
        if (composed_ready) {
            return out;
        }

        out.clear();
        if (out.capacity() < log_compose_str_reserve) {
            out.reserve(log_compose_str_reserve);
        }

        if (cfg.disable_extra_information) {
            out.append(body);
            out.append(cfg.separator);
            composed_ready = true;
            return out;
        }

        if (cfg.gen_date) {
            out.push_back('[');
            out.append(tls_date());
            out.push_back(']');
        }
        if (cfg.out_level && cfg.level_cast != nullptr) {
            out.push_back('[');
            out.append(cfg.level_cast(level));
            out.push_back(']');
        }
        if (cfg.out_header && !header.empty()) {
            out.push_back('[');
            out.append(header);
            out.push_back(']');
        }
        if (cfg.gen_time) {
            out.push_back('[');
            char buf[32];
            auto res = std::to_chars(buf, buf + sizeof(buf), timestamp_ms, std::chars_format::fixed, 2);
            out.append(buf, static_cast<std::size_t>(res.ptr - buf));
            out.append("ms]");
        }
        if (cfg.gen_thread_id) {
            out.append("[TID");
            char buf[32];
            auto res = std::to_chars(buf, buf + sizeof(buf), thread_id);
            out.append(buf, static_cast<std::size_t>(res.ptr - buf));
            out.push_back(']');
        }

        out.push_back(':');
        out.append(body);
        out.append(cfg.separator);
        composed_ready = true;
        return out;
    }

    // ==================== Built-in Targets ====================

    std::mutex ConsoleTarget::s_console_mutex;

    void ConsoleTarget::write(LogRecord& record) {
        const std::string_view text = record.gen_composed();
        std::lock_guard<std::mutex> lock(s_console_mutex);
        std::fwrite(text.data(), 1, text.size(), stream);
    }

    void ConsoleTarget::flush() {
        std::lock_guard<std::mutex> lock(s_console_mutex);
        std::fflush(stream);
    }

    FileTarget::FileTarget(std::string_view path, bool append, Reporter rep)
        : m_reporter(rep) {
        open(path, append, rep);
    }

    FileTarget::~FileTarget() {
        close();
    }

    bool FileTarget::open(std::string_view path, bool append, Reporter rep) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_reporter = rep;
        if (m_file != nullptr) {
            std::fclose(m_file);
            m_file = nullptr;
        }
        m_path.assign(path);
        m_file = std::fopen(m_path.c_str(), append ? "ab" : "wb");
        if (m_file == nullptr) {
            const int err_no = errno;
            rep.report(
                ErrorLog::FileOpenFailed,
                "Failed to open log file '{}': {}",
                m_path,
                internal::errno_to_string(err_no)
            );
            return false;
        }
        return true;
    }

    void FileTarget::write(LogRecord& record) {
        const std::string_view text = record.gen_composed();
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file == nullptr) {
            return;
        }
        const std::size_t written = std::fwrite(text.data(), 1, text.size(), m_file);
        if (written != text.size()) {
            const int err_no = errno;
            m_reporter.report(
                ErrorLog::FileWriteFailed,
                "Failed to write log file '{}': {}",
                m_path,
                internal::errno_to_string(err_no)
            );
        }
    }

    void FileTarget::flush() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file != nullptr) {
            std::fflush(m_file);
        }
    }

    void FileTarget::close() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file != nullptr) {
            std::fflush(m_file);
            std::fclose(m_file);
            m_file = nullptr;
        }
    }

    // ==================== LogSystem ====================

    LogSystem::LogSystem(const LogSystemConfig& cfg)
        : config(cfg)
        , msg_buf()
        , msg_str_buf()
        , msg_str_alloc(&msg_str_buf)
        , mods_locked(cfg.lock_mods_on_init)
        , targets_snapshot(std::make_shared<const TargetSnapshot>())
        , filters_snapshot(std::make_shared<const FilterSnapshot>())
        , record_pool(cfg.fetch_message_count_max * 2, &msg_buf) {
        monotonic_now(start_ts);
        back_pressure_threshold =
            static_cast<std::uint64_t>(cfg.back_pressure_multiply) *
            cfg.fetch_message_count_max *
            cfg.consumer_count;
        setup_consumer_threads();
    }

    LogSystem::~LogSystem() {
        {
            std::lock_guard<std::mutex> lock(msg_lock);
            running.store(false, std::memory_order_release);
        }
        cv.notify_all();
        // 先等待所有消费者线程退出，再排空剩余消息并销毁 targets / pmr 池
        consumers.clear();
        flush();
    }

    void LogSystem::setup_consumer_threads() {
        consumers.reserve(config.consumer_count);
        for (std::uint32_t i = 0; i < config.consumer_count; ++i) {
            consumers.emplace_back(&LogSystem::consumer_func, this);
        }
    }

    void LogSystem::rebuild_target_snapshot_locked() {
        targets_snapshot = std::make_shared<const TargetSnapshot>(targets);
    }

    void LogSystem::rebuild_filter_snapshot_locked() {
        filters_snapshot = std::make_shared<const FilterSnapshot>(filters);
    }

    void LogSystem::lock_mods() {
        std::lock_guard<std::mutex> lock(mod_lock);
        if (mods_locked.load(std::memory_order_relaxed)) {
            return;
        }
        fast_targets.rebuild(targets);
        fast_filters.rebuild(filters);
        mods_locked.store(true, std::memory_order_release);
    }

    void LogSystem::unlock_mods() {
        std::lock_guard<std::mutex> lock(mod_lock);
        if (!mods_locked.load(std::memory_order_relaxed)) {
            return;
        }
        // 先构造最新的不可变快照，确保解锁后读者立即可用
        rebuild_target_snapshot_locked();
        rebuild_filter_snapshot_locked();
        mods_locked.store(false, std::memory_order_seq_cst);
        // 等待所有在途的快路径读者退出当前批次
        while (active_fast_readers.load(std::memory_order_acquire) != 0) {
            std::this_thread::yield();
        }
    }

    bool LogSystem::clear_targets(Reporter rep) {
        std::lock_guard<std::mutex> lock(mod_lock);
        if (mods_locked.load(std::memory_order_relaxed)) {
            rep.report(ErrorLog::ModLocked, "Cannot clear targets while mods are locked");
            return false;
        }
        target_index.clear();
        targets.clear();
        rebuild_target_snapshot_locked();
        return true;
    }

    bool LogSystem::clear_filters(Reporter rep) {
        std::lock_guard<std::mutex> lock(mod_lock);
        if (mods_locked.load(std::memory_order_relaxed)) {
            rep.report(ErrorLog::ModLocked, "Cannot clear filters while mods are locked");
            return false;
        }
        filter_index.clear();
        filters.clear();
        has_filters.store(false, std::memory_order_release);
        rebuild_filter_snapshot_locked();
        return true;
    }

    bool LogSystem::clear_mods(Reporter rep) {
        std::lock_guard<std::mutex> lock(mod_lock);
        if (mods_locked.load(std::memory_order_relaxed)) {
            rep.report(ErrorLog::ModLocked, "Cannot clear mods while mods are locked");
            return false;
        }
        target_index.clear();
        targets.clear();
        filter_index.clear();
        filters.clear();
        has_filters.store(false, std::memory_order_release);
        rebuild_target_snapshot_locked();
        rebuild_filter_snapshot_locked();
        return true;
    }

    LogStats LogSystem::stats() const noexcept {
        return LogStats {
            .cv_waits = stat_cv_waits.load(std::memory_order_relaxed),
            .cv_notifies = stat_cv_notifies.load(std::memory_order_relaxed),
            .empty_wakeups = stat_empty_wakeups.load(std::memory_order_relaxed),
            .dropped_messages = stat_dropped.load(std::memory_order_relaxed),
            .pushed_messages = stat_pushed.load(std::memory_order_relaxed),
            .processed_messages = stat_processed.load(std::memory_order_relaxed)
        };
    }

    void LogSystem::reset_stats() noexcept {
        stat_cv_waits.store(0, std::memory_order_relaxed);
        stat_cv_notifies.store(0, std::memory_order_relaxed);
        stat_empty_wakeups.store(0, std::memory_order_relaxed);
        stat_dropped.store(0, std::memory_order_relaxed);
        stat_pushed.store(0, std::memory_order_relaxed);
        stat_processed.store(0, std::memory_order_relaxed);
    }

    std::string_view LogSystem::register_header(std::string_view val) {
        if (val.empty()) {
            return {};
        }
        std::lock_guard<std::mutex> lock(header_lock);
        auto it = header_pool.find(val);
        if (it != header_pool.end()) {
            return *it;
        }
        return *header_pool.emplace(val).first;
    }

    bool LogSystem::run_pre_filters(int level, std::string_view body, const LogMsgConfig& cfg) {
        if (!has_filters.load(std::memory_order_acquire)) {
            return true;
        }

        {
            internal::FastReaderGuard guard(active_fast_readers);
            if (mods_locked.load(std::memory_order_acquire)) [[likely]] {
                bool keep = true;
                fast_filters.for_each([&](LogFilter* f) {
                    if (keep && f->is_enabled()) {
                        keep = f->pre_filter(level, body, cfg);
                    }
                });
                return keep;
            }
        }

        std::shared_ptr<const FilterSnapshot> snap;
        {
            std::lock_guard<std::mutex> lock(mod_lock);
            snap = filters_snapshot;
        }
        for (const auto& f : *snap) {
            if (f->is_enabled() && !f->pre_filter(level, body, cfg)) {
                return false;
            }
        }
        return true;
    }

    void LogSystem::consumer_func() {
        std::vector<std::size_t> batch_indices;
        batch_indices.reserve(config.fetch_message_count_max);

        while (true) {
            {
                std::unique_lock<std::mutex> lock(msg_lock);
                if (pending_indices.empty() && running.load(std::memory_order_acquire)) {
                    ++waiting_consumers;
                    stat_cv_waits.fetch_add(1, std::memory_order_relaxed);
                    bool entered_wait = false;
                    cv.wait(lock, [this, &entered_wait]() {
                        const bool ready = !pending_indices.empty() || !running.load(std::memory_order_acquire);
                        if (!ready && entered_wait) {
                            stat_empty_wakeups.fetch_add(1, std::memory_order_relaxed);
                            if (pending_wakeups > 0) {
                                --pending_wakeups;
                            }
                        }
                        entered_wait = true;
                        return ready;
                    });
                    --waiting_consumers;
                    if (pending_wakeups > 0) {
                        --pending_wakeups;
                    }
                }

                if (!running.load(std::memory_order_acquire) && pending_indices.empty()) {
                    return;
                }

                const std::size_t fetch_size = std::min<std::size_t>(
                    config.fetch_message_count_max,
                    pending_indices.size()
                );
                for (std::size_t i = 0; i < fetch_size; ++i) {
                    batch_indices.push_back(pending_indices.front());
                    pending_indices.pop_front();
                }
                message_size.fetch_sub(fetch_size, std::memory_order_relaxed);
                ++in_flight_consumers;

                if (config.consumer_count > 1 && !pending_indices.empty()) {
                    const std::uint32_t active = config.consumer_count - waiting_consumers;
                    const std::uint64_t capacity =
                        static_cast<std::uint64_t>(active + pending_wakeups) *
                        config.fetch_message_count_max;
                    if (waiting_consumers > pending_wakeups && pending_indices.size() > capacity) {
                        ++pending_wakeups;
                        stat_cv_notifies.fetch_add(1, std::memory_order_relaxed);
                        cv.notify_one();
                    }
                }
            }

            write_record_indices(std::span(batch_indices), true);
            stat_processed.fetch_add(batch_indices.size(), std::memory_order_relaxed);
            // 锁外归还 pmr::string 缓冲，避免把 msg_str_buf 释放锁拖进 msg_lock
            for (std::size_t idx : batch_indices) {
                record_pool[idx].body = std::pmr::string(msg_str_alloc);
            }

            {
                std::lock_guard<std::mutex> lock(msg_lock);
                for (std::size_t idx : batch_indices) {
                    record_pool.release(idx);
                }
                --in_flight_consumers;
                if (in_flight_consumers == 0 && pending_indices.empty()) {
                    flush_cv.notify_all();
                }
            }
            batch_indices.clear();
        }
    }

    std::size_t LogSystem::fetch_indices(std::vector<std::size_t>& batch_indices) {
        batch_indices.clear();
        if (batch_indices.capacity() < config.fetch_message_count_max) {
            batch_indices.reserve(config.fetch_message_count_max);
        }
        std::lock_guard<std::mutex> lock(msg_lock);
        const std::size_t cur_size = pending_indices.size();
        if (cur_size == 0) {
            return 0;
        }
        const std::size_t fetch_size = std::min<std::size_t>(
            config.fetch_message_count_max,
            cur_size
        );
        for (std::size_t i = 0; i < fetch_size; ++i) {
            batch_indices.push_back(pending_indices.front());
            pending_indices.pop_front();
        }
        message_size.fetch_sub(fetch_size, std::memory_order_relaxed);
        return fetch_size;
    }

    void LogSystem::write_record_indices(std::span<const std::size_t> indices, bool autoflush) {
        if (indices.empty()) {
            return;
        }

        // ===== 1. 快路径：mods 处于 locked 状态（零锁、零 shared_ptr 拷贝） =====
        {
            internal::FastReaderGuard guard(active_fast_readers);
            if (mods_locked.load(std::memory_order_acquire)) [[likely]] {
                if (has_filters.load(std::memory_order_acquire)) {
                    for (std::size_t idx : indices) {
                        auto& rec = record_pool[idx];
                        if (!rec.accepted) {
                            continue;
                        }
                        fast_filters.for_each([&](LogFilter* f) {
                            if (rec.accepted && f->is_enabled()) {
                                rec.accepted = f->filter(rec);
                            }
                        });
                    }
                }

                for (std::size_t idx : indices) {
                    auto& rec = record_pool[idx];
                    if (!rec.accepted) {
                        continue;
                    }
                    rec.build_on_consumer();
                    fast_targets.for_each([&](LogTarget* t) {
                        if (t->is_enabled()) {
                            t->write(rec);
                        }
                    });
                }

                if (autoflush) {
                    fast_targets.for_each([](LogTarget* t) {
                        if (t->is_enabled()) {
                            t->flush();
                        }
                    });
                }
                return;
            }
        }

        // ===== 2. 解锁路径：每批仅拷贝 1 个不可变快照 shared_ptr =====
        std::shared_ptr<const FilterSnapshot> fsnap;
        std::shared_ptr<const TargetSnapshot> tsnap;
        {
            std::lock_guard<std::mutex> lock(mod_lock);
            if (has_filters.load(std::memory_order_relaxed)) {
                fsnap = filters_snapshot;
            }
            tsnap = targets_snapshot;
        }

        if (fsnap && !fsnap->empty()) {
            for (std::size_t idx : indices) {
                auto& rec = record_pool[idx];
                if (!rec.accepted) {
                    continue;
                }
                for (const auto& f : *fsnap) {
                    if (f->is_enabled()) {
                        rec.accepted = f->filter(rec);
                        if (!rec.accepted) {
                            break;
                        }
                    }
                }
            }
        }

        for (std::size_t idx : indices) {
            auto& rec = record_pool[idx];
            if (!rec.accepted) {
                continue;
            }
            rec.build_on_consumer();
            for (const auto& t : *tsnap) {
                if (t->is_enabled()) {
                    t->write(rec);
                }
            }
        }

        if (autoflush) {
            for (const auto& t : *tsnap) {
                if (t->is_enabled()) {
                    t->flush();
                }
            }
        }
    }

    void LogSystem::release_record_indices(std::span<const std::size_t> indices) {
        for (std::size_t idx : indices) {
            record_pool[idx].body = std::pmr::string(msg_str_alloc);
        }
        std::lock_guard<std::mutex> lock(msg_lock);
        for (std::size_t idx : indices) {
            record_pool.release(idx);
        }
    }

    void LogSystem::write_messages(std::span<LogRecord> records, bool autoflush) {
        if (records.empty()) {
            return;
        }

        // ===== 1. 快路径：mods 处于 locked 状态（零锁、零 shared_ptr 拷贝） =====
        {
            internal::FastReaderGuard guard(active_fast_readers);
            if (mods_locked.load(std::memory_order_acquire)) [[likely]] {
                if (has_filters.load(std::memory_order_acquire)) {
                    for (auto& rec : records) {
                        if (!rec.accepted) {
                            continue;
                        }
                        fast_filters.for_each([&](LogFilter* f) {
                            if (rec.accepted && f->is_enabled()) {
                                rec.accepted = f->filter(rec);
                            }
                        });
                    }
                }

                for (auto& rec : records) {
                    if (!rec.accepted) {
                        continue;
                    }
                    rec.build_on_consumer();
                    fast_targets.for_each([&](LogTarget* t) {
                        if (t->is_enabled()) {
                            t->write(rec);
                        }
                    });
                }

                if (autoflush) {
                    fast_targets.for_each([](LogTarget* t) {
                        if (t->is_enabled()) {
                            t->flush();
                        }
                    });
                }
                return;
            }
        }

        // ===== 2. 解锁路径：每批仅拷贝 1 个不可变快照 shared_ptr =====
        std::shared_ptr<const FilterSnapshot> fsnap;
        std::shared_ptr<const TargetSnapshot> tsnap;
        {
            std::lock_guard<std::mutex> lock(mod_lock);
            if (has_filters.load(std::memory_order_relaxed)) {
                fsnap = filters_snapshot;
            }
            tsnap = targets_snapshot;
        }

        if (fsnap && !fsnap->empty()) {
            for (auto& rec : records) {
                if (!rec.accepted) {
                    continue;
                }
                for (const auto& f : *fsnap) {
                    if (f->is_enabled()) {
                        rec.accepted = f->filter(rec);
                        if (!rec.accepted) {
                            break;
                        }
                    }
                }
            }
        }

        for (auto& rec : records) {
            if (!rec.accepted) {
                continue;
            }
            rec.build_on_consumer();
            for (const auto& t : *tsnap) {
                if (t->is_enabled()) {
                    t->write(rec);
                }
            }
        }

        if (autoflush) {
            for (const auto& t : *tsnap) {
                if (t->is_enabled()) {
                    t->flush();
                }
            }
        }
    }

    void LogSystem::flush_targets() {
        {
            internal::FastReaderGuard guard(active_fast_readers);
            if (mods_locked.load(std::memory_order_acquire)) [[likely]] {
                fast_targets.for_each([](LogTarget* t) {
                    if (t->is_enabled()) {
                        t->flush();
                    }
                });
                return;
            }
        }

        std::shared_ptr<const TargetSnapshot> tsnap;
        {
            std::lock_guard<std::mutex> lock(mod_lock);
            tsnap = targets_snapshot;
        }
        for (const auto& t : *tsnap) {
            if (t->is_enabled()) {
                t->flush();
            }
        }
    }

    void LogSystem::flush() {
        std::vector<std::size_t> batch_indices;
        while (true) {
            const std::size_t count = fetch_indices(batch_indices);
            if (count == 0) {
                break;
            }
            write_record_indices(std::span(batch_indices).subspan(0, count), false);
            stat_processed.fetch_add(count, std::memory_order_relaxed);
            release_record_indices(std::span(batch_indices).subspan(0, count));
        }

        if (config.consumer_count > 0) {
            std::unique_lock<std::mutex> lock(msg_lock);
            flush_cv.wait(lock, [this]() {
                return in_flight_consumers == 0 && pending_indices.empty();
            });
        }

        flush_targets();
    }

    bool LogSystem::push_message_pmr(
        int level,
        std::string_view header,
        std::pmr::string&& body,
        const LogMsgConfig& cfg
    ) {
        if (!run_pre_filters(level, body, cfg)) {
            return false;
        }

        stat_pushed.fetch_add(1, std::memory_order_relaxed);

        if (config.consumer_count > 0) {
            // 锁外采集时间戳与线程 ID，缩短 msg_lock 持有时间
            double ts_ms = 0.0;
            std::uint64_t tid = 0;
            if (!cfg.disable_extra_information) {
                if (cfg.gen_thread_id) {
                    tid = static_cast<std::uint64_t>(
                        std::hash<std::thread::id>{}(std::this_thread::get_id())
                    );
                }
                if (cfg.gen_time) {
                    std::timespec now {};
                    monotonic_now(now);
                    ts_ms =
                        static_cast<double>(now.tv_sec - start_ts.tv_sec) * 1000.0 +
                        static_cast<double>(now.tv_nsec - start_ts.tv_nsec) / 1'000'000.0;
                }
            }

            std::size_t msg_sz = 0;
            bool need_notify = false;
            {
                std::lock_guard<std::mutex> lock(msg_lock);
                auto [slot_idx, rec] = record_pool.acquire(header, level, std::move(body), cfg);
                rec.timestamp_ms = ts_ms;
                rec.thread_id = tid;
                pending_indices.push_back(slot_idx);
                msg_sz = message_size.fetch_add(1, std::memory_order_relaxed) + 1;

                if (msg_sz > config.maximum_message_count) [[unlikely]] {
                    const std::size_t drop_count = config.maximum_message_count / 2;
                    for (std::size_t i = 0; i < drop_count && !pending_indices.empty(); ++i) {
                        const std::size_t dropped_idx = pending_indices.front();
                        pending_indices.pop_front();
                        record_pool[dropped_idx].body = std::pmr::string(msg_str_alloc);
                        record_pool.release(dropped_idx);
                    }
                    stat_dropped.fetch_add(drop_count, std::memory_order_relaxed);
                    msg_sz = pending_indices.size();
                    message_size.store(msg_sz, std::memory_order_relaxed);
                }

                if (waiting_consumers > pending_wakeups) {
                    const std::uint32_t active = config.consumer_count - waiting_consumers;
                    const std::uint32_t working_or_waking = active + pending_wakeups;
                    if (working_or_waking == 0 ||
                        msg_sz > static_cast<std::uint64_t>(working_or_waking) * config.fetch_message_count_max) {
                        ++pending_wakeups;
                        need_notify = true;
                    }
                }
            }

            if (need_notify) {
                stat_cv_notifies.fetch_add(1, std::memory_order_relaxed);
                cv.notify_one();
            }

            if (config.enable_back_pressure && msg_sz >= back_pressure_threshold) {
                std::vector<std::size_t> batch_indices;
                const std::size_t count = fetch_indices(batch_indices);
                if (count > 0) {
                    write_record_indices(std::span(batch_indices).subspan(0, count), true);
                    stat_processed.fetch_add(count, std::memory_order_relaxed);
                    release_record_indices(std::span(batch_indices).subspan(0, count));
                }
            }
        } else {
            LogRecord rec(header, level, std::move(body), cfg);
            rec.build_on_producer(start_ts);
            write_messages(std::span(&rec, 1), false);
            stat_processed.fetch_add(1, std::memory_order_relaxed);
        }

        return true;
    }

}
