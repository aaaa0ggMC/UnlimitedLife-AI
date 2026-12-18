local layer = get_config("layer") or "age0"
-- Examples targets
local root = path.join(os.scriptdir(), "..")

target("colorful-tables")
    set_kind("binary")
    set_group("examples")
    add_deps("alib0")
    add_files("../examples/colorful-tables/main.cpp")
target_end()

if layer ~= "alib0" then
    target("experimental")
        set_kind("binary")
        set_group("examples")
        add_deps("ave0", "alib0")
        add_files("../examples/experimental/*.cpp")
        add_rules("utils.glsl2spv", {outputdir = path.join(root, "build", "experimental", "shaders")})
        add_files("../examples/experimental/shaders/*.vert", "../examples/experimental/shaders/*.frag")
        set_rundir(root)
    target_end()

    target("canvas-showcase")
        set_kind("binary")
        set_group("examples")
        add_deps("ave0", "alib0")
        add_files("../examples/canvas-showcase/main.cpp")
    target_end()

    target("lua-painter")
        set_kind("binary")
        set_group("examples")
        add_packages("lua", "imgui")
        add_deps("ave0", "alib0")
        add_files("../examples/lua-painter/*.cpp")
        set_rundir(root)
    target_end()

    target("text-rendering")
        set_kind("binary")
        set_group("examples")
        add_packages("imgui")
        add_deps("ave0", "alib0")
        add_files("../examples/text-rendering/*.cpp")
        set_rundir(root)
    target_end()

    target("fog")
        set_kind("binary")
        set_group("examples")
        add_deps("ave0", "alib0")
        add_packages("imgui")
        add_files("../examples/fog/*.cpp")
        set_rundir("../assets")
        before_build(function (target)
            os.vrunv("bash", {path.join(root, "examples", "fog", "build_shaders.sh")})
        end)
    target_end()
end

if layer == "age0" then
    target("age0-window")
        set_kind("binary")
        set_group("examples")
        add_deps("age0", "alib0")
        add_files("../examples/age0-window/*.cpp")
        set_rundir(root)
    target_end()
end
