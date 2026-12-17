#pragma once

#include <alib0/data/json.h>
#include <alib0/data/kernel.h>
#include <alib0/data/reflect.h>
#include <alib0/data/validator.h>
#include <alib0/error.h>
#include <alib0/io.h>

#include <format>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>

namespace alib0 {

    namespace internal {
        template<class T>
        [[nodiscard]] inline T make_config_storage(std::pmr::memory_resource* mr) {
            if constexpr (requires { T(mr); }) {
                return T(mr);
            } else {
                return T {};
            }
        }
    } // namespace internal

    /// 一体化配置装载流水线：已解析 Data 树 -> 编译期 Schema 校验（含默认值注入） -> 反射反序列化至 out
    template<class T>
    [[nodiscard]] inline bool load_config(
        Data& doc,
        T& out,
        Reporter rep = Reporter()
    ) {
        Validator validator(doc.get_allocator());
        if (!validator.validate(doc, compiled_schema_v<T>, rep)) {
            return false;
        }
        return from_data(out, doc, rep);
    }

    /// 一体化配置装载流水线：IOContext -> 解析为 Data -> 编译期 Schema 校验 -> 反射反序列化至 out
    template<class T, class Parser = data::JSON>
    [[nodiscard]] inline bool load_config(
        IOContext& io,
        T& out,
        Parser&& parser = Parser(),
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        if (!io.is_open()) {
            rep.report(ErrorIO::NotOpen, "load_config: IOContext is not open");
            return false;
        }
        Data doc(mr);
        if (!doc.load(io, std::forward<Parser>(parser), rep)) {
            return false;
        }
        return load_config(doc, out, rep);
    }

    /// 一体化配置装载流水线（右值 IOContext 重载，支持 `load_config(load_entry(p).open(), cfg)` 一条龙）
    template<class T, class Parser = data::JSON>
    [[nodiscard]] inline bool load_config(
        IOContext&& io,
        T& out,
        Parser&& parser = Parser(),
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        return load_config(io, out, std::forward<Parser>(parser), rep, mr);
    }

    /// 按值返回版本：失败时返回默认构造的 T 并通过 Reporter 上报诊断
    template<class T, class Parser = data::JSON>
    [[nodiscard]] inline T load_config(
        IOContext& io,
        Parser&& parser = Parser(),
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        T cfg = internal::make_config_storage<T>(mr);
        (void)load_config(io, cfg, std::forward<Parser>(parser), rep, mr);
        return cfg;
    }

    template<class T, class Parser = data::JSON>
    [[nodiscard]] inline T load_config(
        IOContext&& io,
        Parser&& parser = Parser(),
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        return load_config<T>(io, std::forward<Parser>(parser), rep, mr);
    }

    /// 将反射结构体序列化为 JSON 字符串（便捷封装）
    template<class T, class Dumper = data::JSON>
    [[nodiscard]] inline std::string dump_config_string(
        const T& value,
        Dumper&& dumper = Dumper(),
        Reporter rep = Reporter(),
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        auto doc = to_data(value, mr);
        auto pmr_str = doc.dump_to_string(std::forward<Dumper>(dumper), mr, rep);
        return std::string(pmr_str.data(), pmr_str.size());
    }

    /// 将 Error 中的诊断记录拼接为单行可读摘要
    [[nodiscard]] inline std::string format_error_summary(const Error& err) {
        if (err.records.empty()) {
            return "ok";
        }
        std::string out;
        for (std::size_t i = 0; i < err.records.size(); ++i) {
            if (i > 0) out += "; ";
            out += err.records[i].message;
        }
        return out;
    }

} // namespace alib0
