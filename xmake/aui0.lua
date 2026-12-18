target("aui0")
    set_kind("shared")
    add_deps("alib0")
    add_includedirs("../include", {public = true})
    add_headerfiles(
        "../include/(aui0/dsl.h)",
        "../include/(aui0/layout.h)",
        "../include/(aui0/layout/**.h)",
        "../include/(aui0/ui.h)",
        "../include/(aui0/ui/**.h)"
    )
    add_files("../modules/aui0/**.cpp")

target("aui0_render")
    set_kind("shared")
    add_deps("aui0", {public = true})
    add_deps("ave0", {public = true})
    add_includedirs("../include", {public = true})
    add_headerfiles(
        "../include/(aui0/render.h)",
        "../include/(aui0/render/**.h)"
    )
    add_files("../modules/aui0_render/**.cpp")

target("aui0_lua")
    set_kind("shared")
    add_deps("aui0", {public = true})
    add_packages("lua", {public = true})
    add_includedirs("../include", {public = true})
    add_headerfiles("../include/(aui0/lua.h)")
    add_files("../modules/aui0_lua/**.cpp")
