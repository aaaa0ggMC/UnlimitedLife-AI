#include <alib0/data/flat.h>
#include <alib0/internal/data_stream.h>

#include <algorithm>
#include <charconv>
#include <string>
#include <vector>

namespace alib0::data {

    namespace {

        using internal::BufferedDumpSink;
        using internal::ByteStreamReader;

        inline bool is_flat_ws(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        inline std::string_view trim_sv(std::string_view sv) noexcept {
            while (!sv.empty() && is_flat_ws(sv.front())) sv.remove_prefix(1);
            while (!sv.empty() && is_flat_ws(sv.back())) sv.remove_suffix(1);
            return sv;
        }

        inline bool needs_flat_quote(std::string_view sv, const FlatConfig& cfg) noexcept {
            if (sv.empty()) {
                return true;
            }
            if (sv == cfg.null_text || sv == "true" || sv == "false") {
                return true;
            }
            if (internal::parse_i64_exact(sv).has_value() || internal::parse_f64_exact(sv).has_value()) {
                return true;
            }
            for (char c : sv) {
                if (c == cfg.item_sep || c == cfg.key_value_sep || c == '"' || c == '\\' || is_flat_ws(c)) {
                    return true;
                }
            }
            return false;
        }

        inline void write_flat_quoted(BufferedDumpSink& sink, std::string_view sv) {
            sink.push('"');
            for (char c : sv) {
                switch (c) {
                case '"':  sink.append("\\\""); break;
                case '\\': sink.append("\\\\"); break;
                case '\n': sink.append("\\n");  break;
                case '\r': sink.append("\\r");  break;
                case '\t': sink.append("\\t");  break;
                default:   sink.push(c);        break;
                }
            }
            sink.push('"');
        }

        void dump_flat_iterative(
            BufferedDumpSink& sink,
            const Data& root,
            const FlatConfig& cfg
        ) {
            struct Frame {
                const Data* node;
                std::string prefix;
            };
            std::vector<Frame> stack;
            stack.reserve(32);
            stack.push_back(Frame{&root, {}});
            bool first = true;

            auto emit_kv = [&](std::string_view key, auto&& emit_val) {
                if (!first) {
                    sink.push(cfg.item_sep);
                }
                first = false;
                if (!key.empty()) {
                    sink.append(key);
                    sink.push(cfg.key_value_sep);
                }
                emit_val();
            };

            while (!stack.empty()) {
                Frame f = std::move(stack.back());
                stack.pop_back();
                const Data& node = *f.node;

                switch (node.kind()) {
                case DataKind::Null:
                    emit_kv(f.prefix, [&]() { sink.append(cfg.null_text); });
                    break;
                case DataKind::Value: {
                    const auto& v = *node.try_value();
                    emit_kv(f.prefix, [&]() {
                        if (v.is_string()) {
                            const auto sv = v.as_string_view();
                            if (cfg.always_quote_string || (cfg.quote_when_needed && needs_flat_quote(sv, cfg))) {
                                write_flat_quoted(sink, sv);
                            } else {
                                sink.append(sv);
                            }
                        } else if (v.is_float() && cfg.float_precision >= 0) {
                            char buf[128];
                            const auto res = std::to_chars(
                                buf,
                                buf + sizeof(buf),
                                v.raw_float(),
                                std::chars_format::fixed,
                                cfg.float_precision
                            );
                            if (res.ec == std::errc{}) {
                                sink.append(std::string_view(buf, static_cast<std::size_t>(res.ptr - buf)));
                            } else {
                                sink.append(v.as_string_view());
                            }
                        } else {
                            sink.append(v.as_string_view());
                        }
                    });
                    break;
                }
                case DataKind::Array: {
                    const auto& arr = *node.try_array();
                    if (arr.empty()) {
                        if (!f.prefix.empty()) {
                            emit_kv(f.prefix, [&]() { sink.append(cfg.null_text); });
                        }
                        break;
                    }
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        std::string child_prefix = f.prefix;
                        if (cfg.array_bracket) {
                            child_prefix.push_back(cfg.array_open);
                            child_prefix.append(std::to_string(i));
                            child_prefix.push_back(cfg.array_close);
                        } else {
                            if (!child_prefix.empty()) {
                                child_prefix.push_back(cfg.path_sep);
                            }
                            child_prefix.append(std::to_string(i));
                        }
                        stack.push_back(Frame{&arr.values[i], std::move(child_prefix)});
                    }
                    break;
                }
                case DataKind::Object: {
                    const auto& obj = *node.try_object();
                    if (obj.empty()) {
                        if (!f.prefix.empty()) {
                            emit_kv(f.prefix, [&]() { sink.append(cfg.null_text); });
                        }
                        break;
                    }
                    std::vector<std::pair<std::string_view, const Data*>> entries;
                    entries.reserve(obj.size());
                    for (auto [k, v] : obj) {
                        entries.emplace_back(std::string_view(k), &v);
                    }
                    if (cfg.sort_keys) {
                        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                            return a.first < b.first;
                        });
                    }
                    for (std::size_t i = entries.size(); i-- > 0;) {
                        std::string child_prefix = f.prefix;
                        if (!child_prefix.empty()) {
                            child_prefix.push_back(cfg.path_sep);
                        }
                        child_prefix.append(entries[i].first);
                        stack.push_back(Frame{entries[i].second, std::move(child_prefix)});
                    }
                    break;
                }
                }
            }
        }

        // 按展平路径（a.b[0].c）定位并创建目标节点
        Data* resolve_flat_path(Data& root, std::string_view path, const FlatConfig& cfg, Reporter& rep) {
            Data* cur = &root;
            std::size_t i = 0;
            while (i < path.size()) {
                if (path[i] == cfg.path_sep) {
                    ++i;
                    continue;
                }
                if (cfg.array_bracket && path[i] == cfg.array_open) {
                    ++i;
                    const std::size_t close = path.find(cfg.array_close, i);
                    if (close == std::string_view::npos) {
                        rep.report(ErrorData::ParseError, "Unclosed array index in flat path '{}'", path);
                        return nullptr;
                    }
                    const auto idx = internal::parse_i64_exact(path.substr(i, close - i));
                    if (!idx.has_value() || *idx < 0) {
                        rep.report(ErrorData::ParseError, "Invalid array index in flat path '{}'", path);
                        return nullptr;
                    }
                    if (!cur->is_array()) {
                        cur->set_array();
                    }
                    auto& arr = *cur->try_array();
                    const std::size_t uidx = static_cast<std::size_t>(*idx);
                    if (uidx >= arr.size()) {
                        (void)arr.ensure(uidx + 1);
                    }
                    cur = &arr.values[uidx];
                    i = close + 1;
                    continue;
                }

                // 读取普通键段直到 path_sep 或 array_open
                std::size_t start = i;
                while (i < path.size() && path[i] != cfg.path_sep &&
                       (!cfg.array_bracket || path[i] != cfg.array_open)) {
                    ++i;
                }
                const std::string_view seg = trim_sv(path.substr(start, i - start));
                if (seg.empty()) {
                    continue;
                }
                if (!cfg.array_bracket) {
                    if (auto idx = internal::parse_i64_exact(seg); idx.has_value() && *idx >= 0) {
                        if (!cur->is_array()) {
                            cur->set_array();
                        }
                        auto& arr = *cur->try_array();
                        const std::size_t uidx = static_cast<std::size_t>(*idx);
                        if (uidx >= arr.size()) {
                            (void)arr.ensure(uidx + 1);
                        }
                        cur = &arr.values[uidx];
                        continue;
                    }
                }
                if (!cur->is_object()) {
                    cur->set_object();
                }
                cur = cur->try_object()->ensure_node(seg);
            }
            return cur;
        }

        bool parse_flat_stream(ByteStreamReader& r, Data& root, const FlatConfig& cfg, Reporter& rep) {
            root.set_null();
            std::string key_buf;
            std::string val_buf;

            while (!r.eof()) {
                while (!r.eof() && (is_flat_ws(r.peek()) || r.peek() == cfg.item_sep)) {
                    (void)r.get();
                }
                if (r.eof()) {
                    break;
                }

                key_buf.clear();
                val_buf.clear();

                // 读取 key 直到 key_value_sep
                while (!r.eof() && r.peek() != cfg.key_value_sep && r.peek() != cfg.item_sep) {
                    key_buf.push_back(r.get());
                }
                if (r.eof() || r.peek() != cfg.key_value_sep) {
                    rep.report(ErrorData::ParseError, "Expected '{}' in flat entry at {}:{}", cfg.key_value_sep, r.line(), r.col());
                    return false;
                }
                (void)r.get(); // consume '='

                while (!r.eof() && is_flat_ws(r.peek())) {
                    (void)r.get();
                }

                bool was_quoted = false;
                if (!r.eof() && r.peek() == '"') {
                    was_quoted = true;
                    (void)r.get(); // consume '"'
                    bool closed = false;
                    while (!r.eof()) {
                        const char c = r.get();
                        if (c == '"') {
                            closed = true;
                            break;
                        }
                        if (c == '\\' && !r.eof()) {
                            const char esc = r.get();
                            switch (esc) {
                            case 'n':  val_buf.push_back('\n'); break;
                            case 'r':  val_buf.push_back('\r'); break;
                            case 't':  val_buf.push_back('\t'); break;
                            case '"':  val_buf.push_back('"');  break;
                            case '\\': val_buf.push_back('\\'); break;
                            default:   val_buf.push_back(esc);  break;
                            }
                        } else {
                            val_buf.push_back(c);
                        }
                    }
                    if (!closed) {
                        rep.report(ErrorData::ParseError, "Unterminated quoted string in flat value");
                        return false;
                    }
                    while (!r.eof() && r.peek() != cfg.item_sep) {
                        (void)r.get();
                    }
                } else {
                    while (!r.eof() && r.peek() != cfg.item_sep) {
                        val_buf.push_back(r.get());
                    }
                }
                if (!r.eof() && r.peek() == cfg.item_sep) {
                    (void)r.get();
                }

                const std::string_view key = trim_sv(key_buf);
                Data* target = resolve_flat_path(root, key, cfg, rep);
                if (target == nullptr) {
                    return false;
                }

                if (was_quoted) {
                    *target = std::string_view(val_buf);
                } else {
                    const std::string_view vsv = trim_sv(val_buf);
                    if (vsv == cfg.null_text) {
                        target->set_null();
                    } else if (vsv == "true") {
                        *target = true;
                    } else if (vsv == "false") {
                        *target = false;
                    } else if (auto i64 = internal::parse_i64_exact(vsv)) {
                        *target = *i64;
                    } else if (auto f64 = internal::parse_f64_exact(vsv)) {
                        *target = *f64;
                    } else {
                        *target = vsv;
                    }
                }
            }
            return true;
        }

    } // namespace

    bool Flat::parse(std::string_view text, Data& root, Reporter rep) const {
        ByteStreamReader reader(text);
        return parse_flat_stream(reader, root, cfg, rep);
    }

    bool Flat::parse(IOContext& ctx, Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "Flat::parse called with closed IOContext");
            return false;
        }
        ByteStreamReader reader(ctx, cfg.page_size, root.get_allocator(), rep);
        return parse_flat_stream(reader, root, cfg, rep);
    }

    bool Flat::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        (void)rep;
        BufferedDumpSink sink(out);
        dump_flat_iterative(sink, root, cfg);
        return sink.flush();
    }

    bool Flat::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "Flat::dump called with closed IOContext");
            return false;
        }
        BufferedDumpSink sink(ctx, rep);
        dump_flat_iterative(sink, root, cfg);
        return sink.flush();
    }

}
