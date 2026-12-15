#include <alib0/data/simdjson.h>

#if defined(ALIB0_HAS_SIMDJSON) && ALIB0_HAS_SIMDJSON
#include <simdjson.h>
#endif

#include <cstring>
#include <span>
#include <string_view>

namespace alib0::data {

#if defined(ALIB0_HAS_SIMDJSON) && ALIB0_HAS_SIMDJSON

    namespace {

        bool fill_from_simdjson_value(simdjson::ondemand::value val, Data& out, Reporter& rep);

        bool fill_from_simdjson_object(simdjson::ondemand::object obj, Data& out, Reporter& rep) {
            auto& dobj = out.set_object();
            for (auto field_res : obj) {
                if (field_res.error()) {
                    rep.report(ErrorData::ParseError, "simdjson object field error: {}", simdjson::error_message(field_res.error()));
                    return false;
                }
                auto field = field_res.value_unsafe();
                std::string_view key_sv;
                if (auto err = field.unescaped_key().get(key_sv)) {
                    rep.report(ErrorData::ParseError, "simdjson key error: {}", simdjson::error_message(err));
                    return false;
                }
                Data* child = dobj.ensure_node(key_sv);
                if (!fill_from_simdjson_value(field.value(), *child, rep)) {
                    return false;
                }
            }
            return true;
        }

        bool fill_from_simdjson_array(simdjson::ondemand::array arr, Data& out, Reporter& rep) {
            auto& darr = out.set_array();
            for (auto elem_res : arr) {
                if (elem_res.error()) {
                    rep.report(ErrorData::ParseError, "simdjson array element error: {}", simdjson::error_message(elem_res.error()));
                    return false;
                }
                Data& child = darr.emplace_back();
                if (!fill_from_simdjson_value(elem_res.value_unsafe(), child, rep)) {
                    return false;
                }
            }
            return true;
        }

        bool fill_from_simdjson_value(simdjson::ondemand::value val, Data& out, Reporter& rep) {
            simdjson::ondemand::json_type jt;
            if (auto err = val.type().get(jt)) {
                rep.report(ErrorData::ParseError, "simdjson type error: {}", simdjson::error_message(err));
                return false;
            }
            switch (jt) {
            case simdjson::ondemand::json_type::null:
                if (auto err = val.is_null().error()) {
                    rep.report(ErrorData::ParseError, "simdjson null error: {}", simdjson::error_message(err));
                    return false;
                }
                out.set_null();
                return true;

            case simdjson::ondemand::json_type::boolean: {
                bool b = false;
                if (auto err = val.get_bool().get(b)) {
                    rep.report(ErrorData::ParseError, "simdjson bool error: {}", simdjson::error_message(err));
                    return false;
                }
                out = b;
                return true;
            }

            case simdjson::ondemand::json_type::number: {
                simdjson::ondemand::number num;
                if (auto err = val.get_number().get(num)) {
                    rep.report(ErrorData::ParseError, "simdjson number error: {}", simdjson::error_message(err));
                    return false;
                }
                switch (num.get_number_type()) {
                case simdjson::ondemand::number_type::signed_integer:
                    out = num.get_int64();
                    return true;
                case simdjson::ondemand::number_type::unsigned_integer:
                    out = static_cast<std::int64_t>(num.get_uint64());
                    return true;
                case simdjson::ondemand::number_type::floating_point_number:
                default:
                    out = num.get_double();
                    return true;
                }
            }

            case simdjson::ondemand::json_type::string: {
                std::string_view sv;
                if (auto err = val.get_string().get(sv)) {
                    rep.report(ErrorData::ParseError, "simdjson string error: {}", simdjson::error_message(err));
                    return false;
                }
                out = sv;
                return true;
            }

            case simdjson::ondemand::json_type::object: {
                simdjson::ondemand::object obj;
                if (auto err = val.get_object().get(obj)) {
                    rep.report(ErrorData::ParseError, "simdjson object error: {}", simdjson::error_message(err));
                    return false;
                }
                return fill_from_simdjson_object(obj, out, rep);
            }

            case simdjson::ondemand::json_type::array: {
                simdjson::ondemand::array arr;
                if (auto err = val.get_array().get(arr)) {
                    rep.report(ErrorData::ParseError, "simdjson array error: {}", simdjson::error_message(err));
                    return false;
                }
                return fill_from_simdjson_array(arr, out, rep);
            }
            default:
                rep.report(ErrorData::ParseError, "simdjson encountered unknown json_type");
                return false;
            }
            return false;
        }

        bool parse_padded_simdjson(simdjson::padded_string_view padded, Data& root, Reporter& rep) {
            thread_local simdjson::ondemand::parser parser;
            simdjson::ondemand::document doc;
            if (auto err = parser.iterate(padded).get(doc)) {
                rep.report(ErrorData::ParseError, "simdjson iterate error: {}", simdjson::error_message(err));
                return false;
            }

            root.set_null();
            simdjson::ondemand::json_type jt;
            if (auto err = doc.type().get(jt)) {
                rep.report(ErrorData::ParseError, "simdjson root type error: {}", simdjson::error_message(err));
                return false;
            }

            switch (jt) {
            case simdjson::ondemand::json_type::object: {
                simdjson::ondemand::object obj;
                if (auto err = doc.get_object().get(obj)) {
                    rep.report(ErrorData::ParseError, "simdjson root object error: {}", simdjson::error_message(err));
                    return false;
                }
                return fill_from_simdjson_object(obj, root, rep);
            }
            case simdjson::ondemand::json_type::array: {
                simdjson::ondemand::array arr;
                if (auto err = doc.get_array().get(arr)) {
                    rep.report(ErrorData::ParseError, "simdjson root array error: {}", simdjson::error_message(err));
                    return false;
                }
                return fill_from_simdjson_array(arr, root, rep);
            }
            case simdjson::ondemand::json_type::string: {
                std::string_view sv;
                if (auto err = doc.get_string().get(sv)) {
                    rep.report(ErrorData::ParseError, "simdjson root string error: {}", simdjson::error_message(err));
                    return false;
                }
                root = sv;
                return true;
            }
            case simdjson::ondemand::json_type::number: {
                simdjson::ondemand::number num;
                if (auto err = doc.get_number().get(num)) {
                    rep.report(ErrorData::ParseError, "simdjson root number error: {}", simdjson::error_message(err));
                    return false;
                }
                if (num.get_number_type() == simdjson::ondemand::number_type::signed_integer) {
                    root = num.get_int64();
                } else if (num.get_number_type() == simdjson::ondemand::number_type::unsigned_integer) {
                    root = static_cast<std::int64_t>(num.get_uint64());
                } else {
                    root = num.get_double();
                }
                return true;
            }
            case simdjson::ondemand::json_type::boolean: {
                bool b = false;
                if (auto err = doc.get_bool().get(b)) {
                    rep.report(ErrorData::ParseError, "simdjson root bool error: {}", simdjson::error_message(err));
                    return false;
                }
                root = b;
                return true;
            }
            case simdjson::ondemand::json_type::null:
                if (auto err = doc.is_null().error()) {
                    rep.report(ErrorData::ParseError, "simdjson root null error: {}", simdjson::error_message(err));
                    return false;
                }
                root.set_null();
                return true;
            default:
                rep.report(ErrorData::ParseError, "simdjson encountered unknown root json_type");
                return false;
            }
            return false;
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
