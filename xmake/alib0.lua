target("alib0")
    set_kind("shared")
    add_includedirs("../include", {public = true})
    add_headerfiles(
        "../include/(alib0/**.h)",
        "../include/(alib0/**.inl)"
    )
    add_files("../modules/alib0/**.cpp")
    add_syslinks("stdc++exp", {public = true})
    add_options("simdjson", "zlib")
    if is_plat("linux") then
        add_options("io_uring")
    elseif is_plat("android") then
        add_syslinks("android")
    end
