#include <alib0/data/json.h>
#include <alib0/internal/data_stream.h>

#include <rapidjson/error/en.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/reader.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace alib0::data {

    namespace {

        using internal::BufferedDumpSink;
        using internal::ByteStreamReader;

        /// 适配 RapidJSON InputStream 概念：严格 1 字节前向无回溯，零整文件拷贝
        class RapidJsonPageStream {
        public:
            using Ch = char;

            explicit RapidJsonPageStream(ByteStreamReader& reader) noexcept
                : m_reader(reader) {}

            [[nodiscard]] inline Ch Peek() const noexcept {
                return m_reader.peek();
            }

            inline Ch Take() {
                if (m_reader.eof()) {
                    return '\0';
                }
                ++m_tell;
                return m_reader.get();
            }

            [[nodiscard]] inline std::size_t Tell() const noexcept {
                return m_tell;
            }

            // InputStream 只读桩（RapidJSON 概念要求存在但不会被 Reader 调用）
            Ch* PutBegin() { return nullptr; }
            void Put(Ch) {}
            void Flush() {}
            std::size_t PutEnd(Ch*) { return 0; }

        private:
            ByteStreamReader& m_reader;
            std::size_t m_tell = 0;
        };

        /// 适配 RapidJSON OutputStream 概念：流式写入 BufferedDumpSink（支持 pmr::string 与 IOContext）
        class RapidJsonSinkStream {
        public:
            using Ch = char;

            explicit RapidJsonSinkStream(BufferedDumpSink& sink) noexcept
                : m_sink(sink) {}

            inline void Put(Ch c) { m_sink.push(c); }
            inline void Flush() { (void)m_sink.flush(); }

        private:
            BufferedDumpSink& m_sink;
        };

        inline void PutUnsafe(RapidJsonSinkStream& s, char c) {
            s.Put(c);
        }

        /// RapidJSON SAX Handler -> 直接构建 alib0::Data 树（无中间 DOM）
        class DataSaxHandler : public rapidjson::BaseReaderHandler<rapidjson::UTF8<>, DataSaxHandler> {
        public:
            explicit DataSaxHandler(Data& root) : m_root(root) {
                m_root.set_null();
                m_stack.reserve(32);
            }

            bool Null() {
                current_slot()->set_null();
                return true;
            }

            bool Bool(bool b) {
                *current_slot() = b;
                return true;
            }

            bool Int(int i) {
                *current_slot() = static_cast<std::int64_t>(i);
                return true;
            }

            bool Uint(unsigned u) {
                *current_slot() = static_cast<std::int64_t>(u);
                return true;
            }

            bool Int64(std::int64_t i) {
                *current_slot() = i;
                return true;
            }

            bool Uint64(std::uint64_t u) {
                *current_slot() = static_cast<std::int64_t>(u);
                return true;
            }

            bool Double(double d) {
                *current_slot() = d;
                return true;
            }

            bool String(const char* str, rapidjson::SizeType len, bool /*copy*/) {
                *current_slot() = std::string_view(str, len);
                return true;
            }

            bool StartObject() {
                Data* slot = current_slot();
                slot->set_object();
                m_stack.push_back(Frame{slot, true});
                return true;
            }

            bool Key(const char* str, rapidjson::SizeType len, bool /*copy*/) {
                m_pending_key.assign(str, len);
                return true;
            }

            bool EndObject(rapidjson::SizeType /*memberCount*/) {
                if (!m_stack.empty()) {
                    m_stack.pop_back();
                }
                return true;
            }

            bool StartArray() {
                Data* slot = current_slot();
                slot->set_array();
                m_stack.push_back(Frame{slot, false});
                return true;
            }

            bool EndArray(rapidjson::SizeType /*elementCount*/) {
                if (!m_stack.empty()) {
                    m_stack.pop_back();
                }
                return true;
            }

        private:
            struct Frame {
                Data* node;
                bool is_object;
            };

            Data* current_slot() {
                if (m_stack.empty()) {
                    return &m_root;
                }
                Frame& top = m_stack.back();
                if (top.is_object) {
                    return top.node->try_object()->ensure_node(m_pending_key);
                }
                return &top.node->try_array()->emplace_back();
            }

            Data& m_root;
            std::vector<Frame> m_stack;
            std::string m_pending_key;
        };

        template<unsigned Flags>
        bool run_rapidjson_parse(ByteStreamReader& reader, Data& root, Reporter& rep) {
            RapidJsonPageStream stream(reader);
            DataSaxHandler handler(root);
            rapidjson::Reader rj;
            const rapidjson::ParseResult pr = rj.Parse<Flags>(stream, handler);
            if (pr.IsError()) {
                rep.report(
                    ErrorData::ParseError,
                    "RapidJSON parse error at offset {} ({}:{}): {}",
                    pr.Offset(),
                    reader.line(),
                    reader.col(),
                    rapidjson::GetParseError_En(pr.Code())
                );
                return false;
            }
            return true;
        }

        bool dispatch_rapidjson_parse(
            ByteStreamReader& reader,
            Data& root,
            const JSONConfig& cfg,
            Reporter& rep
        ) {
            constexpr unsigned kBase = rapidjson::kParseDefaultFlags;
            // 常见组合静态分派（RapidJSON flags 为模板非类型参数）
            if (cfg.iterative) {
                if (!cfg.allow_comments && !cfg.allow_trailing_commas && !cfg.full_precision && !cfg.allow_nan_inf) {
                    return run_rapidjson_parse<kBase | rapidjson::kParseIterativeFlag>(reader, root, rep);
                }
                if (cfg.allow_comments && cfg.allow_trailing_commas && !cfg.full_precision && !cfg.allow_nan_inf) {
                    return run_rapidjson_parse<
                        kBase | rapidjson::kParseIterativeFlag |
                        rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag
                    >(reader, root, rep);
                }
                if (cfg.allow_comments && !cfg.allow_trailing_commas && !cfg.full_precision && !cfg.allow_nan_inf) {
                    return run_rapidjson_parse<
                        kBase | rapidjson::kParseIterativeFlag | rapidjson::kParseCommentsFlag
                    >(reader, root, rep);
                }
                if (!cfg.allow_comments && cfg.allow_trailing_commas && !cfg.full_precision && !cfg.allow_nan_inf) {
                    return run_rapidjson_parse<
                        kBase | rapidjson::kParseIterativeFlag | rapidjson::kParseTrailingCommasFlag
                    >(reader, root, rep);
                }
                return run_rapidjson_parse<
                    kBase | rapidjson::kParseIterativeFlag |
                    rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag |
                    rapidjson::kParseFullPrecisionFlag | rapidjson::kParseNanAndInfFlag
                >(reader, root, rep);
            } else {
                if (!cfg.allow_comments && !cfg.allow_trailing_commas) {
                    return run_rapidjson_parse<kBase>(reader, root, rep);
                }
                return run_rapidjson_parse<
                    kBase | rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag
                >(reader, root, rep);
            }
        }

        // ==================== RapidJSON Writer / PrettyWriter Dump ====================

        template<class WriterT>
        void dump_with_writer(WriterT& writer, const Data& root, const JSONConfig& cfg, Reporter& rep) {
            enum class Action : std::uint8_t {
                VisitNode,
                EmitKey,
                EndArray,
                EndObject
            };
            struct Frame {
                Action action;
                const Data* node = nullptr;
                std::string_view key {};
            };

            static thread_local std::vector<Frame> stack;
            stack.clear();
            if (stack.capacity() < 64) {
                stack.reserve(64);
            }
            stack.push_back(Frame{Action::VisitNode, &root, {}});

            while (!stack.empty()) {
                const Frame f = stack.back();
                stack.pop_back();

                if (f.action == Action::EndArray) {
                    writer.EndArray();
                    continue;
                }
                if (f.action == Action::EndObject) {
                    writer.EndObject();
                    continue;
                }
                if (f.action == Action::EmitKey) {
                    writer.Key(f.key.data(), static_cast<rapidjson::SizeType>(f.key.size()));
                    continue;
                }

                const Data& node = *f.node;
                switch (node.kind()) {
                case DataKind::Null:
                    writer.Null();
                    break;
                case DataKind::Value: {
                    const auto& v = *node.try_value();
                    switch (v.kind()) {
                    case ValueKind::String: {
                        const auto sv = v.as_string_view();
                        writer.String(sv.data(), static_cast<rapidjson::SizeType>(sv.size()));
                        break;
                    }
                    case ValueKind::Int:
                        writer.Int64(v.raw_int());
                        break;
                    case ValueKind::Float: {
                        const double d = v.raw_float();
                        if (std::isnan(d) || std::isinf(d)) {
                            rep.report(ErrorData::DumpError, "Non-finite float encountered in JSON dump; emitted as null");
                            writer.Null();
                        } else if (cfg.float_precision >= 0) {
                            char buf[128];
                            const auto res = std::to_chars(
                                buf,
                                buf + sizeof(buf),
                                d,
                                std::chars_format::fixed,
                                cfg.float_precision
                            );
                            if (res.ec == std::errc{}) {
                                writer.RawValue(buf, static_cast<std::size_t>(res.ptr - buf), rapidjson::kNumberType);
                            } else {
                                writer.Double(d);
                            }
                        } else {
                            writer.Double(d);
                        }
                        break;
                    }
                    case ValueKind::Bool:
                        writer.Bool(v.raw_bool());
                        break;
                    }
                    break;
                }
                case DataKind::Array: {
                    const auto& arr = *node.try_array();
                    writer.StartArray();
                    stack.push_back(Frame{Action::EndArray, nullptr, {}});
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, &arr.values[i], {}});
                    }
                    break;
                }
                case DataKind::Object: {
                    const auto& obj = *node.try_object();
                    writer.StartObject();
                    stack.push_back(Frame{Action::EndObject, nullptr, {}});
                    std::vector<std::pair<std::string_view, const Data*>> entries;
                    entries.reserve(obj.size());
                    for (auto [k, v] : obj) {
                        if (cfg.filter && cfg.filter(k, v) == JSONConfig::FilterOp::Discard) {
                            continue;
                        }
                        entries.emplace_back(std::string_view(k), &v);
                    }
                    if (cfg.sort_object) {
                        std::sort(entries.begin(), entries.end(), [&](const auto& a, const auto& b) {
                            return cfg.sort_object(a.first, b.first);
                        });
                    }
                    for (std::size_t i = entries.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, entries[i].second, {}});
                        stack.push_back(Frame{Action::EmitKey, nullptr, entries[i].first});
                    }
                    break;
                }
                }
            }
        }

        bool run_rapidjson_dump(BufferedDumpSink& sink, const Data& root, const JSONConfig& cfg, Reporter& rep) {
            RapidJsonSinkStream out_stream(sink);
            if (cfg.compact_lines) {
                if (cfg.ensure_ascii) {
                    rapidjson::Writer<RapidJsonSinkStream, rapidjson::UTF8<>, rapidjson::ASCII<>> writer(out_stream);
                    dump_with_writer(writer, root, cfg, rep);
                } else {
                    rapidjson::Writer<RapidJsonSinkStream> writer(out_stream);
                    dump_with_writer(writer, root, cfg, rep);
                }
            } else {
                const unsigned indent_count = cfg.compact_spaces ? 0u : static_cast<unsigned>(cfg.indent);
                if (cfg.ensure_ascii) {
                    rapidjson::PrettyWriter<RapidJsonSinkStream, rapidjson::UTF8<>, rapidjson::ASCII<>> writer(out_stream);
                    writer.SetIndent(cfg.indent_char, indent_count);
                    if (cfg.compact_spaces) writer.SetFormatOptions(rapidjson::kFormatSingleLineArray);
                    dump_with_writer(writer, root, cfg, rep);
                } else {
                    rapidjson::PrettyWriter<RapidJsonSinkStream> writer(out_stream);
                    writer.SetIndent(cfg.indent_char, indent_count);
                    if (cfg.compact_spaces) writer.SetFormatOptions(rapidjson::kFormatSingleLineArray);
                    dump_with_writer(writer, root, cfg, rep);
                }
            }
            return sink.flush();
        }

    } // namespace

    bool JSON::parse(std::string_view text, Data& root, Reporter rep) const {
        ByteStreamReader reader(text);
        return dispatch_rapidjson_parse(reader, root, cfg, rep);
    }

    bool JSON::parse(IOContext& ctx, Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "JSON::parse called with closed IOContext");
            return false;
        }
        ByteStreamReader reader(ctx, cfg.page_size, root.get_allocator(), rep);
        return dispatch_rapidjson_parse(reader, root, cfg, rep);
    }

    bool JSON::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        BufferedDumpSink sink(out);
        return run_rapidjson_dump(sink, root, cfg, rep);
    }

    bool JSON::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        if (!ctx.is_open()) {
            rep.report(ErrorIO::NotOpen, "JSON::dump called with closed IOContext");
            return false;
        }
        BufferedDumpSink sink(ctx, rep);
        return run_rapidjson_dump(sink, root, cfg, rep);
    }

}
