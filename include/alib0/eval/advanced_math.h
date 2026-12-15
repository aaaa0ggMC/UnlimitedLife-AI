#pragma once

#include <alib0/eval/kernel.h>
#include <alib0/eval/standard_math.h>
#include <alib0/internal/scalar_parse.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace alib0::eval::adv {

    /// 高级数学引擎预置固定运算符 ID（与 get_executor 注册顺序严格对应；登记于 REGISTRY.md）
    inline constexpr OpId op_add       = 1;
    inline constexpr OpId op_sub       = 2;
    inline constexpr OpId op_mul       = 3;
    inline constexpr OpId op_div       = 4;
    inline constexpr OpId op_pow       = 5;
    inline constexpr OpId op_matmul    = 6;
    inline constexpr OpId op_neg       = 7;
    inline constexpr OpId op_sin       = 8;
    inline constexpr OpId op_cos       = 9;
    inline constexpr OpId op_tan       = 10;
    inline constexpr OpId op_asin      = 11;
    inline constexpr OpId op_acos      = 12;
    inline constexpr OpId op_atan      = 13;
    inline constexpr OpId op_sqrt      = 14;
    inline constexpr OpId op_exp       = 15;
    inline constexpr OpId op_log       = 16;
    inline constexpr OpId op_log10     = 17;
    inline constexpr OpId op_abs       = 18;
    inline constexpr OpId op_floor     = 19;
    inline constexpr OpId op_ceil      = 20;
    inline constexpr OpId op_round     = 21;
    inline constexpr OpId op_re        = 22;
    inline constexpr OpId op_im        = 23;
    inline constexpr OpId op_conj      = 24;
    inline constexpr OpId op_arg       = 25;
    inline constexpr OpId op_dot       = 26;
    inline constexpr OpId op_cross     = 27;
    inline constexpr OpId op_transpose = 28;
    inline constexpr OpId op_det       = 29;
    inline constexpr OpId op_inv       = 30;
    inline constexpr OpId op_trace     = 31;
    inline constexpr OpId op_norm      = 32;
    inline constexpr OpId op_sum       = 33;
    inline constexpr OpId op_mean      = 34;
    inline constexpr OpId op_eye       = 35;
    inline constexpr OpId op_make_vec  = 36; ///< 将多个子表达式组装为向量/矩阵/张量

    /// 矩阵奇异/复数虚部零判定默认容差（登记于 REGISTRY.md）
    inline constexpr double adv_math_pivot_epsilon = 1e-12;
    /// 连分数倒推分式默认最大分母上限（登记于 REGISTRY.md）
    inline constexpr std::int64_t adv_math_default_max_den = 1'000'000;
    /// 连分数倒推分式默认精确误差容差（登记于 REGISTRY.md）
    inline constexpr double adv_math_fraction_tol = 1e-12;
    /// 连分数展开最大迭代步数（登记于 REGISTRY.md）
    inline constexpr std::size_t adv_math_fraction_max_iter = 64;

    /// 有理分式结果（由连分数倒推生成）
    struct Fraction {
        std::int64_t num { 0 };
        std::int64_t den { 1 };
        bool exact { false }; ///< 逼近误差是否满足 tol

        [[nodiscard]] constexpr double to_double() const noexcept {
            return static_cast<double>(num) / static_cast<double>(den);
        }

        [[nodiscard]] inline std::string to_string() const {
            if (den == 1) return std::to_string(num);
            return std::format("{}/{}", num, den);
        }

        [[nodiscard]] constexpr bool operator==(const Fraction&) const noexcept = default;
    };

    /// 迭代式连分数展开：将浮点数倒推为最简分式 `num/den`（零递归，如 `0.3333333333333333 -> 1/3`）
    [[nodiscard]] inline std::optional<Fraction> to_fraction(
        double x,
        std::int64_t max_den = adv_math_default_max_den,
        double tol = adv_math_fraction_tol
    ) noexcept {
        if (!std::isfinite(x) || max_den <= 0 || std::fabs(x) > 1e15) {
            return std::nullopt;
        }
        const std::int64_t sign = (x < 0.0) ? -1 : 1;
        const double ax = std::fabs(x);

        if (ax <= tol) {
            return Fraction { 0, 1, true };
        }

        std::int64_t h0 = 0, k0 = 1;
        std::int64_t h1 = 1, k1 = 0;
        double r = ax;

        for (std::size_t iter = 0; iter < adv_math_fraction_max_iter; ++iter) {
            const double fl = std::floor(r);
            if (fl > 1e15) break;
            const auto a = static_cast<std::int64_t>(fl);

            // 检查分母是否超过 max_den（必要时取最佳半渐近分数）
            if (k1 > 0 && a > (max_den - k0) / k1) {
                const std::int64_t a_max = (max_den - k0) / k1;
                if (a_max > 0) {
                    const std::int64_t hs = a_max * h1 + h0;
                    const std::int64_t ks = a_max * k1 + k0;
                    const double err_semi = std::fabs(ax - static_cast<double>(hs) / static_cast<double>(ks));
                    const double err_prev = (k1 > 0)
                        ? std::fabs(ax - static_cast<double>(h1) / static_cast<double>(k1))
                        : std::numeric_limits<double>::infinity();
                    if (err_semi < err_prev) {
                        h1 = hs;
                        k1 = ks;
                    }
                }
                break;
            }

            const std::int64_t h2 = a * h1 + h0;
            const std::int64_t k2 = a * k1 + k0;
            h0 = h1; k0 = k1;
            h1 = h2; k1 = k2;

            const double err = std::fabs(ax - static_cast<double>(h1) / static_cast<double>(k1));
            if (err <= tol) {
                const std::int64_t g = std::gcd(h1, k1);
                return Fraction { sign * (h1 / g), k1 / g, true };
            }

            const double rem = r - fl;
            if (rem <= 1e-15) {
                break;
            }
            r = 1.0 / rem;
        }

        if (k1 <= 0) {
            return std::nullopt;
        }
        const std::int64_t g = std::gcd(h1, k1);
        const std::int64_t fn = sign * (h1 / g);
        const std::int64_t fd = k1 / g;
        const bool is_exact = std::fabs(ax - static_cast<double>(h1) / static_cast<double>(k1)) <= tol;
        return Fraction { fn, fd, is_exact };
    }

    /// 符号化单实数格式化：优先识别小分母精确分式 `p/q` 与 `p*pi/q`，再尝试大分母分式，否则回退常规浮点文本
    [[nodiscard]] inline std::string format_symbolic_real(
        double x,
        std::int64_t max_den = adv_math_default_max_den,
        double tol = adv_math_fraction_tol
    ) {
        constexpr std::int64_t kSmallDen = 10'000;
        constexpr std::int64_t kPiMaxDen = 1024;
        const std::int64_t first_den = std::min(max_den, kSmallDen);

        if (auto f = to_fraction(x, first_den, tol); f.has_value() && f->exact) {
            return f->to_string();
        }
        // 尝试识别 k*pi/d（避免如 pi/6 被 6 位大分母有理逼近误抢先）
        if (std::fabs(x) > tol) {
            if (auto fp = to_fraction(x / math::math_pi, kPiMaxDen, tol); fp.has_value() && fp->exact && fp->num != 0) {
                std::string out;
                if (fp->num == -1) out = "-pi";
                else if (fp->num == 1) out = "pi";
                else out = std::format("{}*pi", fp->num);
                if (fp->den != 1) {
                    out.append(std::format("/{}", fp->den));
                }
                return out;
            }
        }
        if (max_den > kSmallDen) {
            if (auto f = to_fraction(x, max_den, tol); f.has_value() && f->exact) {
                return f->to_string();
            }
        }
        return std::format("{:.6g}", x);
    }

    /// MathObject 值种类
    enum class MathKind : std::uint8_t {
        Real = 0,    ///< 实标量（零堆分配）
        Complex = 1, ///< 复标量（零堆分配）
        Tensor = 2   ///< 任意维度张量（1D 向量 / 2D 矩阵 / N-D 张量，行主序扁平存储）
    };

    /// 卡西欧级通用数学对象：统一承载实数、复数与任意维度张量（向量 / 矩阵 / N-D 张量）
    struct MathObject {
        MathKind kind { MathKind::Real };
        double real_val { 0.0 };
        std::complex<double> complex_val { 0.0, 0.0 };
        std::vector<std::size_t> shape {};
        std::vector<double> data {};

        MathObject() = default;

        static inline MathObject real(double v) noexcept {
            MathObject m;
            m.kind = MathKind::Real;
            m.real_val = v;
            return m;
        }

        static inline MathObject complex(double re, double im) noexcept {
            MathObject m;
            m.kind = MathKind::Complex;
            m.complex_val = { re, im };
            return m;
        }

        static inline MathObject complex(std::complex<double> z) noexcept {
            MathObject m;
            m.kind = MathKind::Complex;
            m.complex_val = z;
            return m;
        }

        static inline MathObject vector(std::initializer_list<double> elems) {
            MathObject m;
            m.kind = MathKind::Tensor;
            m.shape = { elems.size() };
            m.data.assign(elems.begin(), elems.end());
            return m;
        }

        static inline MathObject matrix(std::size_t rows, std::size_t cols, std::initializer_list<double> elems) {
            MathObject m;
            m.kind = MathKind::Tensor;
            m.shape = { rows, cols };
            m.data.assign(elems.begin(), elems.end());
            m.data.resize(rows * cols, 0.0);
            return m;
        }

        static inline MathObject tensor(std::vector<std::size_t> shp, std::vector<double> flat) {
            MathObject m;
            m.kind = MathKind::Tensor;
            m.shape = std::move(shp);
            m.data = std::move(flat);
            return m;
        }

        static inline MathObject identity(std::size_t n) {
            MathObject m;
            m.kind = MathKind::Tensor;
            m.shape = { n, n };
            m.data.assign(n * n, 0.0);
            for (std::size_t i = 0; i < n; ++i) {
                m.data[i * n + i] = 1.0;
            }
            return m;
        }

        [[nodiscard]] inline bool is_real() const noexcept { return kind == MathKind::Real; }
        [[nodiscard]] inline bool is_complex() const noexcept { return kind == MathKind::Complex; }
        [[nodiscard]] inline bool is_tensor() const noexcept { return kind == MathKind::Tensor; }
        [[nodiscard]] inline std::size_t rank() const noexcept { return is_tensor() ? shape.size() : 0; }
        [[nodiscard]] inline std::size_t size() const noexcept { return is_tensor() ? data.size() : 1; }

        [[nodiscard]] inline double as_real() const noexcept {
            if (kind == MathKind::Real) return real_val;
            if (kind == MathKind::Complex) return complex_val.real();
            return data.empty() ? 0.0 : data[0];
        }

        [[nodiscard]] inline std::complex<double> as_complex() const noexcept {
            if (kind == MathKind::Complex) return complex_val;
            if (kind == MathKind::Real) return { real_val, 0.0 };
            return { data.empty() ? 0.0 : data[0], 0.0 };
        }

        [[nodiscard]] inline double at(std::size_t r, std::size_t c) const noexcept {
            if (kind != MathKind::Tensor || shape.size() != 2) return 0.0;
            return data[r * shape[1] + c];
        }

        /// 将当前标量（Real 或 Complex 实部）用连分数倒推为分式
        [[nodiscard]] inline std::optional<Fraction> to_fraction(
            std::int64_t max_den = adv_math_default_max_den,
            double tol = adv_math_fraction_tol
        ) const noexcept {
            if (kind == MathKind::Tensor) return std::nullopt;
            return adv::to_fraction(as_real(), max_den, tol);
        }

        /// 符号化展示（支持分式 `1/3`、`pi/6`、复数与矩阵/向量逐元素分式化）
        [[nodiscard]] inline std::string to_symbolic_string(
            std::int64_t max_den = adv_math_default_max_den,
            double tol = adv_math_fraction_tol
        ) const {
            if (kind == MathKind::Real) {
                return format_symbolic_real(real_val, max_den, tol);
            }
            if (kind == MathKind::Complex) {
                const double re = complex_val.real();
                const double im = complex_val.imag();
                if (std::fabs(im) <= adv_math_pivot_epsilon) return format_symbolic_real(re, max_den, tol);
                const std::string im_str = format_symbolic_real(std::fabs(im), max_den, tol);
                const std::string im_term = (im_str == "1") ? std::string("i")
                    : (im_str.find('/') != std::string::npos ? std::format("({})i", im_str) : std::format("{}i", im_str));
                if (std::fabs(re) <= adv_math_pivot_epsilon) {
                    return im < 0.0 ? ("-" + im_term) : im_term;
                }
                const std::string re_str = format_symbolic_real(re, max_den, tol);
                return im >= 0.0 ? std::format("{}+{}", re_str, im_term) : std::format("{}-{}", re_str, im_term);
            }
            if (shape.size() == 1) {
                std::string out = "[";
                for (std::size_t i = 0; i < data.size(); ++i) {
                    if (i > 0) out.append(", ");
                    out.append(format_symbolic_real(data[i], max_den, tol));
                }
                out.push_back(']');
                return out;
            }
            if (shape.size() == 2) {
                const std::size_t rows = shape[0];
                const std::size_t cols = shape[1];
                std::string out = "[";
                for (std::size_t r = 0; r < rows; ++r) {
                    if (r > 0) out.append(", ");
                    out.push_back('[');
                    for (std::size_t c = 0; c < cols; ++c) {
                        if (c > 0) out.append(", ");
                        out.append(format_symbolic_real(data[r * cols + c], max_den, tol));
                    }
                    out.push_back(']');
                }
                out.push_back(']');
                return out;
            }
            return to_string();
        }

        /// 卡西欧风格人类可读格式化输出（零递归）
        [[nodiscard]] inline std::string to_string() const {
            if (kind == MathKind::Real) {
                return std::format("{:.6g}", real_val);
            }
            if (kind == MathKind::Complex) {
                const double re = complex_val.real();
                const double im = complex_val.imag();
                if (std::fabs(im) <= adv_math_pivot_epsilon) return std::format("{:.6g}", re);
                if (std::fabs(re) <= adv_math_pivot_epsilon) return std::format("{:.6g}i", im);
                return im >= 0.0
                    ? std::format("{:.6g}+{:.6g}i", re, im)
                    : std::format("{:.6g}{:.6g}i", re, im);
            }
            // Tensor：支持 1D 向量与 2D 矩阵及通用高维展平展示
            std::string out;
            if (shape.size() == 1) {
                out.push_back('[');
                for (std::size_t i = 0; i < data.size(); ++i) {
                    if (i > 0) out.append(", ");
                    out.append(std::format("{:.6g}", data[i]));
                }
                out.push_back(']');
                return out;
            }
            if (shape.size() == 2) {
                const std::size_t rows = shape[0];
                const std::size_t cols = shape[1];
                out.push_back('[');
                for (std::size_t r = 0; r < rows; ++r) {
                    if (r > 0) out.append(", ");
                    out.push_back('[');
                    for (std::size_t c = 0; c < cols; ++c) {
                        if (c > 0) out.append(", ");
                        out.append(std::format("{:.6g}", data[r * cols + c]));
                    }
                    out.push_back(']');
                }
                out.push_back(']');
                return out;
            }
            out.append("Tensor(shape=[");
            for (std::size_t i = 0; i < shape.size(); ++i) {
                if (i > 0) out.push_back(',');
                out.append(std::to_string(shape[i]));
            }
            out.append("], size=");
            out.append(std::to_string(data.size()));
            out.push_back(')');
            return out;
        }
    };

    namespace ops_impl {

        template<class RealOp, class ComplexOp>
        [[nodiscard]] inline MathObject apply_elemwise_binary(
            const MathObject& a,
            const MathObject& b,
            RealOp&& rop,
            ComplexOp&& cop
        ) {
            // 1. Real / Complex 标量组合
            if (!a.is_tensor() && !b.is_tensor()) {
                if (a.is_real() && b.is_real()) {
                    return MathObject::real(rop(a.real_val, b.real_val));
                }
                return MathObject::complex(cop(a.as_complex(), b.as_complex()));
            }
            // 2. Tensor op Real 广播
            if (a.is_tensor() && !b.is_tensor()) {
                const double s = b.as_real();
                MathObject out;
                out.kind = MathKind::Tensor;
                out.shape = a.shape;
                out.data.resize(a.data.size());
                for (std::size_t i = 0; i < a.data.size(); ++i) {
                    out.data[i] = rop(a.data[i], s);
                }
                return out;
            }
            // 3. Real op Tensor 广播
            if (!a.is_tensor() && b.is_tensor()) {
                const double s = a.as_real();
                MathObject out;
                out.kind = MathKind::Tensor;
                out.shape = b.shape;
                out.data.resize(b.data.size());
                for (std::size_t i = 0; i < b.data.size(); ++i) {
                    out.data[i] = rop(s, b.data[i]);
                }
                return out;
            }
            // 4. Tensor op Tensor（同形状逐元素）
            if (a.shape != b.shape) {
                return MathObject::real(std::numeric_limits<double>::quiet_NaN());
            }
            MathObject out;
            out.kind = MathKind::Tensor;
            out.shape = a.shape;
            out.data.resize(a.data.size());
            for (std::size_t i = 0; i < a.data.size(); ++i) {
                out.data[i] = rop(a.data[i], b.data[i]);
            }
            return out;
        }

        template<class RealFn, class ComplexFn>
        [[nodiscard]] inline MathObject apply_elemwise_unary(
            const MathObject& x,
            RealFn&& rfn,
            ComplexFn&& cfn
        ) {
            if (x.is_real()) {
                return rfn(x.real_val);
            }
            if (x.is_complex()) {
                return MathObject::complex(cfn(x.complex_val));
            }
            MathObject out;
            out.kind = MathKind::Tensor;
            out.shape = x.shape;
            out.data.resize(x.data.size());
            for (std::size_t i = 0; i < x.data.size(); ++i) {
                out.data[i] = rfn(x.data[i]).as_real();
            }
            return out;
        }

        /// 矩阵/向量乘法：2D×2D、2D×1D、1D×1D（点积）
        [[nodiscard]] inline MathObject matmul(const MathObject& a, const MathObject& b) {
            if (!a.is_tensor() || !b.is_tensor()) {
                return apply_elemwise_binary(
                    a, b,
                    [](double x, double y) { return x * y; },
                    [](std::complex<double> x, std::complex<double> y) { return x * y; }
                );
            }
            // 1D @ 1D -> 点积标量
            if (a.shape.size() == 1 && b.shape.size() == 1 && a.shape[0] == b.shape[0]) {
                double acc = 0.0;
                for (std::size_t i = 0; i < a.data.size(); ++i) {
                    acc += a.data[i] * b.data[i];
                }
                return MathObject::real(acc);
            }
            // 2D (M×K) @ 1D (K) -> 1D (M)
            if (a.shape.size() == 2 && b.shape.size() == 1 && a.shape[1] == b.shape[0]) {
                const std::size_t M = a.shape[0];
                const std::size_t K = a.shape[1];
                std::vector<double> out(M, 0.0);
                for (std::size_t i = 0; i < M; ++i) {
                    double acc = 0.0;
                    for (std::size_t k = 0; k < K; ++k) {
                        acc += a.data[i * K + k] * b.data[k];
                    }
                    out[i] = acc;
                }
                return MathObject::tensor({ M }, std::move(out));
            }
            // 2D (M×K) @ 2D (K×N) -> 2D (M×N)
            if (a.shape.size() == 2 && b.shape.size() == 2 && a.shape[1] == b.shape[0]) {
                const std::size_t M = a.shape[0];
                const std::size_t K = a.shape[1];
                const std::size_t N = b.shape[1];
                std::vector<double> out(M * N, 0.0);
                for (std::size_t i = 0; i < M; ++i) {
                    for (std::size_t k = 0; k < K; ++k) {
                        const double aik = a.data[i * K + k];
                        for (std::size_t j = 0; j < N; ++j) {
                            out[i * N + j] += aik * b.data[k * N + j];
                        }
                    }
                }
                return MathObject::tensor({ M, N }, std::move(out));
            }
            return MathObject::real(std::numeric_limits<double>::quiet_NaN());
        }

        /// 迭代高斯消元求方阵行列式（部分主元，零递归）
        [[nodiscard]] inline MathObject det(const MathObject& m) {
            if (!m.is_tensor() || m.shape.size() != 2 || m.shape[0] != m.shape[1]) {
                return MathObject::real(std::numeric_limits<double>::quiet_NaN());
            }
            const std::size_t n = m.shape[0];
            if (n == 0) return MathObject::real(1.0);
            std::vector<double> a = m.data;
            double sign = 1.0;

            for (std::size_t col = 0; col < n; ++col) {
                std::size_t pivot = col;
                double max_abs = std::fabs(a[col * n + col]);
                for (std::size_t row = col + 1; row < n; ++row) {
                    const double v = std::fabs(a[row * n + col]);
                    if (v > max_abs) {
                        max_abs = v;
                        pivot = row;
                    }
                }
                if (max_abs <= adv_math_pivot_epsilon) {
                    return MathObject::real(0.0);
                }
                if (pivot != col) {
                    for (std::size_t j = col; j < n; ++j) {
                        std::swap(a[col * n + j], a[pivot * n + j]);
                    }
                    sign = -sign;
                }
                const double diag = a[col * n + col];
                for (std::size_t row = col + 1; row < n; ++row) {
                    const double factor = a[row * n + col] / diag;
                    for (std::size_t j = col + 1; j < n; ++j) {
                        a[row * n + j] -= factor * a[col * n + j];
                    }
                }
            }
            double prod = sign;
            for (std::size_t i = 0; i < n; ++i) {
                prod *= a[i * n + i];
            }
            return MathObject::real(prod);
        }

        /// 迭代高斯-若尔当消元求方阵逆矩阵（部分主元，零递归）
        [[nodiscard]] inline MathObject inv(const MathObject& m) {
            if (!m.is_tensor() || m.shape.size() != 2 || m.shape[0] != m.shape[1]) {
                return MathObject::real(std::numeric_limits<double>::quiet_NaN());
            }
            const std::size_t n = m.shape[0];
            std::vector<double> a = m.data;
            std::vector<double> r(n * n, 0.0);
            for (std::size_t i = 0; i < n; ++i) r[i * n + i] = 1.0;

            for (std::size_t col = 0; col < n; ++col) {
                std::size_t pivot = col;
                double max_abs = std::fabs(a[col * n + col]);
                for (std::size_t row = col + 1; row < n; ++row) {
                    const double v = std::fabs(a[row * n + col]);
                    if (v > max_abs) {
                        max_abs = v;
                        pivot = row;
                    }
                }
                if (max_abs <= adv_math_pivot_epsilon) {
                    return MathObject::real(std::numeric_limits<double>::quiet_NaN());
                }
                if (pivot != col) {
                    for (std::size_t j = 0; j < n; ++j) {
                        std::swap(a[col * n + j], a[pivot * n + j]);
                        std::swap(r[col * n + j], r[pivot * n + j]);
                    }
                }
                const double inv_diag = 1.0 / a[col * n + col];
                for (std::size_t j = 0; j < n; ++j) {
                    a[col * n + j] *= inv_diag;
                    r[col * n + j] *= inv_diag;
                }
                for (std::size_t row = 0; row < n; ++row) {
                    if (row == col) continue;
                    const double factor = a[row * n + col];
                    if (factor == 0.0) continue;
                    for (std::size_t j = 0; j < n; ++j) {
                        a[row * n + j] -= factor * a[col * n + j];
                        r[row * n + j] -= factor * r[col * n + j];
                    }
                }
            }
            return MathObject::tensor({ n, n }, std::move(r));
        }

        /// 将同形状子 MathObject 列表沿新首维堆叠为更高维张量（用于 `[1, 2, 3]` 与 `[[1, 2], [3, 4]]`）
        [[nodiscard]] inline MathObject stack_tensor(std::span<const MathObject> elems) {
            if (elems.empty()) {
                return MathObject::tensor({ 0 }, {});
            }
            if (!elems[0].is_tensor()) {
                std::vector<double> flat;
                flat.reserve(elems.size());
                for (const auto& e : elems) {
                    flat.push_back(e.as_real());
                }
                return MathObject::tensor({ elems.size() }, std::move(flat));
            }
            const auto& inner_shape = elems[0].shape;
            std::vector<std::size_t> out_shape;
            out_shape.reserve(1 + inner_shape.size());
            out_shape.push_back(elems.size());
            out_shape.insert(out_shape.end(), inner_shape.begin(), inner_shape.end());

            std::vector<double> flat;
            flat.reserve(elems.size() * elems[0].data.size());
            for (const auto& e : elems) {
                if (!e.is_tensor() || e.shape != inner_shape) {
                    return MathObject::real(std::numeric_limits<double>::quiet_NaN());
                }
                flat.insert(flat.end(), e.data.begin(), e.data.end());
            }
            return MathObject::tensor(std::move(out_shape), std::move(flat));
        }

    } // namespace ops_impl

    /// 构造高级数学求值上下文
    [[nodiscard]] inline Context<MathObject> get_context(
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        return Context<MathObject>(mem);
    }

    /// 构造预注册全部标量/复数/向量/矩阵/张量算子的执行器
    [[nodiscard]] inline Executor<MathObject> get_executor(Context<MathObject>& ctx) {
        Executor<MathObject> exec(ctx);
        auto reg = [&](std::string_view name, auto fn) {
            exec.emplace_operator(name, std::move(fn));
        };

        // 1..7: 四则 / 幂 / 矩阵乘 / 一元负
        reg("+", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.empty()) { out = MathObject::real(0.0); return; }
            MathObject acc = vals[0];
            for (const auto& v : vals.subspan(1)) {
                acc = ops_impl::apply_elemwise_binary(
                    acc, v,
                    [](double a, double b) { return a + b; },
                    [](std::complex<double> a, std::complex<double> b) { return a + b; }
                );
            }
            out = std::move(acc);
        });
        reg("-", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.empty()) { out = MathObject::real(0.0); return; }
            MathObject acc = vals[0];
            for (const auto& v : vals.subspan(1)) {
                acc = ops_impl::apply_elemwise_binary(
                    acc, v,
                    [](double a, double b) { return a - b; },
                    [](std::complex<double> a, std::complex<double> b) { return a - b; }
                );
            }
            out = std::move(acc);
        });
        reg("*", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.empty()) { out = MathObject::real(0.0); return; }
            MathObject acc = vals[0];
            for (const auto& v : vals.subspan(1)) {
                acc = ops_impl::apply_elemwise_binary(
                    acc, v,
                    [](double a, double b) { return a * b; },
                    [](std::complex<double> a, std::complex<double> b) { return a * b; }
                );
            }
            out = std::move(acc);
        });
        reg("/", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.empty()) { out = MathObject::real(0.0); return; }
            MathObject acc = vals[0];
            for (const auto& v : vals.subspan(1)) {
                acc = ops_impl::apply_elemwise_binary(
                    acc, v,
                    [](double a, double b) { return a / b; },
                    [](std::complex<double> a, std::complex<double> b) { return a / b; }
                );
            }
            out = std::move(acc);
        });
        reg("^", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.size() < 2) { out = MathObject::real(0.0); return; }
            out = ops_impl::apply_elemwise_binary(
                vals[0], vals[1],
                [](double a, double b) { return std::pow(a, b); },
                [](std::complex<double> a, std::complex<double> b) { return std::pow(a, b); }
            );
        });
        reg("@", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.size() < 2) { out = MathObject::real(0.0); return; }
            out = ops_impl::matmul(vals[0], vals[1]);
        });
        reg("neg", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.empty()) { out = MathObject::real(0.0); return; }
            out = ops_impl::apply_elemwise_unary(
                vals[0],
                [](double v) { return MathObject::real(-v); },
                [](std::complex<double> z) { return -z; }
            );
        });

        // 8..21: 实/复/张量逐元素初等函数（sqrt(-1) 自动提升为 Complex(0, 1)）
        reg("sin", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::sin(v)); },
                [](std::complex<double> z) { return std::sin(z); });
        });
        reg("cos", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::cos(v)); },
                [](std::complex<double> z) { return std::cos(z); });
        });
        reg("tan", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::tan(v)); },
                [](std::complex<double> z) { return std::tan(z); });
        });
        reg("asin", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::asin(v)); },
                [](std::complex<double> z) { return std::asin(z); });
        });
        reg("acos", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::acos(v)); },
                [](std::complex<double> z) { return std::acos(z); });
        });
        reg("atan", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::atan(v)); },
                [](std::complex<double> z) { return std::atan(z); });
        });
        reg("sqrt", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) {
                    return (v < 0.0) ? MathObject::complex(0.0, std::sqrt(-v)) : MathObject::real(std::sqrt(v));
                },
                [](std::complex<double> z) { return std::sqrt(z); });
        });
        reg("exp", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::exp(v)); },
                [](std::complex<double> z) { return std::exp(z); });
        });
        reg("log", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) {
                    return (v < 0.0) ? MathObject::complex(std::log(-v), math::math_pi) : MathObject::real(std::log(v));
                },
                [](std::complex<double> z) { return std::log(z); });
        });
        reg("log10", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::log10(v)); },
                [](std::complex<double> z) { return std::log10(z); });
        });
        reg("abs", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals[0].is_complex()) {
                out = MathObject::real(std::abs(vals[0].complex_val));
                return;
            }
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::fabs(v)); },
                [](std::complex<double> z) { return std::complex<double>(std::abs(z), 0.0); });
        });
        reg("floor", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::floor(v)); },
                [](std::complex<double> z) { return std::complex<double>(std::floor(z.real()), std::floor(z.imag())); });
        });
        reg("ceil", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::ceil(v)); },
                [](std::complex<double> z) { return std::complex<double>(std::ceil(z.real()), std::ceil(z.imag())); });
        });
        reg("round", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::apply_elemwise_unary(vals[0],
                [](double v) { return MathObject::real(std::round(v)); },
                [](std::complex<double> z) { return std::complex<double>(std::round(z.real()), std::round(z.imag())); });
        });

        // 22..25: 复数专属函数
        reg("re", [](std::span<const MathObject> vals, MathObject& out) {
            out = MathObject::real(vals[0].as_complex().real());
        });
        reg("im", [](std::span<const MathObject> vals, MathObject& out) {
            out = MathObject::real(vals[0].as_complex().imag());
        });
        reg("conj", [](std::span<const MathObject> vals, MathObject& out) {
            out = MathObject::complex(std::conj(vals[0].as_complex()));
        });
        reg("arg", [](std::span<const MathObject> vals, MathObject& out) {
            out = MathObject::real(std::arg(vals[0].as_complex()));
        });

        // 26..36: 向量 / 矩阵 / 张量算子
        reg("dot", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.size() < 2 || !vals[0].is_tensor() || !vals[1].is_tensor() || vals[0].data.size() != vals[1].data.size()) {
                out = MathObject::real(std::numeric_limits<double>::quiet_NaN());
                return;
            }
            double acc = 0.0;
            for (std::size_t i = 0; i < vals[0].data.size(); ++i) {
                acc += vals[0].data[i] * vals[1].data[i];
            }
            out = MathObject::real(acc);
        });
        reg("cross", [](std::span<const MathObject> vals, MathObject& out) {
            if (vals.size() < 2 || !vals[0].is_tensor() || !vals[1].is_tensor() ||
                vals[0].data.size() != 3 || vals[1].data.size() != 3) {
                out = MathObject::real(std::numeric_limits<double>::quiet_NaN());
                return;
            }
            const auto& u = vals[0].data;
            const auto& v = vals[1].data;
            out = MathObject::vector({
                u[1] * v[2] - u[2] * v[1],
                u[2] * v[0] - u[0] * v[2],
                u[0] * v[1] - u[1] * v[0]
            });
        });
        reg("transpose", [](std::span<const MathObject> vals, MathObject& out) {
            const auto& m = vals[0];
            if (!m.is_tensor() || m.shape.size() != 2) {
                out = m;
                return;
            }
            const std::size_t rows = m.shape[0];
            const std::size_t cols = m.shape[1];
            std::vector<double> t(rows * cols, 0.0);
            for (std::size_t r = 0; r < rows; ++r) {
                for (std::size_t c = 0; c < cols; ++c) {
                    t[c * rows + r] = m.data[r * cols + c];
                }
            }
            out = MathObject::tensor({ cols, rows }, std::move(t));
        });
        reg("det", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::det(vals[0]);
        });
        reg("inv", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::inv(vals[0]);
        });
        reg("trace", [](std::span<const MathObject> vals, MathObject& out) {
            const auto& m = vals[0];
            if (!m.is_tensor() || m.shape.size() != 2 || m.shape[0] != m.shape[1]) {
                out = MathObject::real(std::numeric_limits<double>::quiet_NaN());
                return;
            }
            const std::size_t n = m.shape[0];
            double acc = 0.0;
            for (std::size_t i = 0; i < n; ++i) acc += m.data[i * n + i];
            out = MathObject::real(acc);
        });
        reg("norm", [](std::span<const MathObject> vals, MathObject& out) {
            const auto& m = vals[0];
            if (m.is_real()) { out = MathObject::real(std::fabs(m.real_val)); return; }
            if (m.is_complex()) { out = MathObject::real(std::abs(m.complex_val)); return; }
            double acc = 0.0;
            for (double v : m.data) acc += v * v;
            out = MathObject::real(std::sqrt(acc));
        });
        reg("sum", [](std::span<const MathObject> vals, MathObject& out) {
            const auto& m = vals[0];
            if (!m.is_tensor()) { out = m; return; }
            out = MathObject::real(math::simd_reduce::sum(std::span<const double>(m.data.data(), m.data.size())));
        });
        reg("mean", [](std::span<const MathObject> vals, MathObject& out) {
            const auto& m = vals[0];
            if (!m.is_tensor() || m.data.empty()) { out = m; return; }
            const double s = math::simd_reduce::sum(std::span<const double>(m.data.data(), m.data.size()));
            out = MathObject::real(s / static_cast<double>(m.data.size()));
        });
        reg("eye", [](std::span<const MathObject> vals, MathObject& out) {
            const double n = vals[0].as_real();
            out = MathObject::identity(n > 0.0 ? static_cast<std::size_t>(n) : 0u);
        });
        reg("make_vec", [](std::span<const MathObject> vals, MathObject& out) {
            out = ops_impl::stack_tensor(vals);
        });

        if (auto* m = ctx.op_meta(op_add)) m->swappable(SwapStrategy::Full).appendable(true);
        if (auto* m = ctx.op_meta(op_mul)) m->swappable(SwapStrategy::Full).appendable(true);
        return exec;
    }

    // ==================== 迭代式 Casio 高级表达式解析器（支持复数 3+4i、向量/矩阵 [[1,2],[3,4]]、矩阵乘 @） ====================

    [[nodiscard]] inline std::optional<Expression<MathObject>> parse(
        Context<MathObject>& ctx,
        std::string_view input,
        Reporter rep = Reporter::silent()
    ) {
        struct FuncInfo {
            std::string_view name;
            OpId op_id;
            std::uint8_t arity;
        };

        static constexpr FuncInfo kFuncs[] = {
            { "sin",       op_sin,       1 },
            { "cos",       op_cos,       1 },
            { "tan",       op_tan,       1 },
            { "asin",      op_asin,      1 },
            { "acos",      op_acos,      1 },
            { "atan",      op_atan,      1 },
            { "sqrt",      op_sqrt,      1 },
            { "exp",       op_exp,       1 },
            { "log",       op_log,       1 },
            { "log10",     op_log10,     1 },
            { "abs",       op_abs,       1 },
            { "floor",     op_floor,     1 },
            { "ceil",      op_ceil,      1 },
            { "round",     op_round,     1 },
            { "re",        op_re,        1 },
            { "im",        op_im,        1 },
            { "conj",      op_conj,      1 },
            { "arg",       op_arg,       1 },
            { "dot",       op_dot,       2 },
            { "cross",     op_cross,     2 },
            { "matmul",    op_matmul,    2 },
            { "transpose", op_transpose, 1 },
            { "T",         op_transpose, 1 },
            { "det",       op_det,       1 },
            { "inv",       op_inv,       1 },
            { "trace",     op_trace,     1 },
            { "norm",      op_norm,      1 },
            { "sum",       op_sum,       1 },
            { "mean",      op_mean,      1 },
            { "eye",       op_eye,       1 }
        };

        enum class StackOpKind : std::uint8_t {
            Binary,
            UnaryNeg,
            UnaryPos,
            LParen,
            LBracket,
            Function
        };

        struct StackOp {
            StackOpKind kind { StackOpKind::LParen };
            OpId op_id { eval_invalid_id };
            std::uint8_t prec { 0 };
            bool right_assoc { false };
            std::uint8_t expected_arity { 0 };
            std::uint32_t seen_args { 0 };
        };

        std::pmr::memory_resource* mr = ctx.get_allocator();
        std::pmr::vector<Expression<MathObject>> val_stack(mr);
        std::pmr::vector<StackOp> op_stack(mr);

        auto reduce_one = [&]() -> bool {
            if (op_stack.empty()) {
                rep.report(ErrorEval::ParseSyntaxError, "Unexpected empty operator stack");
                return false;
            }
            const StackOp top = op_stack.back();
            op_stack.pop_back();

            if (top.kind == StackOpKind::UnaryPos) {
                return !val_stack.empty();
            }
            if (top.kind == StackOpKind::UnaryNeg) {
                if (val_stack.empty()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Missing operand for unary '-'");
                    return false;
                }
                val_stack.back() = math::detail::apply_unary(std::move(val_stack.back()), op_neg);
                return true;
            }
            if (top.kind == StackOpKind::Binary) {
                if (val_stack.size() < 2) {
                    rep.report(ErrorEval::ParseSyntaxError, "Missing operand for binary operator");
                    return false;
                }
                Expression<MathObject> rhs = std::move(val_stack.back());
                val_stack.pop_back();
                Expression<MathObject> lhs = std::move(val_stack.back());
                val_stack.pop_back();
                if (!lhs.merge(rhs, top.op_id, rep)) return false;
                val_stack.push_back(std::move(lhs));
                return true;
            }
            if (top.kind == StackOpKind::Function) {
                if (top.seen_args != top.expected_arity) {
                    rep.report(ErrorEval::InvalidArity, "Function expected {} arguments, got {}", top.expected_arity, top.seen_args);
                    return false;
                }
                if (val_stack.size() < top.expected_arity) return false;
                if (top.expected_arity == 1) {
                    val_stack.back() = math::detail::apply_unary(std::move(val_stack.back()), top.op_id);
                    return true;
                }
                std::pmr::vector<Expression<MathObject>> fn_args(mr);
                fn_args.reserve(top.expected_arity);
                const std::size_t base = val_stack.size() - top.expected_arity;
                for (std::size_t i = 0; i < top.expected_arity; ++i) {
                    fn_args.push_back(std::move(val_stack[base + i]));
                }
                val_stack.erase(val_stack.begin() + static_cast<std::ptrdiff_t>(base), val_stack.end());
                val_stack.push_back(math::detail::apply_nary(ctx, top.op_id, std::span<const Expression<MathObject>>(fn_args.data(), fn_args.size())));
                return true;
            }
            return true;
        };

        auto is_space = [](char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
        auto is_ident_start = [](char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
        auto is_ident_char = [&](char c) noexcept { return is_ident_start(c) || is_digit(c); };

        std::size_t pos = 0;
        const std::size_t n = input.size();
        bool expect_operand = true;

        while (pos < n) {
            if (is_space(input[pos])) { ++pos; continue; }
            const char c = input[pos];

            // 1. 实数或虚数字面量（如 `3.14`、`2i`、`4.5i`）
            if (is_digit(c) || (c == '.' && pos + 1 < n && is_digit(input[pos + 1]))) {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected number at position {}", pos);
                    return std::nullopt;
                }
                const std::size_t start = pos;
                bool seen_dot = false;
                while (pos < n && (is_digit(input[pos]) || (!seen_dot && input[pos] == '.'))) {
                    if (input[pos] == '.') seen_dot = true;
                    ++pos;
                }
                if (pos < n && (input[pos] == 'e' || input[pos] == 'E')) {
                    ++pos;
                    if (pos < n && (input[pos] == '+' || input[pos] == '-')) ++pos;
                    while (pos < n && is_digit(input[pos])) ++pos;
                }
                const std::string_view num_sv = input.substr(start, pos - start);
                auto parsed = alib0::internal::parse_f64_exact(num_sv);
                if (!parsed.has_value()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Invalid numeric literal '{}'", num_sv);
                    return std::nullopt;
                }
                // 支持紧跟 `i` 虚数后缀（如 `4i`）
                if (pos < n && input[pos] == 'i' && (pos + 1 >= n || !is_ident_char(input[pos + 1]))) {
                    ++pos;
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::complex(0.0, *parsed)));
                } else {
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::real(*parsed)));
                }
                expect_operand = false;
                continue;
            }

            // 2. 标识符（内置常量 pi/e/tau/i、函数调用、变量）
            if (is_ident_start(c)) {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected identifier at position {}", pos);
                    return std::nullopt;
                }
                const std::size_t start = pos;
                while (pos < n && is_ident_char(input[pos])) ++pos;
                const std::string_view ident = input.substr(start, pos - start);

                std::size_t look = pos;
                while (look < n && is_space(input[look])) ++look;
                if (look < n && input[look] == '(') {
                    const FuncInfo* matched = nullptr;
                    for (const auto& fi : kFuncs) {
                        if (fi.name == ident) { matched = &fi; break; }
                    }
                    if (!matched) {
                        rep.report(ErrorEval::UnknownFunction, "Unknown advanced math function '{}'", ident);
                        return std::nullopt;
                    }
                    op_stack.push_back(StackOp {
                        .kind = StackOpKind::Function,
                        .op_id = matched->op_id,
                        .prec = 0,
                        .right_assoc = false,
                        .expected_arity = matched->arity,
                        .seen_args = 0
                    });
                    op_stack.push_back(StackOp { .kind = StackOpKind::LParen });
                    pos = look + 1;
                    expect_operand = true;
                    continue;
                }

                if (ident == "pi" || ident == "PI") {
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::real(math::math_pi)));
                } else if (ident == "e" || ident == "E") {
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::real(math::math_e)));
                } else if (ident == "tau" || ident == "TAU") {
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::real(math::math_tau)));
                } else if (ident == "i") {
                    val_stack.push_back(Expression<MathObject>::constant(ctx, MathObject::complex(0.0, 1.0)));
                } else {
                    val_stack.push_back(Expression<MathObject>::from_symbol(ctx.symbol(ident)));
                }
                expect_operand = false;
                continue;
            }

            // 3. 左括号 `(` 或左方括号 `[`（张量/向量/矩阵字面量）
            if (c == '(' || c == '[') {
                if (!expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected '{}' at position {}", c, pos);
                    return std::nullopt;
                }
                op_stack.push_back(StackOp {
                    .kind = (c == '(') ? StackOpKind::LParen : StackOpKind::LBracket,
                    .op_id = eval_invalid_id,
                    .prec = 0,
                    .right_assoc = false,
                    .expected_arity = 0,
                    .seen_args = 0
                });
                ++pos;
                expect_operand = true;
                continue;
            }

            // 4. 逗号（函数参数或张量元素分隔符）
            if (c == ',') {
                if (expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected ',' at position {}", pos);
                    return std::nullopt;
                }
                while (!op_stack.empty() &&
                       op_stack.back().kind != StackOpKind::LParen &&
                       op_stack.back().kind != StackOpKind::LBracket) {
                    if (!reduce_one()) return std::nullopt;
                }
                if (op_stack.empty()) {
                    rep.report(ErrorEval::ParseSyntaxError, "Comma outside call or tensor literal at position {}", pos);
                    return std::nullopt;
                }
                if (op_stack.back().kind == StackOpKind::LBracket) {
                    ++op_stack.back().seen_args;
                } else if (op_stack.size() >= 2 && op_stack[op_stack.size() - 2].kind == StackOpKind::Function) {
                    ++op_stack[op_stack.size() - 2].seen_args;
                } else {
                    rep.report(ErrorEval::ParseSyntaxError, "Comma outside function call at position {}", pos);
                    return std::nullopt;
                }
                ++pos;
                expect_operand = true;
                continue;
            }

            // 5. 右括号 `)`
            if (c == ')') {
                if (expect_operand) {
                    rep.report(ErrorEval::ParseSyntaxError, "Unexpected ')' at position {}", pos);
                    return std::nullopt;
                }
                while (!op_stack.empty() && op_stack.back().kind != StackOpKind::LParen) {
                    if (!reduce_one()) return std::nullopt;
                }
                if (op_stack.empty() || op_stack.back().kind != StackOpKind::LParen) {
                    rep.report(ErrorEval::ParseSyntaxError, "Mismatched ')' at position {}", pos);
                    return std::nullopt;
                }
                op_stack.pop_back();
                if (!op_stack.empty() && op_stack.back().kind == StackOpKind::Function) {
                    ++op_stack.back().seen_args;
                    if (!reduce_one()) return std::nullopt;
                }
                ++pos;
                expect_operand = false;
                continue;
            }

            // 6. 右方括号 `]`：归约张量/向量/矩阵字面量
            if (c == ']') {
                while (!op_stack.empty() && op_stack.back().kind != StackOpKind::LBracket) {
                    if (!reduce_one()) return std::nullopt;
                }
                if (op_stack.empty() || op_stack.back().kind != StackOpKind::LBracket) {
                    rep.report(ErrorEval::ParseSyntaxError, "Mismatched ']' at position {}", pos);
                    return std::nullopt;
                }
                const std::uint32_t count = expect_operand ? 0u : (op_stack.back().seen_args + 1u);
                op_stack.pop_back();
                if (val_stack.size() < count) {
                    rep.report(ErrorEval::ParseSyntaxError, "Malformed tensor literal at position {}", pos);
                    return std::nullopt;
                }
                std::pmr::vector<Expression<MathObject>> elems(mr);
                elems.reserve(count);
                const std::size_t base = val_stack.size() - count;
                for (std::size_t i = 0; i < count; ++i) {
                    elems.push_back(std::move(val_stack[base + i]));
                }
                val_stack.erase(val_stack.begin() + static_cast<std::ptrdiff_t>(base), val_stack.end());
                val_stack.push_back(math::detail::apply_nary(ctx, op_make_vec, std::span<const Expression<MathObject>>(elems.data(), elems.size())));
                ++pos;
                expect_operand = false;
                continue;
            }

            // 7. 运算符：`+ - * / @ ^`
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '@' || c == '^') {
                StackOp incoming {};
                if (expect_operand && (c == '+' || c == '-')) {
                    incoming.kind = (c == '-') ? StackOpKind::UnaryNeg : StackOpKind::UnaryPos;
                    incoming.op_id = op_neg;
                    incoming.prec = 4;
                    incoming.right_assoc = true;
                } else {
                    if (expect_operand) {
                        rep.report(ErrorEval::ParseSyntaxError, "Unexpected operator '{}' at position {}", c, pos);
                        return std::nullopt;
                    }
                    incoming.kind = StackOpKind::Binary;
                    switch (c) {
                    case '+': incoming.op_id = op_add;    incoming.prec = 1; incoming.right_assoc = false; break;
                    case '-': incoming.op_id = op_sub;    incoming.prec = 1; incoming.right_assoc = false; break;
                    case '*': incoming.op_id = op_mul;    incoming.prec = 2; incoming.right_assoc = false; break;
                    case '/': incoming.op_id = op_div;    incoming.prec = 2; incoming.right_assoc = false; break;
                    case '@': incoming.op_id = op_matmul; incoming.prec = 2; incoming.right_assoc = false; break;
                    case '^': incoming.op_id = op_pow;    incoming.prec = 3; incoming.right_assoc = true;  break;
                    default: break;
                    }
                }

                while (!op_stack.empty()) {
                    const auto& top = op_stack.back();
                    if (top.kind == StackOpKind::LParen || top.kind == StackOpKind::LBracket || top.kind == StackOpKind::Function) {
                        break;
                    }
                    const bool should_pop = incoming.right_assoc ? (top.prec > incoming.prec) : (top.prec >= incoming.prec);
                    if (!should_pop) break;
                    if (!reduce_one()) return std::nullopt;
                }
                op_stack.push_back(incoming);
                ++pos;
                expect_operand = true;
                continue;
            }

            rep.report(ErrorEval::ParseSyntaxError, "Unexpected character '{}' at position {}", c, pos);
            return std::nullopt;
        }

        if (expect_operand) {
            rep.report(ErrorEval::ParseSyntaxError, "Unexpected end of expression");
            return std::nullopt;
        }
        while (!op_stack.empty()) {
            if (op_stack.back().kind == StackOpKind::LParen || op_stack.back().kind == StackOpKind::LBracket) {
                rep.report(ErrorEval::ParseSyntaxError, "Unclosed delimiter in expression");
                return std::nullopt;
            }
            if (!reduce_one()) return std::nullopt;
        }
        if (val_stack.size() != 1) {
            rep.report(ErrorEval::ParseSyntaxError, "Malformed expression");
            return std::nullopt;
        }
        return std::move(val_stack.back());
    }

    /// 便捷卡西欧计算器接口：解析并立即求值
    [[nodiscard]] inline std::optional<MathObject> eval_expr(
        const Executor<MathObject>& exec,
        std::string_view expr_str,
        Reporter rep = Reporter::silent()
    ) {
        auto expr = parse(*exec.ctx, expr_str, rep);
        if (!expr.has_value()) return std::nullopt;
        return exec.execute(*expr, rep);
    }

} // namespace alib0::eval::adv
