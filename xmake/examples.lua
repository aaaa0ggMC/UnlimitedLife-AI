target("fog0")
    set_kind("binary")
    set_default(false)
    set_rundir("$(projectdir)")
    add_deps("ave0", "alib0")
    add_packages("imgui")
    add_includedirs("../include")
    add_files("../examples/fog0/**.cpp")
    add_cxflags("-fexceptions", "-fno-rtti", "-freflection", "-Wall", "-Wextra", {force = true})
    add_defines("GLM_FORCE_RADIANS", "GLM_FORCE_DEPTH_ZERO_TO_ONE", "GLM_ENABLE_EXPERIMENTAL")
    if is_plat("linux") then
        add_syslinks("vulkan", "glfw", "dl", "pthread")
    end
target_end()
