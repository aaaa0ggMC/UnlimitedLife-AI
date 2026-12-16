-- =============================================================================
-- strokes/bg_remover.lua — 纯 Lua 背景去除插件（基于 LuaStroker + get/set_pixel）
--
-- 提供三种模式（全部采用非递归显式迭代栈，兼容 Lua 5.4 与 LuaJIT）：
--   1. remove_border({ mode = "edge", ... })（默认）：
--      3x3 RGB Sobel 边缘检测 -> 强边缘阻挡的外缘泛洪 -> 前景连通域去碎岛（清除背景草丛/噪点残渣）
--      -> 1px 轮廓边缘柔化。
--   2. remove_border({ mode = "adaptive", ... })：
--      按相邻像素局部色差自适应泛洪。
--   3. remove_border({ mode = "solid", ... }) / chroma_key(...)：
--      纯色外缘泛洪与全局色键抠图。
-- =============================================================================

local M = {
    name = "bg_remover",
}

local abs   = math.abs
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

--- 模式 1：3x3 RGB Sobel 边缘检测 + 外缘泛洪 + 前景连通域去碎岛（非递归显式栈）
local function remove_border_edge(b, opts)
    local min_x, max_x = b.min_x, b.max_x
    local min_y, max_y = b.min_y, b.max_y
    local w = max_x - min_x + 1
    local h = max_y - min_y + 1
    local total = w * h

    local edge_thresh = opts.edge_threshold or 95   -- Sobel 梯度阈值（越大越只保留强轮廓）
    local min_island  = opts.min_island or 800      -- 丢弃面积小于该像素数的孤立背景碎岛
    local dilate_edge = opts.dilate_edge            -- 默认关闭；轮廓有 1px 断点时可设为 true
    local feather     = (opts.feather == nil) and true or opts.feather
    local replace     = opts.replace_color or rgba(0, 0, 0, 0)

    -- 1. 一次性缓存 RGB 到紧凑一维数组（避免重复跨 C++/Lua 边界读像素）
    local R, G, B, A = {}, {}, {}, {}
    for y = 0, h - 1 do
        local row_off = y * w
        local py = min_y + y
        for x = 0, w - 1 do
            local px = get_pixel(min_x + x, py)
            local idx = row_off + x + 1
            R[idx] = px.r
            G[idx] = px.g
            B[idx] = px.b
            A[idx] = px.a
        end
    end

    -- 2. 3x3 RGB Sobel 梯度幅值 -> 强边缘二值掩码
    local is_edge = {}
    for y = 1, h - 2 do
        local r0 = (y - 1) * w
        local r1 = y * w
        local r2 = (y + 1) * w
        for x = 1, w - 2 do
            local tl = r0 + x
            local tc = tl + 1
            local tr = tl + 2
            local ml = r1 + x
            local mr = ml + 2
            local bl = r2 + x
            local bc = bl + 1
            local br = bl + 2

            local gxr = -R[tl] + R[tr] - 2 * R[ml] + 2 * R[mr] - R[bl] + R[br]
            local gyr = -R[tl] - 2 * R[tc] - R[tr] + R[bl] + 2 * R[bc] + R[br]
            local gxg = -G[tl] + G[tr] - 2 * G[ml] + 2 * G[mr] - G[bl] + G[br]
            local gyg = -G[tl] - 2 * G[tc] - G[tr] + G[bl] + 2 * G[bc] + G[br]
            local gxb = -B[tl] + B[tr] - 2 * B[ml] + 2 * B[mr] - B[bl] + B[br]
            local gyb = -B[tl] - 2 * B[tc] - B[tr] + B[bl] + 2 * B[bc] + B[br]

            -- 用 L1 近似梯度（更快且与 L2 单调一致），取 RGB 最大通道梯度
            local mr_mag = abs(gxr) + abs(gyr)
            local mg_mag = abs(gxg) + abs(gyg)
            local mb_mag = abs(gxb) + abs(gyb)
            local mag = max(mr_mag, mg_mag, mb_mag)

            if mag >= edge_thresh then
                is_edge[r1 + x + 1] = true
            end
        end
    end

    -- 可选：1px 3x3 边缘膨胀（弥合 1px 轮廓断点）
    if dilate_edge then
        local dilated = {}
        for idx, _ in pairs(is_edge) do
            dilated[idx] = true
            local i0 = idx - 1
            local x = i0 % w
            local y = floor(i0 / w)
            if x > 0     then dilated[idx - 1] = true end
            if x < w - 1 then dilated[idx + 1] = true end
            if y > 0     then dilated[idx - w] = true end
            if y < h - 1 then dilated[idx + w] = true end
        end
        is_edge = dilated
    end

    -- 3. 从四条外缘出发，沿非边缘像素做显式栈泛洪 -> is_bg
    local is_bg = {}
    local stack = {}
    local top = 0

    local function push_bg(idx)
        if is_bg[idx] or is_edge[idx] then
            return
        end
        is_bg[idx] = true
        top = top + 1
        stack[top] = idx
    end

    for x = 0, w - 1 do
        push_bg(x + 1)
        push_bg((h - 1) * w + x + 1)
    end
    for y = 1, h - 2 do
        push_bg(y * w + 1)
        push_bg(y * w + w)
    end

    while top > 0 do
        local idx = stack[top]
        top = top - 1
        local i0 = idx - 1
        local x = i0 % w
        local y = floor(i0 / w)
        if x > 0     then push_bg(idx - 1) end
        if x < w - 1 then push_bg(idx + 1) end
        if y > 0     then push_bg(idx - w) end
        if y < h - 1 then push_bg(idx + w) end
    end

    -- 4. 前景连通域过滤（非递归显式栈）：清除面积 < min_island 的孤立背景草丛/噪点碎岛
    local fg_visited = {}
    local comp = {}
    local islands_removed = 0

    for start_idx = 1, total do
        if not is_bg[start_idx] and not fg_visited[start_idx] then
            local c_len = 0
            fg_visited[start_idx] = true
            top = 1
            stack[1] = start_idx

            while top > 0 do
                local idx = stack[top]
                top = top - 1
                c_len = c_len + 1
                comp[c_len] = idx

                local i0 = idx - 1
                local x = i0 % w
                local y = floor(i0 / w)
                if x > 0 then
                    local n = idx - 1
                    if not is_bg[n] and not fg_visited[n] then
                        fg_visited[n] = true
                        top = top + 1
                        stack[top] = n
                    end
                end
                if x < w - 1 then
                    local n = idx + 1
                    if not is_bg[n] and not fg_visited[n] then
                        fg_visited[n] = true
                        top = top + 1
                        stack[top] = n
                    end
                end
                if y > 0 then
                    local n = idx - w
                    if not is_bg[n] and not fg_visited[n] then
                        fg_visited[n] = true
                        top = top + 1
                        stack[top] = n
                    end
                end
                if y < h - 1 then
                    local n = idx + w
                    if not is_bg[n] and not fg_visited[n] then
                        fg_visited[n] = true
                        top = top + 1
                        stack[top] = n
                    end
                end
            end

            if c_len < min_island then
                islands_removed = islands_removed + 1
                for k = 1, c_len do
                    is_bg[comp[k]] = true
                end
            end
        end
    end

    -- 5. 写回画布：背景置透明，主体外轮廓 1px 可选柔化抗锯齿
    local removed = 0
    local feathered = 0
    for y = 0, h - 1 do
        local row_off = y * w
        local py = min_y + y
        for x = 0, w - 1 do
            local idx = row_off + x + 1
            if is_bg[idx] then
                set_pixel(min_x + x, py, replace)
                removed = removed + 1
            elseif feather and x > 0 and x < w - 1 and y > 0 and y < h - 1 then
                local bg_neighbors = 0
                if is_bg[idx - 1] then bg_neighbors = bg_neighbors + 1 end
                if is_bg[idx + 1] then bg_neighbors = bg_neighbors + 1 end
                if is_bg[idx - w] then bg_neighbors = bg_neighbors + 1 end
                if is_bg[idx + w] then bg_neighbors = bg_neighbors + 1 end
                if bg_neighbors >= 2 then
                    local new_a = floor(A[idx] * (1.0 - bg_neighbors * 0.18) + 0.5)
                    set_pixel(min_x + x, py, rgba(R[idx], G[idx], B[idx], max(0, new_a)))
                    feathered = feathered + 1
                end
            end
        end
    end

    return {
        mode = "edge",
        removed = removed,
        feathered = feathered,
        islands_removed = islands_removed,
        width = w,
        height = h,
    }
