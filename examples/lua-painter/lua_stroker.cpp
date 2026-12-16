#include "lua_stroker.h"

#include <alib0/io.h>

#include <filesystem>
#include <stdexcept>

namespace lua_painter {

    namespace {

        struct ReentrancyGuard {
            bool& flag;
            explicit ReentrancyGuard(bool& f) noexcept : flag(f) { flag = true; }
            ~ReentrancyGuard() noexcept { flag = false; }
        };

    } // namespace

    LuaStroker::LuaStroker(
        ave0::Canvas& canvas,
        alib0::lua::ExecutionContext& host_ctx,
        std::string base_dir
    )
        : canvas_(&canvas)
        , host_ctx_(&host_ctx)
        , base_dir_(std::move(base_dir)) {
        canvas_->add_observer(this);
    }

    LuaStroker::~LuaStroker() noexcept {
        detach();
    }

    void LuaStroker::detach() noexcept {
        if (canvas_) {
            canvas_->remove_observer(this);
            canvas_ = nullptr;
        }
        strokes_.clear();
        host_ctx_ = nullptr;
    }

    std::string LuaStroker::resolve_stroke_path(std::string_view rel_path) const {
        namespace fs = std::filesystem;
        const fs::path p(rel_path);
        if (p.is_absolute() && fs::exists(p)) {
            return p.string();
        }
        if (!base_dir_.empty()) {
            const fs::path candidate = fs::path(base_dir_) / p;
            if (fs::exists(candidate)) {
                return candidate.string();
            }
        }
        if (fs::exists(p)) {
            return p.string();
        }
        const fs::path fallback = fs::path("examples/lua-painter") / p;
        if (fs::exists(fallback)) {
            return fallback.string();
        }
        return std::string(rel_path);
    }

    bool LuaStroker::register_stroke(std::string name, alib0::lua::Table module_tbl) {
        if (!module_tbl.valid()) {
            return false;
        }
        RegisteredLuaStroke entry;
        entry.name = std::move(name);
        if (auto fn = module_tbl.get<alib0::lua::Function>("on_dirty")) {
            entry.on_dirty = std::move(*fn);
        }
        if (auto fn = module_tbl.get<alib0::lua::Function>("on_clear")) {
            entry.on_clear = std::move(*fn);
        }
        if (auto fn = module_tbl.get<alib0::lua::Function>("on_destroyed")) {
            entry.on_destroyed = std::move(*fn);
        }
        entry.module_table = std::move(module_tbl);

        // 若同名 stroke 已存在则覆盖更新
        for (auto& existing : strokes_) {
            if (existing.name == entry.name) {
                existing = std::move(entry);
                return true;
            }
        }
        strokes_.push_back(std::move(entry));
        return true;
    }

    std::optional<alib0::lua::Table> LuaStroker::import_stroke(
        std::string_view rel_path,
        alib0::Reporter rep
    ) {
        if (!host_ctx_ || !host_ctx_->valid()) {
            rep.report(alib0::ErrorLua::InvalidArgument, "LuaStroker::import_stroke called on detached host context");
            return std::nullopt;
        }

        const std::string resolved = resolve_stroke_path(rel_path);
        // 在派生子 ExecutionContext 中执行插件脚本：共享画布 DSL 原语，但不污染主脚本作用域
        auto plugin_ctx = alib0::lua::ExecutionContext::create_derived(*host_ctx_);
        auto entry = alib0::load_entry(resolved, rep);
        auto mod_opt = plugin_ctx.exec_io<alib0::lua::Table>(
            entry.open(alib0::OpenMode::Read),
            resolved,
            rep
        );
        if (!mod_opt.has_value() || !mod_opt->valid()) {
            rep.report(
                alib0::ErrorLua::TypeMismatch,
                "Stroke plugin '{}' must return a Lua table",
                resolved
            );
            return std::nullopt;
        }

        std::string stroke_name = mod_opt->get_or<std::string>(
            "name",
            std::filesystem::path(resolved).stem().string()
        );
        register_stroke(std::move(stroke_name), *mod_opt);
        return mod_opt;
    }

    void LuaStroker::on_canvas_dirty(const ave0::CanvasDirtyRect& rect, ave0::u64 generation) noexcept {
        ++dirty_events_;
        if (in_observer_ || strokes_.empty()) {
            return;
        }
        ReentrancyGuard guard(in_observer_);
        try {
            for (const auto& s : strokes_) {
                if (s.on_dirty.valid()) {
                    (void)s.on_dirty.call<void>(alib0::Reporter::silent(), rect, generation);
                }
            }
        } catch (...) {
        }
    }

    void LuaStroker::on_canvas_clear(ave0::u64 generation) noexcept {
        ++clear_events_;
        if (in_observer_ || strokes_.empty()) {
            return;
        }
        ReentrancyGuard guard(in_observer_);
        try {
            for (const auto& s : strokes_) {
                if (s.on_clear.valid()) {
                    (void)s.on_clear.call<void>(alib0::Reporter::silent(), generation);
                }
            }
        } catch (...) {
        }
    }

    void LuaStroker::on_canvas_destroyed() noexcept {
        if (!in_observer_) {
            ReentrancyGuard guard(in_observer_);
            try {
                for (const auto& s : strokes_) {
                    if (s.on_destroyed.valid()) {
                        (void)s.on_destroyed.call<void>(alib0::Reporter::silent());
                    }
                }
            } catch (...) {
            }
        }
        canvas_ = nullptr;
        strokes_.clear();
    }

    void bind_lua_stroker(alib0::lua::ExecutionContext& ctx, LuaStroker& stroker) {
        ctx.set_function("import_stroke", [&stroker](std::string_view rel_path) {
            alib0::Error err(4);
            auto tbl = stroker.import_stroke(rel_path, alib0::Reporter(err));
            if (!tbl.has_value()) {
                throw std::runtime_error(
                    err.has_error()
                        ? std::string(err.records.front().message)
                        : ("Failed to import stroke: " + std::string(rel_path))
                );
            }
            return *tbl;
        });

        ctx.set_function("register_stroke", [&stroker](std::string name, alib0::lua::Table tbl) {
            return stroker.register_stroke(std::move(name), std::move(tbl));
        });

        ctx.set_function("stroke_observer_events", [&stroker]() {
            return stroker.observed_dirty_events();
        });
    }

} // namespace lua_painter
