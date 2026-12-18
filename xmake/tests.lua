local layer = get_config("layer") or "age0"
target("test_alib0")
    set_kind("binary")
    add_packages("gtest", "sol2", "lua")
    add_deps("alib0")
    add_files("../tests/alib0/**.cpp")
    add_options("zlib")

if layer ~= "alib0" then
    target("test_aui0")
        set_kind("binary")
        add_packages("gtest")
        add_deps("aui0")
        add_files("../tests/aui0/test_layout.cpp", "../tests/aui0/test_ui.cpp")

    target("test_aui0_lua")
        set_kind("binary")
        add_packages("gtest", "lua")
        add_deps("aui0_lua")
        add_files("../tests/aui0/test_lua.cpp")

    target("test_aui0_render")
        set_kind("binary")
        add_packages("gtest")
        add_deps("aui0_render")
        add_files("../tests/aui0/test_render.cpp")

    target("bench_layout")
        set_kind("binary")
        add_deps("aui0")
        add_files("../tests/bench/bench_layout.cpp")

    target("test_ave0")
        set_kind("binary")
        add_packages("gtest")
        add_deps("ave0")
        add_files("../tests/ave0/**.cpp")
end

if layer == "age0" then
    target("test_age0")
        set_kind("binary")
        add_packages("gtest", "lua")
        add_deps("age0")
        add_files("../tests/age0/**.cpp")

    target("test_age0_interop")
        set_kind("binary")
        add_packages("gtest")
        add_deps("age0", "ave0")
        add_files("../tests/age0_interop/**.cpp")
end

target("bench_error")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_error.cpp")

target("bench_log")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_log.cpp")

target("bench_storage")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_storage.cpp")

target("bench_hive")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_hive.cpp")

target("bench_log_mods")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_log_mods.cpp")

target("bench_streamed")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_streamed.cpp")

target("bench_io")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_io.cpp")

if has_config("zlib") then
    target("bench_zip")
        set_kind("binary")
        add_deps("alib0")
        add_options("zlib")
        add_files("../tests/bench/bench_zip.cpp")
    target_end()
end

if is_plat("linux") and has_config("zlib") then
    target("bench_targz")
        set_kind("binary")
        add_deps("alib0")
        add_options("zlib")
        add_files("../tests/bench/bench_targz.cpp", "../tests/bench/targz_baseline.c")
        set_rundir(path.join(os.scriptdir(), ".."))
    target_end()
end

target("bench_reflect")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_reflect.cpp")

target("bench_dsl")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_dsl.cpp")

target("bench_data")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_data.cpp")

target("bench_validator")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_validator.cpp")

target("bench_data_reflect")
    set_kind("binary")
    add_deps("alib0")
    add_files("../tests/bench/bench_data_reflect.cpp")

target("bench_lua")
    set_kind("binary")
    add_packages("sol2", "lua")
    add_deps("alib0")
    add_files("../tests/bench/bench_lua.cpp")
