-- =============================================================================
-- strokes/bg_remover.lua — 纯 Lua 背景去除插件（基于 LuaStroker + get/set_pixel）
--
-- 提供三种模式（均采用非递归显式迭代栈，兼容 Lua 5.4 与 LuaJIT）：
--   1. remove_border({ mode = "adaptive", ... })（默认）：
--      从四条外缘出发，按相邻像素局部色差（step_tolerance）自适应顺着渐变/多色背景扩散，
--      遇到主体轮廓硬边界自动停止，适合真实插画/渐变背景图（如 b.jpg）。
--   2. remove_border({ mode = "solid", ... })：
--      按全局 bg_color（默认四角主色）容差从四条外缘向内泛洪，保留主体内部同色高光。
--   3. chroma_key(key_color, opts)：
--      全局色键抠图（适合绿幕/蓝幕），支持平滑 alpha 羽化过渡。
-- =============================================================================

local M = {
    name = "bg_remover",
}

local floor = math.floor
local sqrt  = math.sqrt
local max   = math.max
local min   = math.min

local function resolve_bounds(opts)
    if opts and opts.bounds then
        return opts.bounds
    end
    local b = canvas_bounds()
    if not b.valid then
        return nil
    end
    return b
end

local function color_dist(c1, c2)
    local dr = c1.r - c2.r
    local dg = c1.g - c2.g
    local db = c1.b - c2.b
    return sqrt(dr * dr + dg * dg + db * db)
end

local function sample_corner_bg(b)
    local c1 = get_pixel(b.min_x, b.min_y)
    local c2 = get_pixel(b.max_x, b.min_y)
    local c3 = get_pixel(b.min_x, b.max_y)
    local c4 = get_pixel(b.max_x, b.max_y)
    return {
        r = floor((c1.r + c2.r + c3.r + c4.r) / 4 + 0.5),
        g = floor((c1.g + c2.g + c3.g + c4.g) / 4 + 0.5),
        b = floor((c1.b + c2.b + c3.b + c4.b) / 4 + 0.5),
        a = 255,
    }
end

--- 自适应渐变边缘泛洪（非递归显式栈）：沿四边出发，按相邻像素色差扩散，遇主体硬边停止
local function remove_border_adaptive(b, opts)
    local min_x, max_x = b.min_x, b.max_x
    local min_y, max_y = b.min_y, b.max_y
    local w = max_x - min_x + 1
    local h = max_y - min_y + 1

    local step_tol = opts.step_tolerance or 20
    local feather = opts.feather or 16
    local max_step = step_tol + feather
    local replace = opts.replace_color or rgba(0, 0, 0, 0)

    local visited = {}
    local stack_x = {}
    local stack_y = {}
    local stack_r = {}
    local stack_g = {}
    local stack_b = {}
    local top = 0

    local function push_border(x, y)
        local idx = (y - min_y) * w + (x - min_x)
        if visited[idx] then
            return
        end
        visited[idx] = true
        local px = get_pixel(x, y)
        top = top + 1
        stack_x[top] = x
        stack_y[top] = y
        stack_r[top] = px.r
        stack_g[top] = px.g
        stack_b[top] = px.b
    end

    for x = min_x, max_x do
        push_border(x, min_y)
        push_border(x, max_y)
    end
    for y = min_y + 1, max_y - 1 do
        push_border(min_x, y)
        push_border(max_x, y)
    end

    local removed = 0
    local feathered = 0

    local function try_neighbor(nx, ny, pr, pg, pb)
        local idx = (ny - min_y) * w + (nx - min_x)
        if visited[idx] then
            return
        end
        local npx = get_pixel(nx, ny)
        local dr = npx.r - pr
        local dg = npx.g - pg
        local db = npx.b - pb
        local d = sqrt(dr * dr + dg * dg + db * db)
        if d <= step_tol then
            visited[idx] = true
            top = top + 1
            stack_x[top] = nx
            stack_y[top] = ny
            stack_r[top] = npx.r
            stack_g[top] = npx.g
            stack_b[top] = npx.b
        elseif feather > 0 and d <= max_step then
            visited[idx] = true
            local ratio = (d - step_tol) / feather
            local new_a = floor(npx.a * max(0.0, min(1.0, ratio)) + 0.5)
            set_pixel(nx, ny, rgba(npx.r, npx.g, npx.b, new_a))
            feathered = feathered + 1
        end
    end

    while top > 0 do
        local cx = stack_x[top]
        local cy = stack_y[top]
        local cr = stack_r[top]
        local cg = stack_g[top]
        local cb = stack_b[top]
        top = top - 1

        set_pixel(cx, cy, replace)
        removed = removed + 1

        if cx > min_x then try_neighbor(cx - 1, cy, cr, cg, cb) end
        if cx < max_x then try_neighbor(cx + 1, cy, cr, cg, cb) end
        if cy > min_y then try_neighbor(cx, cy - 1, cr, cg, cb) end
        if cy < max_y then try_neighbor(cx, cy + 1, cr, cg, cb) end
    end

    return {
        mode = "adaptive",
        removed = removed,
        feathered = feathered,
        width = w,
        height = h,
    }
