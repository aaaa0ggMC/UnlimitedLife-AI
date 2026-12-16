-- =============================================================================
-- strokes/sparkle.lua — 外部可导入 Lua Stroke 插件示例
-- 演示：CanvasObserver 事件转发（on_dirty / on_clear）+ 像素级与图元混合自定义笔触
-- =============================================================================

local M = {
    name = "sparkle",
    dirty_count = 0,
    last_gen = 0,
    bounds = nil,
}

--- 接收 ave0::CanvasObserver::on_canvas_dirty 转发（rect 自动由 C++26 <meta> 反射为 Lua 表）
function M.on_dirty(rect, gen)
    M.dirty_count = M.dirty_count + 1
    M.last_gen = gen
    if M.bounds == nil then
        M.bounds = { min_x = rect.min_x, max_x = rect.max_x, min_y = rect.min_y, max_y = rect.max_y }
    else
        if rect.min_x < M.bounds.min_x then M.bounds.min_x = rect.min_x end
        if rect.max_x > M.bounds.max_x then M.bounds.max_x = rect.max_x end
        if rect.min_y < M.bounds.min_y then M.bounds.min_y = rect.min_y end
        if rect.max_y > M.bounds.max_y then M.bounds.max_y = rect.max_y end
    end
end

function M.on_clear(gen)
    M.dirty_count = 0
    M.last_gen = gen
    M.bounds = nil
end

--- 在 (x, y) 绘制带柔光晕、十字星芒与像素级高光核心的星光笔触
--- @param opts table|nil { size = 18, color = "#ffffff", halo = "#70e8ff55" }
function M.draw(x, y, opts)
    opts = opts or {}
    local size = opts.size or 18
    local core_col = opts.color or hex("#ffffff")
    local ray_col  = opts.ray_color or hex("#d8f6ffcc")
    local halo_col = opts.halo or hex("#68dcff44")

    with_offset(x, y, function()
        -- 1. 柔和光晕
        with_brush({
            color = halo_col,
            radius = math.floor(size * 1.15),
            shape = "SoftCircle",
            blend = "Additive",
            hardness = 0.0
        }, function()
            stamp(0, 0)
        end)

        -- 2. 十字主星芒 + 斜向微星芒
        with_brush({ color = ray_col, radius = 0, blend = "Additive" }, function()
            line(-size, 0, size, 0)
            line(0, -size, 0, size)
            local diag = math.floor(size * 0.42)
            line(-diag, -diag, diag, diag)
            line(-diag,  diag, diag, -diag)
        end)

        -- 3. 像素级高光十字核心（演示 set_pixel 像素级自定义绘制）
        set_pixel(0, 0, core_col)
        set_pixel(-1, 0, core_col)
        set_pixel( 1, 0, core_col)
        set_pixel(0, -1, core_col)
        set_pixel(0,  1, core_col)
    end)
end

return M
