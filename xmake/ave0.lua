target("ave0")
    set_kind("shared")
    add_deps("alib0")
    add_defines("GLM_FORCE_RADIANS", "GLM_FORCE_DEPTH_ZERO_TO_ONE", "GLM_ENABLE_EXPERIMENTAL", {public = true})
    add_includedirs("../include", {public = true})
    add_headerfiles(
        "../include/(ave0/**.h)",
        "../include/(ave0/**.inl)"
    )
    add_files("../modules/ave0/**.cpp")
    add_packages("freetype2")
    add_syslinks("vulkan", {public = true})
    if is_plat("linux") then
        add_syslinks("glfw", {public = true})
    elseif is_plat("android") then
        add_syslinks("android", {public = true})
    end
