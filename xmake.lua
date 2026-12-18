set_project("UnlimitedLife-AI")
set_languages("c++26")

add_rules("mode.debug", "mode.release")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})

option("layer")
    set_default("age0")
    set_values("alib0", "ave0", "age0")
    set_showmenu(true)
    set_description("Highest library layer to build")
option_end()

option("with_tests")
    set_default(true)
    set_showmenu(true)
    set_description("Build unit tests and benchmarks")
option_end()

option("with_examples")
    set_default(true)
    set_showmenu(true)
    set_description("Build examples for the selected layers")
option_end()

local layer = get_config("layer") or "age0"
local tests = get_config("with_tests") ~= false
local examples = get_config("with_examples") ~= false
if tests then
    if is_plat("mingw", "msys") then
        add_requires("pacman::gtest", {alias = "gtest"})
    else
        add_requires("gtest")
    end
    add_requires("sol2 v3.5.0", {configs = {includes_lua = false}})
end
if layer ~= "alib0" then
    add_requires("pkgconfig::freetype2", {alias = "freetype2"})
    if examples then
        add_requires("imgui", {configs = {glfw = true, vulkan = true}})
    end
end
if layer == "age0" then
    add_requires("miniaudio")
end

option("lua_backend")
    set_default("lua54")
    set_values("lua54", "luajit")
    set_showmenu(true)
    set_description("Lua runtime backend for alib0::extra::sol_lua (lua54 or luajit)")
option_end()

if tests or (examples and layer ~= "alib0") then
    if get_config("lua_backend") == "luajit" then
        add_requires("pkgconfig::luajit", {alias = "lua"})
    else
        add_requires("pkgconfig::lua5.4", {alias = "lua"})
    end
end

add_cxflags("-fno-omit-frame-pointer")
add_cxxflags("-fexceptions", "-fno-rtti", "-freflection", "-Wall", "-Wextra", {force = true})
add_rpathdirs("/usr/local/bin", "/usr/local/lib", ".")

if is_mode("release") then
    set_optimize("fastest")
    add_cxflags("-O3", "-DNDEBUG")
elseif is_mode("debug") then
    set_optimize("none")
    set_symbols("debug")
    add_cxflags("-g", "-O0")
end

if is_plat("linux") then
    option("io_uring")
        set_default(true)
        set_showmenu(true)
        set_description("Enable Linux io_uring backend for alib0::IOContext")
        add_cincludes("liburing.h")
        add_links("uring")
        add_defines("ALIB0_HAS_IO_URING=1")
    option_end()
end

option("simdjson")
    set_default(true)
    set_showmenu(true)
    set_description("Enable simdjson backend for alib0::data::SIMDJSON")
    add_cxxincludes("simdjson.h")
    add_links("simdjson")
    add_defines("ALIB0_HAS_SIMDJSON=1")
option_end()

option("zlib")
    set_default(true)
    set_showmenu(true)
    set_description("Enable ALib0 Gzip compression and ZIP/JAR extraction")
    add_cincludes("zlib.h")
    add_links("z")
    add_defines("ALIB0_HAS_ZLIB=1")
option_end()

includes("xmake/alib0.lua")
if layer ~= "alib0" then
    includes("xmake/ave0.lua")
    includes("xmake/aui0.lua")
end
if layer == "age0" then includes("xmake/age0.lua") end
if tests then includes("xmake/tests.lua") end
if examples then includes("xmake/examples.lua") end