end

--- 模式 2：自适应渐变边缘泛洪（非递归显式栈）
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
    local stack_x, stack_y, stack_r, stack_g, stack_b = {}, {}, {}, {}, {}
    local top = 0

    local function push_border(x, y)
        local idx = (y - min_y) * w + (x - min_x)
        if visited[idx] then return end
        visited[idx] = true
        local px = get_pixel(x, y)
        top = top + 1
        stack_x[top], stack_y[top] = x, y
        stack_r[top], stack_g[top], stack_b[top] = px.r, px.g, px.b
    end

    for x = min_x, max_x do
        push_border(x, min_y)
        push_border(x, max_y)
    end
    for y = min_y + 1, max_y - 1 do
        push_border(min_x, y)
        push_border(max_x, y)
    end

    local removed, feathered = 0, 0

    local function try_neighbor(nx, ny, pr, pg, pb)
        local idx = (ny - min_y) * w + (nx - min_x)
        if visited[idx] then return end
        local npx = get_pixel(nx, ny)
        local dr, dg, db = npx.r - pr, npx.g - pg, npx.b - pb
        local d = sqrt(dr * dr + dg * dg + db * db)
        if d <= step_tol then
            visited[idx] = true
            top = top + 1
            stack_x[top], stack_y[top] = nx, ny
            stack_r[top], stack_g[top], stack_b[top] = npx.r, npx.g, npx.b
        elseif feather > 0 and d <= max_step then
            visited[idx] = true
            local ratio = (d - step_tol) / feather
            local new_a = floor(npx.a * max(0.0, min(1.0, ratio)) + 0.5)
            set_pixel(nx, ny, rgba(npx.r, npx.g, npx.b, new_a))
            feathered = feathered + 1
        end
    end

    while top > 0 do
        local cx, cy = stack_x[top], stack_y[top]
        local cr, cg, cb = stack_r[top], stack_g[top], stack_b[top]
        top = top - 1
        set_pixel(cx, cy, replace)
        removed = removed + 1
        if cx > min_x then try_neighbor(cx - 1, cy, cr, cg, cb) end
        if cx < max_x then try_neighbor(cx + 1, cy, cr, cg, cb) end
        if cy > min_y then try_neighbor(cx, cy - 1, cr, cg, cb) end
        if cy < max_y then try_neighbor(cx, cy + 1, cr, cg, cb) end
    end

    return { mode = "adaptive", removed = removed, feathered = feathered, width = w, height = h }
