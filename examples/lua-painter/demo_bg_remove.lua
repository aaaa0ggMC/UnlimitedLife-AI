-- =============================================================================
-- demo_bg_remove.lua — 使用纯 Lua 插件 strokes/bg_remover.lua 去除图片背景
-- 用法：
--   xmake run lua-painter render -s examples/lua-painter/demo_bg_remove.lua \
--       --bg "#00000000" -o /tmp/b_nobg.png
--   xmake run lua-painter view -s examples/lua-painter/demo_bg_remove.lua \
--       --bg "#00000000" -d 3.0 --pause-bp
-- =============================================================================

local bg_remover = import_stroke("strokes/bg_remover.lua")

layer("load_source", function()
    load_image("/home/aaaa0ggmc/Pictures/Chaos/b.jpg", 0, 0)
    breakpoint("source_loaded")
end)

layer("remove_background", function()
    bg_remover.remove_border({
        mode = "edge",
        edge_threshold = 95,
        min_island = 800,
        feather = true,
    })
    breakpoint("bg_removed")
end)
