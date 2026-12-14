set_project("UnlimitedLife-AI")
set_languages("c++26")

add_rules("mode.debug", "mode.release")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})

if is_plat("mingw", "msys") then
    add_requires("pacman::gtest", {alias = "gtest"})
else
    add_requires("gtest")
end

add_cxflags("-fno-omit-frame-pointer")
add_cxxflags("-fexceptions", "-fno-rtti", "-Wall", "-Wextra", {force = true})
add_rpathdirs("/usr/local/bin", "/usr/local/lib", ".")

if is_mode("release") then
    set_optimize("fastest")
    add_cxflags("-O3", "-DNDEBUG")
elseif is_mode("debug") then
    set_optimize("none")
    set_symbols("debug")
    add_cxflags("-g", "-O0")
end

includes("xmake/alib0.lua")
includes("xmake/tests.lua")
