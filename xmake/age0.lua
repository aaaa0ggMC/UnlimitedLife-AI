target("age0")
    set_kind("shared")
    add_deps("alib0", {public = true})
    add_deps("ave0")
    add_defines("GLM_FORCE_RADIANS", "GLM_FORCE_DEPTH_ZERO_TO_ONE", "GLM_ENABLE_EXPERIMENTAL", {public = true})
    add_includedirs("../include", {public = true})
    add_headerfiles(
        "../include/(age0/**.h)",
        "../include/(age0/**.inl)"
    )
    add_files("../modules/age0/**.cpp")
    add_packages("miniaudio")
    if is_plat("linux") then
        add_syslinks("glfw", "dl", "m", "pthread")
    elseif is_plat("android") then
        add_syslinks("android")
    end
