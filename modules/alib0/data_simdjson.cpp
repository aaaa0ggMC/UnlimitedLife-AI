#include <alib0/data/simdjson.h>

#if defined(ALIB0_HAS_SIMDJSON) && ALIB0_HAS_SIMDJSON
#include <simdjson.h>
#endif

#include <string_view>
#include <utility>
#include <vector>

namespace alib0::data {

#if defined(ALIB0_HAS_SIMDJSON) && ALIB0_HAS_SIMDJSON

    namespace {

        /// 100% 迭代式 simdjson::dom::element -> alib0::Data 转换（零递归，防深层嵌套爆栈）
        bool parse_padded_simdjson(simdjson::padded_string_view padded, Data& root, Reporter& rep) {
            thread_local simdjson::dom::parser parser;
            simdjson::dom::element elem;
            if (auto err = parser.parse(padded).get(elem)) {
                rep.report(ErrorData::ParseError, "simdjson parse error: {}", simdjson::error_message(err));
                return false;
            }

            root.set_null();
            static thread_local std::vector<std::pair<simdjson::dom::element, Data*>> stack;
            stack.clear();
            if (stack.capacity() < 64) {
                stack.reserve(64);
            }
            stack.emplace_back(elem, &root);

            while (!stack.empty()) {
                auto [cur, dst] = stack.back();
                stack.pop_back();

                switch (cur.type()) {
                case simdjson::dom::element_type::NULL_VALUE:
                    dst->set_null();
                    break;
                case simdjson::dom::element_type::BOOL:
                    *dst = cur.get_bool().value_unsafe();
                    break;
                case simdjson::dom::element_type::INT64:
                    *dst = cur.get_int64().value_unsafe();
                    break;
                case simdjson::dom::element_type::UINT64:
                    *dst = static_cast<std::int64_t>(cur.get_uint64().value_unsafe());
                    break;
                case simdjson::dom::element_type::DOUBLE:
                    *dst = cur.get_double().value_unsafe();
                    break;
                case simdjson::dom::element_type::STRING:
                    *dst = cur.get_string().value_unsafe();
                    break;
                case simdjson::dom::element_type::OBJECT: {
                    auto& dobj = dst->set_object();
                    simdjson::dom::object sobj = cur.get_object().value_unsafe();
                    dobj.reserve(sobj.size());
                    for (auto [k, v] : sobj) {
                        Data* child = dobj.ensure_node(k);
                        stack.emplace_back(v, child);
                    }
                    break;
                }
                case simdjson::dom::element_type::ARRAY: {
                    auto& darr = dst->set_array();
                    simdjson::dom::array sarr = cur.get_array().value_unsafe();
                    const std::size_t n = sarr.size();
                    (void)darr.ensure(n);
                    std::size_t idx = 0;
                    for (auto v : sarr) {
                        stack.emplace_back(v, &darr.values[idx++]);
                    }
                    break;
                }
                default:
                    rep.report(ErrorData::ParseError, "simdjson encountered unknown element type");
                    return false;
                }
            }
            return true;
        }

    } // namespace

    bool SIMDJSON::parse(std::string_view text, Data& root, Reporter rep) const {
        simdjson::padded_string padded(text.data(), text.size());
        return parse_padded_simdjson(padded, root, rep);
    }

    bool SIMDJSON::parse(IOContext& ctx, Data& root, Reporter rep) const {
        auto text = ctx.get_text(rep, root.get_allocator());
        if (!text.has_value()) {
            return false;
        }
        const std::size_t len = text->size();
        text->reserve(len + simdjson::SIMDJSON_PADDING);
        return parse_padded_simdjson(
            simdjson::padded_string_view(text->data(), len, text->capacity()),
            root,
            rep
        );
    }

#else

    bool SIMDJSON::parse(std::string_view text, Data& root, Reporter rep) const {
        return JSON(cfg.dump_cfg).parse(text, root, rep);
    }

    bool SIMDJSON::parse(IOContext& ctx, Data& root, Reporter rep) const {
        return JSON(cfg.dump_cfg).parse(ctx, root, rep);
    }

#endif

    bool SIMDJSON::dump(std::pmr::string& out, const Data& root, Reporter rep) const {
        return JSON(cfg.dump_cfg).dump(out, root, rep);
    }

    bool SIMDJSON::dump(IOContext& ctx, const Data& root, Reporter rep) const {
        return JSON(cfg.dump_cfg).dump(ctx, root, rep);
    }

}