end

--- 模式 3：纯色边缘泛洪（非递归显式栈）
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
    local stack_x, stack_y = {}, {}
    local top = 0

    local function push_seed(x, y)
        local idx = (y - min_y) * w + (x - min_x)
        if visited[idx] then return end
        if color_dist(get_pixel(x, y), bg) <= max_tol then
            visited[idx] = true
            top = top + 1
            stack_x[top], stack_y[top] = x, y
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

    local removed, feathered = 0, 0
    while top > 0 do
        local cx, cy = stack_x[top], stack_y[top]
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

    return { mode = "solid", removed = removed, feathered = feathered, bg = bg, width = w, height = h }
end

--- 边缘连通去除背景入口（默认 mode = "edge" Sobel 边缘检测 + 去碎岛）
function M.remove_border(opts)
    opts = opts or {}
    local b = resolve_bounds(opts)
    if not b then
        return { removed = 0, feathered = 0 }
    end
    local mode = opts.mode or (opts.bg_color ~= nil and "solid" or "edge")
    if mode == "solid" then
        return remove_border_solid(b, opts)
    elseif mode == "adaptive" then
        return remove_border_adaptive(b, opts)
    end
    return remove_border_edge(b, opts)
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

    local removed, feathered = 0, 0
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

    return { mode = "chroma_key", removed = removed, feathered = feathered, bg = key }
end

return M
