set_project("UnlimitedLife-AI")
set_languages("c++26")

add_rules("mode.debug", "mode.release")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})

if is_plat("mingw", "msys") then
    add_requires("pacman::gtest", {alias = "gtest"})
else
    add_requires("gtest")
end
add_requires("imgui", {configs = {glfw = true, vulkan = true}})
add_requires("pkgconfig::freetype2", {alias = "freetype2"})
add_requires("sol2 v3.5.0", {configs = {includes_lua = false}})
add_requires("miniaudio")

option("lua_backend")
    set_default("lua54")
    set_values("lua54", "luajit")
    set_showmenu(true)
    set_description("Lua runtime backend for alib0::extra::sol_lua (lua54 or luajit)")
option_end()

if get_config("lua_backend") == "luajit" then
    add_requires("pkgconfig::luajit", {alias = "lua"})
else
    add_requires("pkgconfig::lua5.4", {alias = "lua"})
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
    set_description("Enable zlib backend for alib0::transfer::Archive gzip compression")
    add_cincludes("zlib.h")
    add_links("z")
    add_defines("ALIB0_HAS_ZLIB=1")
option_end()

includes("xmake/alib0.lua")
includes("xmake/ave0.lua")
includes("xmake/age0.lua")
includes("xmake/tests.lua")
includes("xmake/examples.lua")