end

--- 纯色边缘泛洪（非递归显式栈）：按相对 bg_color 的全局容差向内扩散
local function remove_border_solid(b, opts)
    local min_x, max_x = b.min_x, b.max_x
    local min_y, max_y = b.min_y, b.max_y
    local w = max_x - min_x + 1
    local h = max_y - min_y + 1

    local bg = opts.bg_color or sample_corner_bg(b)
    local tol = opts.tolerance or 38
    local feather = opts.feather or 20
    local max_tol = tol + feather
    local replace = opts.replace_color or rgba(0, 0, 0, 0)

    local visited = {}
    local stack_x = {}
    local stack_y = {}
    local top = 0

    local function push_seed(x, y)
        local idx = (y - min_y) * w + (x - min_x)
        if visited[idx] then
            return
        end
        local px = get_pixel(x, y)
        if color_dist(px, bg) <= max_tol then
            visited[idx] = true
            top = top + 1
            stack_x[top] = x
            stack_y[top] = y
        end
    end

    for x = min_x, max_x do
        push_seed(x, min_y)
        push_seed(x, max_y)
    end
    for y = min_y + 1, max_y - 1 do
        push_seed(min_x, y)
        push_seed(max_x, y)
    end

    local removed = 0
    local feathered = 0

    while top > 0 do
        local cx = stack_x[top]
        local cy = stack_y[top]
        top = top - 1

        local px = get_pixel(cx, cy)
        local d = color_dist(px, bg)
        if d <= tol then
            set_pixel(cx, cy, replace)
            removed = removed + 1
            if cx > min_x then push_seed(cx - 1, cy) end
            if cx < max_x then push_seed(cx + 1, cy) end
            if cy > min_y then push_seed(cx, cy - 1) end
            if cy < max_y then push_seed(cx, cy + 1) end
        elseif feather > 0 and d <= max_tol then
            local ratio = (d - tol) / feather
            local new_a = floor(px.a * max(0.0, min(1.0, ratio)) + 0.5)
            set_pixel(cx, cy, rgba(px.r, px.g, px.b, new_a))
            feathered = feathered + 1
        end
    end

    return {
        mode = "solid",
        removed = removed,
        feathered = feathered,
        bg = bg,
        width = w,
        height = h,
    }
end

--- 边缘连通去除背景入口（默认 adaptive 渐变模式，也可传入 mode = "solid"）
function M.remove_border(opts)
    opts = opts or {}
    local b = resolve_bounds(opts)
    if not b then
        return { removed = 0, feathered = 0 }
    end
    if opts.mode == "solid" or opts.bg_color ~= nil then
        return remove_border_solid(b, opts)
    end
    return remove_border_adaptive(b, opts)
end

--- 全局色键抠图（适合绿幕 / 纯色背景）
function M.chroma_key(key_color, opts)
    opts = opts or {}
    local b = resolve_bounds(opts)
    if not b then
        return { removed = 0, feathered = 0 }
    end

    local key = key_color or sample_corner_bg(b)
    local tol = opts.tolerance or 45
    local feather = opts.feather or 20
    local max_tol = tol + feather
    local replace = opts.replace_color or rgba(0, 0, 0, 0)

    local removed = 0
    local feathered = 0

    for y = b.min_y, b.max_y do
        for x = b.min_x, b.max_x do
            local px = get_pixel(x, y)
            local d = color_dist(px, key)
            if d <= tol then
                set_pixel(x, y, replace)
                removed = removed + 1
            elseif feather > 0 and d <= max_tol then
                local ratio = (d - tol) / feather
                local new_a = floor(px.a * max(0.0, min(1.0, ratio)) + 0.5)
                set_pixel(x, y, rgba(px.r, px.g, px.b, new_a))
                feathered = feathered + 1
            end
        end
    end

    return {
        mode = "chroma_key",
        removed = removed,
        feathered = feathered,
        bg = key,
    }
end

return M
