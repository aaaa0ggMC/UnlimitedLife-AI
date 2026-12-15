#include <alib0/data/value.h>

#include <algorithm>
#include <cctype>

namespace alib0 {

    namespace internal {

        std::optional<std::int64_t> parse_i64_exact(std::string_view sv) noexcept {
            if (sv.empty()) {
                return std::nullopt;
            }
            std::int64_t out = 0;
            const char* first = sv.data();
            const char* last = first + sv.size();
            const auto res = std::from_chars(first, last, out);
            if (res.ec == std::errc{} && res.ptr == last) {
                return out;
            }
            return std::nullopt;
        }

        std::optional<double> parse_f64_exact(std::string_view sv) noexcept {
            if (sv.empty()) {
                return std::nullopt;
            }
            double out = 0.0;
            const char* first = sv.data();
            const char* last = first + sv.size();
            const auto res = std::from_chars(first, last, out);
            if (res.ec == std::errc{} && res.ptr == last) {
                return out;
            }
            return std::nullopt;
        }

        std::optional<bool> parse_bool_exact(std::string_view sv) noexcept {
            if (sv == "true" || sv == "TRUE" || sv == "True" || sv == "1") {
                return true;
            }
            if (sv == "false" || sv == "FALSE" || sv == "False" || sv == "0") {
                return false;
            }
            return std::nullopt;
        }

        void format_scalar_to(std::pmr::string& out, std::int64_t v) {
            char buf[32];
            const auto res = std::to_chars(buf, buf + sizeof(buf), v);
            out.assign(buf, static_cast<std::size_t>(res.ptr - buf));
        }

        void format_scalar_to(std::pmr::string& out, double v) {
            char buf[64];
            const auto res = std::to_chars(buf, buf + sizeof(buf), v);
            out.assign(buf, static_cast<std::size_t>(res.ptr - buf));
        }

        void format_scalar_to(std::pmr::string& out, bool v) {
            out.assign(v ? "true" : "false");
        }

        bool compare_values_impl(
            ValueKind lk, std::string_view ls, std::int64_t li, double lf, bool lb,
            ValueKind rk, std::string_view rs, std::int64_t ri, double rf, bool rb,
            CompareStrategy strategy
        ) noexcept {
            if (lk == rk) {
                switch (lk) {
                case ValueKind::String: return ls == rs;
                case ValueKind::Int:    return li == ri;
                case ValueKind::Float:  return std::abs(lf - rf) <= data_value_compare_epsilon;
                case ValueKind::Bool:   return lb == rb;
                }
            }
            if (strategy == CompareStrategy::Strict) {
                return false;
            }

            // BoolStrict+: 允许 Int <-> Float 数值比较，Bool <-> 0/1
            auto to_num = [](ValueKind k, std::string_view s, std::int64_t i, double f, bool b,
                             bool allow_str, bool loose_bool) -> std::optional<double> {
                switch (k) {
                case ValueKind::Int:   return static_cast<double>(i);
                case ValueKind::Float: return f;
                case ValueKind::Bool:  return b ? 1.0 : 0.0;
                case ValueKind::String:
                    if (!allow_str) {
                        return std::nullopt;
                    }
                    if (auto v = parse_f64_exact(s)) {
                        return v;
                    }
                    if (loose_bool) {
                        if (auto bv = parse_bool_exact(s)) {
                            return *bv ? 1.0 : 0.0;
                        }
                    }
                    return std::nullopt;
                }
                return std::nullopt;
            };

            const bool allow_str = (strategy == CompareStrategy::Fuzzy);
            const bool loose_bool = (strategy == CompareStrategy::Lesser || strategy == CompareStrategy::Fuzzy);

            // 若任一侧是 Bool 且允许宽松布尔比较
            if (loose_bool && (lk == ValueKind::Bool || rk == ValueKind::Bool)) {
                auto to_b = [allow_str](ValueKind k, std::string_view s, std::int64_t i, double f, bool b) -> std::optional<bool> {
                    switch (k) {
                    case ValueKind::Bool:   return b;
                    case ValueKind::Int:    return i != 0;
                    case ValueKind::Float:  return std::abs(f) > data_value_compare_epsilon;
                    case ValueKind::String: return allow_str ? parse_bool_exact(s) : std::nullopt;
                    }
                    return std::nullopt;
                };
                const auto lb2 = to_b(lk, ls, li, lf, lb);
                const auto rb2 = to_b(rk, rs, ri, rf, rb);
                if (lb2 && rb2) {
                    return *lb2 == *rb2;
                }
            }

            const auto ln = to_num(lk, ls, li, lf, lb, allow_str, loose_bool);
            const auto rn = to_num(rk, rs, ri, rf, rb, allow_str, loose_bool);
            if (ln && rn) {
                return std::abs(*ln - *rn) <= data_value_compare_epsilon;
            }
            return false;
        }

    } // namespace internal

    void CacheValue::sync_to_string() const {
        switch (m_kind) {
        case ValueKind::String: break;
        case ValueKind::Int:    internal::format_scalar_to(m_str, m_num.i64); break;
        case ValueKind::Float:  internal::format_scalar_to(m_str, m_num.f64); break;
        case ValueKind::Bool:   internal::format_scalar_to(m_str, m_num.b); break;
        }
        m_dirty = false;
    }

    std::pmr::string ConstableValue::to_pmr_string(std::pmr::memory_resource* mr) const {
        std::pmr::memory_resource* use_mr = mr ? mr : m_mr;
        std::pmr::string out(use_mr);
        switch (kind()) {
        case ValueKind::String: out.assign(std::get<std::pmr::string>(m_storage)); break;
        case ValueKind::Int:    internal::format_scalar_to(out, std::get<std::int64_t>(m_storage)); break;
        case ValueKind::Float:  internal::format_scalar_to(out, std::get<double>(m_storage)); break;
        case ValueKind::Bool:   internal::format_scalar_to(out, std::get<bool>(m_storage)); break;
        }
        return out;
    }

}
