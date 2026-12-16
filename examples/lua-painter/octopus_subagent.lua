-- =============================================================================
-- octopus_subagent.lua — 模拟人类画笔分层绘制绿色章鱼人肖像 (372x517)
-- =============================================================================

local W, H = 372, 517

-- 确定性 PRNG，保证每次渲染完全可复现
local rng_state = 20261216
local function rand()
    rng_state = (rng_state * 1103515245 + 12345) % 2147483648
    return rng_state / 2147483648
end

local function rand_range(a, b)
    return a + (b - a) * rand()
end

local function lerp(a, b, t)
    return a + (b - a) * t
end

local function clamp(v, lo, hi)
    if v < lo then return lo end
    if v > hi then return hi end
    return v
end

local function cx_clamp(x) return math.floor(clamp(x, 0, W - 1) + 0.5) end
local function cy_clamp(y) return math.floor(clamp(y, 0, H - 1) + 0.5) end

-- 三次贝塞尔采样点
local function cubic_pt(p0, p1, p2, p3, t)
    local u = 1 - t
    local u2 = u * u
    local u3 = u2 * u
    local t2 = t * t
    local t3 = t2 * t
    return {
        u3 * p0[1] + 3 * u2 * t * p1[1] + 3 * u * t2 * p2[1] + t3 * p3[1],
        u3 * p0[2] + 3 * u2 * t * p1[2] + 3 * u * t2 * p2[2] + t3 * p3[2],
    }
end

-- 二次贝塞尔采样点
local function quad_pt(p0, p1, p2, t)
    local u = 1 - t
    return {
        u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1],
        u * u * p0[2] + 2 * u * t * p1[2] + t * t * p2[2],
    }
end

-- 严格限制在画布 [0..W-1]x[0..H-1] 内的柔光圆斑，确保输出尺寸精确为 372x517
local function safe_soft_dab(x, y, r, col, hardness_val, blend_mode)
    local ix = cx_clamp(x)
    local iy = cy_clamp(y)
    local max_r = math.min(ix, W - 1 - ix, iy, H - 1 - iy)
    local ir = math.min(math.floor(r + 0.5), max_r)
    if ir < 1 then return end
    with_brush({
        color = col,
        radius = ir,
        shape = "SoftCircle",
        hardness = hardness_val or 0.05,
        blend = blend_mode or "AlphaOver",
    }, function()
        stamp(ix, iy)
    end)
end

-- 严格限制在画布内的柔笔二次贝塞尔条带
local function safe_soft_quad(p0, p1, p2, r0, r1, col, steps, hardness_val, blend_mode)
    steps = steps or 32
    hardness_val = hardness_val or 0.1
    blend_mode = blend_mode or "AlphaOver"
    for i = 0, steps do
        local t = i / steps
        local pt = quad_pt(p0, p1, p2, t)
        local r = lerp(r0, r1, t)
        safe_soft_dab(pt[1], pt[2], r, col, hardness_val, blend_mode)
    end
end

-- 沿中心点列生成平滑闭合丝带多边形（用于叶片、触手基础轮廓等，无珠状锯齿且严控画布内）
local function draw_ribbon_poly(pts, radii, col, blend_mode)
    local n = #pts
    if n < 2 then return end
    local left_side = {}
    local right_side = {}
    for i = 1, n do
        local p_prev = pts[math.max(1, i - 1)]
        local p_next = pts[math.min(n, i + 1)]
        local dx = p_next[1] - p_prev[1]
        local dy = p_next[2] - p_prev[2]
        local len = math.sqrt(dx * dx + dy * dy)
        if len < 1e-4 then len = 1 end
        local nx, ny = -dy / len, dx / len
        local r = radii[i]
        left_side[i] = { cx_clamp(pts[i][1] + nx * r), cy_clamp(pts[i][2] + ny * r) }
        right_side[n - i + 1] = { cx_clamp(pts[i][1] - nx * r), cy_clamp(pts[i][2] - ny * r) }
    end
    local poly = {}
    for i = 1, n do poly[#poly + 1] = left_side[i] end
    for i = 1, n do poly[#poly + 1] = right_side[i] end
    with_brush({ color = col, blend = blend_mode or "AlphaOver" }, function()
        polygon(poly, true)
    end)
end

-- 沿二次贝塞尔绘制平滑叶片多边形
local function draw_leaf_blade(p0, p1, p2, w_base, w_mid, w_tip, col, hi_col)
    local steps = 18
    local pts = {}
    local radii = {}
    for i = 0, steps do
        local t = i / steps
        pts[i + 1] = quad_pt(p0, p1, p2, t)
        local w
        if t < 0.5 then
            w = lerp(w_base, w_mid, t * 2)
        else
            w = lerp(w_mid, w_tip, (t - 0.5) * 2)
        end
        radii[i + 1] = w
    end
    draw_ribbon_poly(pts, radii, col, "AlphaOver")
    if hi_col then
        local hpts = {}
        local hradii = {}
        for i = 1, #pts do
            hpts[i] = { pts[i][1] - 1.5, pts[i][2] - 1.0 }
            hradii[i] = math.max(1.0, radii[i] * 0.45)
        end
        draw_ribbon_poly(hpts, hradii, hi_col, "AlphaOver")
    end
end

-- 根据 y 坐标给出平滑圆润的头部左右边界（顶部圆弧无平顶，用于剪贴蒙版与纹理约束）
local function head_bounds_at(y)
    if y < 6 or y > 362 then return nil, nil end
    local cx = 181
    local rx
    if y < 194 then
        local dy = (194 - y) / 188.0
        if dy >= 1.0 then return nil, nil end
        rx = 180.0 * math.sqrt(1.0 - dy * dy)
    else
        local t = (y - 194) / 168.0
        rx = 180.0 * (1.0 - 0.42 * (t ^ 1.85))
    end
    return cx - rx, cx + rx
end

-- 生成与 head_bounds_at 完全一致的高精度头部外轮廓多边形（含精确圆顶顶点）
local function build_head_polygon()
    local left_pts = {}
    local right_pts = {}
    local ys = { 7, 8, 9, 10, 12, 15, 19, 24 }
    for y = 30, 358, 4 do ys[#ys + 1] = y end
    ys[#ys + 1] = 362
    for _, y in ipairs(ys) do
        local lx, rx = head_bounds_at(y)
        if lx and rx then
            right_pts[#right_pts + 1] = { cx_clamp(rx), cy_clamp(y) }
            left_pts[#left_pts + 1] = { cx_clamp(lx), cy_clamp(y) }
        end
    end
    local poly = { { 181, 6 } }
    for i = 1, #right_pts do poly[#poly + 1] = right_pts[i] end
    for i = #left_pts, 1, -1 do poly[#poly + 1] = left_pts[i] end
    return poly
end

-- 剪贴在头部轮廓内的柔和横向/局部色带
local function head_clipped_band(y0, y1, col, x_frac0, x_frac1)
    x_frac0 = x_frac0 or 0.0
    x_frac1 = x_frac1 or 1.0
    local right_pts = {}
    local left_pts = {}
    local steps = math.max(6, math.floor((y1 - y0) / 3))
    for i = 0, steps do
        local y = lerp(y0, y1, i / steps)
        local lx, rx = head_bounds_at(y)
        if lx and rx then
            local x0 = lerp(lx, rx, x_frac0)
            local x1 = lerp(lx, rx, x_frac1)
            right_pts[#right_pts + 1] = { cx_clamp(x1), cy_clamp(y) }
            left_pts[#left_pts + 1] = { cx_clamp(x0), cy_clamp(y) }
        end
    end
    if #right_pts < 2 then return end
    local poly = {}
    if y0 <= 6.5 then
        poly[#poly + 1] = { 181, 6 }
    end
    for i = 1, #right_pts do poly[#poly + 1] = right_pts[i] end
    for i = #left_pts, 1, -1 do poly[#poly + 1] = left_pts[i] end
    with_brush({ color = col, blend = "AlphaOver" }, function()
        polygon(poly, true)
    end)
end

-- 丝滑无阶梯感的头部剪贴渐变（多层极低透明叠加，模拟喷枪渐变）
local function head_smooth_v_gradient(y_top, y_bot, r, g, b, max_alpha, num_steps, x0_start, x1_start)
    x0_start = x0_start or 0.0
    x1_start = x1_start or 1.0
    local per_a = math.max(1, math.floor(max_alpha / num_steps + 0.5))
    for i = 1, num_steps do
        local t = i / num_steps
        local yb = lerp(y_top + 6, y_bot, t)
        local xf0 = lerp(x0_start, 0.0, t * 0.7)
        local xf1 = lerp(x1_start, 1.0, t * 0.7)
        head_clipped_band(y_top, yb, rgba(r, g, b, per_a), xf0, xf1)
    end
end

-- 丝滑无阶梯感的头部左右侧剪贴渐变（y_top 随层数平滑过渡，彻底消除水平接缝）
local function head_smooth_side_gradient(y_top_start, y_top_end, y_bot, r, g, b, max_alpha, num_steps, side, reach)
    local per_a = math.max(1, math.floor(max_alpha / num_steps + 0.5))
    for i = 1, num_steps do
        local t = i / num_steps
        local span = lerp(0.06, reach, t)
        local yt = lerp(y_top_end, y_top_start, t)
        if side == "left" then
            head_clipped_band(yt, y_bot, rgba(r, g, b, per_a), 0.0, span)
        else
            head_clipped_band(yt, y_bot, rgba(r, g, b, per_a), 1.0 - span, 1.0)
        end
    end
end

-- 判断点是否在头部安全区域内（用于纹理约束）
local function in_head_region(x, y, margin)
    margin = margin or 5
    local lx, rx = head_bounds_at(y)
    if not lx then return false end
    if x < lx + margin or x > rx - margin or y < 9 or y > 350 then
        return false
    end
    local d1 = (x - 112) * (x - 112) + (y - 226) * (y - 226)
    local d2 = (x - 259) * (x - 259) + (y - 226) * (y - 226)
    if d1 < 43 * 43 or d2 < 43 * 43 then
        return false
    end
    return true
end

-- =============================================================================
-- Layer 1: 背景绿叶丛（明亮阳光绿底 + 密集重叠宽叶与黄绿草茎 + 景深柔化）
-- =============================================================================
layer("background_foliage", function()
    gradient_v(0, 0, W, 220, hex("#517415"), hex("#28400e"))
    fill_rect(0, 220, W, H - 220, hex("#23380d"))

    -- 四角阳光散射底光
    safe_soft_dab(58, 58, 58, hex("#7ca31acc"), 0.0)
    safe_soft_dab(314, 58, 58, hex("#8eb51ecc"), 0.0)
    safe_soft_dab(332, 305, 39, hex("#5c8116bb"), 0.0)
    safe_soft_dab(38, 295, 38, hex("#4b6c1aaa"), 0.0)

    -- 暗部叶隙底叶
    local dark_leaves = {
        { { 0, 140 },   { 32, 60 },  { 88, 0 },   22, 20, 12, "#2a440f" },
        { { 24, 0 },    { 68, 36 },  { 118, 62 }, 18, 16, 8,  "#223a0b" },
        { { 242, 0 },   { 305, 40 }, { 371, 95 }, 22, 18, 10, "#2f4d10" },
        { { 295, 130 }, { 340, 62 }, { 371, 0 },  20, 18, 10, "#375912" },
        { { 315, 372 }, { 348, 305 },{ 371, 238 },20, 18, 10, "#253e0e" },
        { { 0, 342 },   { 24, 285 }, { 56, 238 }, 20, 16, 8,  "#2c4612" },
    }
    for _, lf in ipairs(dark_leaves) do
        draw_leaf_blade(lf[1], lf[2], lf[3], lf[4], lf[5], lf[6], hex(lf[7]), nil)
    end

    -- 中景宽叶与受光阳光草叶
    local leaves = {
        -- 左上角阳光草叶丛
        { { 0, 12 },    { 42, 8 },   { 96, 0 },   12, 11, 6,  "#6f9519", "#9ec42a" },
        { { 0, 42 },    { 36, 26 },  { 78, 16 },  11, 10, 5,  "#638a17", "#91b926" },
        { { 60, 0 },    { 42, 34 },  { 12, 76 },  10, 10, 5,  "#78a01b", "#aed332" },
        { { 92, 0 },    { 72, 22 },  { 48, 46 },  9,  8,  4,  "#5b8015", "#8ab224" },
        { { 126, 0 },   { 102, 12 }, { 78, 22 },  8,  7,  4,  "#6d9319", "#9ec42c" },
        { { 10, 0 },    { 8, 52 },   { 10, 118 }, 8,  8,  5,  "#7fa71b", "#b6da38" },
        { { 24, 0 },    { 22, 56 },  { 26, 118 }, 7,  7,  4,  "#a9cf28", "#def55c" },
        { { 40, 0 },    { 32, 42 },  { 16, 94 },  6,  6,  4,  "#87af1c", "#bedf3d" },
        { { 0, 74 },    { 18, 82 },  { 36, 98 },  9,  8,  5,  "#5e8416", "#8ab124" },
        { { 0, 110 },   { 14, 120 }, { 26, 138 }, 8,  7,  4,  "#4d7014", "#769d20" },

        -- 右上角茂密向阳叶片
        { { 236, 0 },   { 264, 18 }, { 296, 36 }, 10, 9,  5,  "#739a19", "#a8ce2e" },
        { { 264, 0 },   { 294, 34 }, { 332, 82 }, 12, 11, 6,  "#84ac1c", "#bee03c" },
        { { 292, 0 },   { 322, 34 }, { 358, 84 }, 12, 11, 6,  "#94bc20", "#d1ee4f" },
        { { 318, 0 },   { 342, 46 }, { 371, 108 },12, 11, 6,  "#a6ce26", "#e0f660" },
        { { 346, 0 },   { 358, 56 }, { 370, 134 },12, 11, 6,  "#8fb71f", "#cbe84a" },
        { { 366, 0 },   { 370, 62 }, { 371, 145 },10, 9,  5,  "#7ca41a", "#b4d636" },
        { { 371, 44 },  { 346, 88 }, { 324, 142 },10, 9,  5,  "#85ad1d", "#bedf3d" },
        { { 371, 96 },  { 354, 140 },{ 342, 198 },11, 10, 6,  "#91b920", "#ceea4c" },
        { { 371, 152 }, { 360, 192 },{ 354, 236 },9,  8,  5,  "#789f19", "#add132" },

        -- 右下角亮绿弯曲叶
        { { 371, 264 }, { 346, 286 },{ 326, 336 },11, 10, 5,  "#8fb71f", "#cde94a" },
        { { 371, 294 }, { 354, 326 },{ 338, 370 },10, 9,  5,  "#729918", "#a6cb2e" },
        { { 346, 314 }, { 326, 344 },{ 314, 378 },9,  8,  4,  "#557814", "#82aa22" },
        { { 371, 338 }, { 356, 360 },{ 344, 384 },9,  8,  4,  "#496813", "#70951d" },

        -- 左中下草叶
        { { 0, 266 },   { 16, 286 }, { 36, 312 }, 10, 9,  5,  "#4f7222", "#759d39" },
        { { 0, 296 },   { 20, 310 }, { 48, 328 }, 10, 9,  5,  "#587d29", "#80a943" },
        { { 0, 322 },   { 22, 330 }, { 52, 338 }, 8,  7,  4,  "#42611c", "#668c30" },
    }
    for _, lf in ipairs(leaves) do
        draw_leaf_blade(lf[1], lf[2], lf[3], lf[4], lf[5], lf[6], hex(lf[7]), hex(lf[8]))
    end

    -- 背景微弱景深散景与叶缝压暗
    safe_soft_dab(45, 45, 45, hex("#7aa11c33"), 0.0)
    safe_soft_dab(325, 45, 45, hex("#8eb51e33"), 0.0)
    safe_soft_dab(104, 14, 14, hex("#101e05aa"), 0.1)
    safe_soft_dab(304, 18, 16, hex("#16280788"), 0.1)
    safe_soft_dab(344, 355, 22, hex("#101e07bb"), 0.1)

    breakpoint("after_background")
end)

-- =============================================================================
-- Layer 2: 左侧肩后灰色管道/物体 + 颈部与胸口皮肤
-- =============================================================================
layer("left_prop_and_neck", function()
    -- 左侧肩后灰绿圆柱管
    with_brush({ color = hex("#464c38"), blend = "Replace" }, function()
        polygon({
            { 0, 336 }, { 76, 349 }, { 76, 398 }, { 0, 412 }
        }, true)
    end)
    draw_leaf_blade({ 0, 342 }, { 34, 349 }, { 70, 354 }, 6, 5, 3, hex("#969b8d"), hex("#b2b6a9"))
    safe_soft_quad({ 12, 392 }, { 40, 388 }, { 68, 383 }, 12, 9, hex("#23221add"), 22, 0.1, "AlphaOver")
    with_brush({ color = hex("#8e6a62"), radius = 3, shape = "Circle", blend = "AlphaOver" }, function()
        quad_bezier({ 3, 348 }, { 14, 378 }, { 3, 410 })
    end)

    -- 颈部与胸口底色
    with_brush({ color = hex("#4e6f3d"), blend = "Replace" }, function()
        polygon({
            { 60, 360 }, { 310, 360 }, { 315, 516 }, { 55, 516 }
        }, true)
    end)

    -- 胸口柔和立体明暗（中央偏沉稳自然绿，右胸片受光较亮）
    safe_soft_dab(184, 484, 32, hex("#618251"), 0.05)
    safe_soft_dab(184, 502, 14, hex("#719260"), 0.05)
    safe_soft_dab(268, 474, 36, hex("#94b178"), 0.05)
    safe_soft_dab(268, 494, 20, hex("#a8c28c"), 0.05)
    -- 深绿色颈部与触手下方投影
    safe_soft_dab(106, 442, 34, hex("#192911cc"), 0.05)
    safe_soft_dab(184, 434, 38, hex("#16250ecc"), 0.05)
    safe_soft_dab(254, 432, 32, hex("#1b2c13cc"), 0.05)
    safe_soft_dab(186, 378, 86, hex("#1a2b12dd"), 0.05)

    breakpoint("after_neck")
end)

-- =============================================================================
-- Layer 3: 橙色 Polo 衫与领口褶皱
-- =============================================================================
layer("orange_polo_shirt", function()
    -- 左侧肩部与衣服底色
    with_brush({ color = hex("#d83802"), blend = "Replace" }, function()
        polygon({
            { 0, 402 }, { 34, 392 }, { 64, 368 }, { 92, 435 },
            { 148, 498 }, { 158, 516 }, { 0, 516 }
        }, true)
    end)
    -- 左侧管道下方投影压暗
    safe_soft_dab(26, 416, 26, hex("#9c2300aa"), 0.05)
    safe_soft_dab(36, 456, 36, hex("#ea4b06"), 0.05)
    safe_soft_dab(30, 488, 28, hex("#cc3201"), 0.05)
    safe_soft_dab(48, 424, 30, hex("#f35b0b"), 0.05)

    -- 左侧翻领（更饱满圆润的领片曲线）
    with_brush({ color = hex("#ed4d06"), blend = "Replace" }, function()
        polygon({
            { 56, 370 }, { 74, 370 }, { 65, 412 }, { 98, 452 },
            { 140, 488 }, { 156, 516 }, { 114, 516 }, { 96, 494 },
            { 70, 502 }, { 42, 468 }, { 32, 424 }
        }, true)
    end)
    safe_soft_quad({ 54, 392 }, { 52, 442 }, { 82, 486 }, 16, 13, hex("#fb6a0f"), 28, 0.1, "AlphaOver")
    safe_soft_quad({ 68, 420 }, { 94, 458 }, { 136, 494 }, 11, 12, hex("#fd7413"), 26, 0.1, "AlphaOver")
    -- 左侧领子内侧与下缘阴影
    safe_soft_quad({ 72, 374 }, { 64, 414 }, { 98, 456 }, 8, 6, hex("#7d1c00cc"), 24, 0.15, "AlphaOver")
    safe_soft_quad({ 34, 434 }, { 48, 476 }, { 76, 502 }, 7, 5, hex("#9b2501aa"), 24, 0.15, "AlphaOver")
    safe_soft_quad({ 76, 502 }, { 102, 495 }, { 126, 508 }, 6, 5, hex("#9c2601aa"), 18, 0.15, "AlphaOver")
    -- 左侧衣领下方灰褐色小装饰条
    with_brush({ color = hex("#7d5c50"), blend = "AlphaOver" }, function()
        polygon({
            { 82, 501 }, { 95, 499 }, { 104, 516 }, { 88, 516 }
        }, true)
    end)

    -- 右侧肩部与衣服底色（明亮阳光橙）
    with_brush({ color = hex("#f9740d"), blend = "Replace" }, function()
        polygon({
            { 288, 362 }, { 326, 384 }, { 371, 378 }, { 371, 516 },
            { 260, 516 }, { 295, 468 }, { 305, 418 }
        }, true)
    end)
    safe_soft_dab(336, 456, 35, hex("#ff8a19"), 0.05)
    safe_soft_quad({ 328, 388 }, { 348, 386 }, { 364, 386 }, 8, 7, hex("#ffa842"), 14, 0.1, "AlphaOver")
    safe_soft_dab(334, 488, 28, hex("#f36707"), 0.05)

    -- 右侧翻领折面
    with_brush({ color = hex("#fb7911"), blend = "Replace" }, function()
        polygon({
            { 288, 362 }, { 315, 376 }, { 338, 412 }, { 366, 444 },
            { 358, 486 }, { 318, 516 }, { 262, 516 }, { 296, 462 },
            { 312, 415 }
        }, true)
    end)
    safe_soft_quad({ 318, 384 }, { 342, 432 }, { 350, 478 }, 15, 11, hex("#ff9524"), 26, 0.1, "AlphaOver")
    safe_soft_quad({ 292, 368 }, { 315, 414 }, { 292, 468 }, 9, 8, hex("#9c2b02cc"), 26, 0.15, "AlphaOver")
    safe_soft_quad({ 326, 405 }, { 314, 458 }, { 286, 506 }, 9, 8, hex("#d94c03bb"), 26, 0.15, "AlphaOver")
    safe_soft_quad({ 358, 482 }, { 342, 500 }, { 324, 510 }, 6, 5, hex("#b83501bb"), 18, 0.15, "AlphaOver")

    breakpoint("after_shirt")
end)

-- =============================================================================
-- Layer 4: 头部基础轮廓与大色块填色
-- =============================================================================
layer("head_base", function()
    local head_pts = build_head_polygon()
    with_brush({ color = hex("#6b9551"), blend = "Replace" }, function()
        polygon(head_pts, true)
    end)
    breakpoint("after_head_base")
end)

-- =============================================================================
-- Layer 5: 头部立体明暗（丝滑多阶剪贴喷枪球体光 + 眉弓/眼窝/鼻梁雕琢）
-- =============================================================================
layer("head_shading", function()
    -- 1. 丝滑无阶梯的顶部至额头主光渐变（精准还原原图明亮柔和的浅绿顶光球面）
    head_smooth_v_gradient(6, 178, 162, 204, 136, 260, 22, 0.0, 1.0)
    head_smooth_v_gradient(6, 132, 198, 229, 176, 250, 18, 0.04, 0.96)
    head_smooth_v_gradient(6, 80,  218, 240, 200, 220, 16, 0.12, 0.88)
    head_smooth_v_gradient(6, 44,  230, 246, 214, 140, 10, 0.24, 0.76)

    -- 2. 右半边丝滑受光提亮（y_top 平滑过渡，零水平接缝）
    head_smooth_side_gradient(35, 115, 295, 148, 192, 120, 125, 14, "right", 0.52)

    -- 3. 左侧丝滑背光阴影包裹（y_top 平滑从 45 过渡至 155，零水平接缝）
    head_smooth_side_gradient(45, 155, 358, 46, 70, 32, 205, 18, "left", 0.42)

    -- 4. 右下颊回转暗部与双侧下颊暖橄榄反光
    head_smooth_side_gradient(185, 245, 355, 74, 90, 42, 115, 10, "right", 0.24)
    head_smooth_side_gradient(245, 285, 356, 98, 97, 46, 65, 6, "left", 0.28)
    head_smooth_side_gradient(245, 285, 356, 112, 111, 52, 65, 6, "right", 0.28)

    -- 5. 头顶中心柔光高光晕（柔和衔接）
    safe_soft_dab(181, 56, 50, hex("#dcf1cb88"), 0.0)
    safe_soft_dab(180, 34, 28, hex("#ebf8e099"), 0.0)

    -- 6. 眉弓立体结构（上方受光凸起 + 下方眼窝阴影）
    safe_soft_quad({ 74, 174 }, { 114, 150 }, { 154, 170 }, 15, 13, hex("#8ab67299"), 24, 0.05, "AlphaOver")
    safe_soft_quad({ 90, 165 }, { 118, 154 }, { 146, 168 }, 9,  8,  hex("#a4cc8d88"), 20, 0.05, "AlphaOver")
    safe_soft_quad({ 214, 170 }, { 258, 148 }, { 300, 174 }, 15, 13, hex("#9bc584aa"), 24, 0.05, "AlphaOver")
    safe_soft_quad({ 226, 165 }, { 258, 152 }, { 288, 168 }, 10, 9,  hex("#b4d89e99"), 20, 0.05, "AlphaOver")

    -- 眉间微暗凹槽
    safe_soft_dab(184, 172, 28, hex("#587e4255"), 0.0)

    -- 左右眼窝阴影（紧贴眼眶，层次自然）+ 上眼睑微暗褶皱弧
    safe_soft_dab(112, 224, 48, hex("#324d2299"), 0.05)
    safe_soft_dab(259, 224, 48, hex("#35512499"), 0.05)
    safe_soft_dab(112, 205, 38, hex("#263d1877"), 0.05)
    safe_soft_dab(259, 205, 38, hex("#28401977"), 0.05)
    safe_soft_quad({ 75, 200 }, { 112, 178 }, { 149, 200 }, 5, 5, hex("#22371688"), 18, 0.1, "AlphaOver")
    safe_soft_quad({ 222, 200 }, { 259, 178 }, { 296, 200 }, 5, 5, hex("#253b1888"), 18, 0.1, "AlphaOver")

    -- 下眼睑/卧蚕柔和凸起与浅折痕
    safe_soft_quad({ 80, 266 }, { 112, 279 }, { 146, 266 }, 8, 7, hex("#7ca66388"), 20, 0.1, "AlphaOver")
    safe_soft_quad({ 225, 266 }, { 260, 279 }, { 292, 266 }, 8, 7, hex("#8cb67299"), 20, 0.1, "AlphaOver")
    safe_soft_quad({ 86, 276 }, { 114, 288 }, { 144, 276 }, 5, 5, hex("#43623055"), 18, 0.1, "AlphaOver")
    safe_soft_quad({ 228, 276 }, { 260, 288 }, { 288, 276 }, 5, 5, hex("#4a6b3555"), 18, 0.1, "AlphaOver")

    -- 鼻梁中央隆起（从两眼之间自然垂向触手根部）
    safe_soft_quad({ 184, 190 }, { 185, 250 }, { 184, 312 }, 26, 32, hex("#83b06aaa"), 24, 0.05, "AlphaOver")
    safe_soft_quad({ 186, 204 }, { 187, 254 }, { 186, 300 }, 15, 20, hex("#96c07d88"), 22, 0.05, "AlphaOver")

    breakpoint("after_head_shading")
end)

-- =============================================================================
-- Layer 6: 四条饱满弯曲圆柱触手（彼此紧靠、自然 S 弯、窄缝阴影与柔和橡胶质感）
-- =============================================================================
layer("tentacles", function()
    local function draw_tentacle(p0, p1, p2, p3, r0, r1, tip_r, opts)
        opts = opts or {}
        local base_col = hex(opts.base or "#638c49")
        local dark_col = hex(opts.dark or "#29411b")
        local hi_col   = hex(opts.hi   or "#8ab46f")
        local spec_col = opts.spec and hex(opts.spec) or nil
        local hi_dx    = opts.hi_dx or 4
        local steps    = 44

        local body_pts, body_r = {}, {}
        for i = 0, steps do
            local t = i / steps
            local pt = cubic_pt(p0, p1, p2, p3, t)
            local r = lerp(r0, r1, t ^ 0.88)
            body_pts[i + 1] = pt
            body_r[i + 1] = r
        end

        -- 1) 触手后方深色接触投影（仅中下段）
        for i = 8, steps do
            local pt = body_pts[i + 1]
            safe_soft_dab(pt[1], pt[2] + 6, body_r[i + 1] + 5, hex("#14240d99"), 0.05)
        end

        -- 2) 圆柱暗绿边缘主体（从 t >= 0.15 开始的平滑多边形）
        local dark_pts, dark_r = {}, {}
        for i = 6, steps do
            dark_pts[#dark_pts + 1] = body_pts[i + 1]
            dark_r[#dark_r + 1] = body_r[i + 1] + 1.5
        end
        draw_ribbon_poly(dark_pts, dark_r, dark_col, "AlphaOver")

        -- 3) 圆柱主中调绿
        for i = 0, steps do
            local t = i / steps
            local pt = body_pts[i + 1]
            local r = body_r[i + 1]
            local dx = hi_dx * (0.2 + 0.25 * math.sin(t * math.pi))
            safe_soft_dab(pt[1] + dx, pt[2], r, base_col, 0.55)
        end

        -- 4) 圆柱正面受光柔光带
        for i = 2, steps do
            local pt = body_pts[i + 1]
            local r = body_r[i + 1] * 0.65
            safe_soft_dab(pt[1] + hi_dx * 0.65, pt[2] - 1, r, hi_col, 0.15)
        end

        -- 5) 细柔反光脊（仅对有高光的触手画）
        if spec_col then
            for i = 16, steps - 1 do
                local pt = body_pts[i + 1]
                local r = body_r[i + 1] * 0.34
                safe_soft_dab(pt[1] + hi_dx * 0.85, pt[2] - 2, r, spec_col, 0.05)
            end
        end

        -- 6) 末端圆润球头 + 底部暗影 + 湿润小高光
        if tip_r and tip_r > 0 then
            safe_soft_dab(p3[1], p3[2] + 5, tip_r + 1, dark_col, 0.35)
            safe_soft_dab(p3[1] + hi_dx * 0.15, p3[2], tip_r, base_col, 0.50)
            safe_soft_dab(p3[1] + hi_dx * 0.35, p3[2] - 4, tip_r * 0.65, hi_col, 0.15)
            if spec_col then
                safe_soft_dab(p3[1] + hi_dx * 0.45, p3[2] - 7, tip_r * 0.36, spec_col, 0.05)
            end
        end
    end

    -- 触手之间深邃暗影底
    safe_soft_quad({ 124, 348 }, { 116, 386 }, { 104, 424 }, 8, 10, hex("#13220cdd"), 20, 0.1, "AlphaOver")
    safe_soft_quad({ 184, 354 }, { 184, 400 }, { 183, 446 }, 8, 11, hex("#14240ddd"), 22, 0.1, "AlphaOver")
    safe_soft_quad({ 246, 348 }, { 252, 386 }, { 264, 424 }, 8, 10, hex("#15250edd"), 20, 0.1, "AlphaOver")

    -- 外侧两条触手（1号与4号末端偏哑光、柔和弯入领口）
    -- 触手 1 左侧脸颊边缘微暗折痕
    safe_soft_quad({ 74, 326 }, { 66, 360 }, { 60, 394 }, 6, 7, hex("#203415aa"), 16, 0.1, "AlphaOver")
    draw_tentacle(
        { 102, 314 }, { 93, 356 }, { 84, 394 }, { 74, 422 },
        26, 16, 14,
        { base = "#55793e", dark = "#233817", hi = "#719756", spec = nil, hi_dx = 3 }
    )

    draw_tentacle(
        { 266, 314 }, { 272, 356 }, { 284, 396 }, { 297, 426 },
        25, 16, 14,
        { base = "#6b924f", dark = "#283f1a", hi = "#8db470", spec = nil, hi_dx = 3 }
    )

    -- 1-2 和 3-4 之间的锐利深绿窄缝（对齐实测 x=120, 245）
    safe_soft_quad({ 122, 354 }, { 119, 392 }, { 110, 430 }, 6, 8, hex("#14240ddd"), 20, 0.1, "AlphaOver")
    safe_soft_quad({ 245, 354 }, { 248, 392 }, { 258, 430 }, 6, 8, hex("#15250edd"), 20, 0.1, "AlphaOver")

    -- 中间两条主触手（2号末端自然收细略偏亮，3号最长圆润垂至 y~490）
    draw_tentacle(
        { 156, 312 }, { 153, 368 }, { 144, 424 }, { 128, 475 },
        30, 19, 18,
        { base = "#6c9551", dark = "#273f19", hi = "#92ba76", spec = "#b8d69e", hi_dx = 4 }
    )

    draw_tentacle(
        { 212, 312 }, { 214, 370 }, { 219, 432 }, { 228, 490 },
        31, 21, 20,
        { base = "#739c57", dark = "#29421a", hi = "#99c17c", spec = "#c4e0aa", hi_dx = 4 }
    )

    -- 触手 2 与 3 末端底部深影（立体悬浮感）
    safe_soft_dab(127, 490, 15, hex("#1d311388"), 0.05)
    safe_soft_dab(228, 504, 14, hex("#1b2e1299"), 0.05)

    -- 鼻梁下方与四条触手根部大面积无缝肉感融合
    safe_soft_dab(184, 304, 56, hex("#7ca761dd"), 0.05)
    safe_soft_dab(186, 286, 44, hex("#84af68cc"), 0.05)
    safe_soft_dab(146, 308, 38, hex("#6a924fcc"), 0.05)
    safe_soft_dab(222, 308, 38, hex("#7ca661cc"), 0.05)
    safe_soft_dab(106, 312, 32, hex("#577c40bb"), 0.05)
    safe_soft_dab(262, 312, 32, hex("#6e9552bb"), 0.05)

    -- 触手 2 与 3 之间深邃窄长的 V 形沟壑（从 y=362 向下）
    safe_soft_quad({ 184, 362 }, { 184, 406 }, { 183, 446 }, 5, 9, hex("#15260edd"), 20, 0.1, "AlphaOver")

    breakpoint("after_tentacles")
end)

-- =============================================================================
-- Layer 7: 卡通大白眼（精确尺寸 + 柔和边缘抗锯齿）
-- =============================================================================
layer("eyes", function()
    local function draw_eye(cx, cy, pupil_dx, pupil_dy, catch_dx, catch_dy)
        -- 眼眶外缘柔和环境光遮蔽（AO）
        safe_soft_dab(cx, cy + 2, 44, hex("#1b2e1177"), 0.25)

        with_offset(cx, cy, function()
            -- 粗黑描边（外圈半径 41 + 柔和抗锯齿过渡）
            with_brush({ color = hex("#0a0e09"), radius = 0, blend = "Replace" }, function()
                circle(0, 0, 41, true)
            end)
            with_brush({ color = hex("#18201566"), radius = 2, shape = "SoftCircle", hardness = 0.0, blend = "AlphaOver" }, function()
                circle(0, 0, 41, false)
            end)

            -- 纯净白眼白（半径 36）
            with_brush({ color = hex("#f4f5f0"), radius = 0, blend = "Replace" }, function()
                circle(0, 0, 36, true)
            end)

            -- 眼白边缘柔和抗锯齿与淡淡球面阴影
            with_brush({ color = hex("#b4bab055"), radius = 3, shape = "SoftCircle", hardness = 0.0, blend = "AlphaOver" }, function()
                circle(0, 0, 35, false)
            end)

            -- 大黑瞳孔（半径 18.5，精准对齐内聚视线）
            with_brush({ color = hex("#080a08"), radius = 0, blend = "Replace" }, function()
                circle(pupil_dx, pupil_dy, 18, true)
            end)
            with_brush({ color = hex("#0a0c0a88"), radius = 2, shape = "SoftCircle", hardness = 0.2, blend = "AlphaOver" }, function()
                circle(pupil_dx, pupil_dy, 18, false)
            end)

            -- 瞳孔内纯白圆形高光点（精准对齐实测内侧上方 (130, 218) / (241, 218)）
            with_brush({ color = hex("#ffffff"), radius = 0, blend = "Replace" }, function()
                circle(catch_dx, catch_dy, 5, true)
            end)
        end)
    end

    draw_eye(112, 226,  9, 1,  18, -8)
    draw_eye(259, 226, -9, 1, -18, -8)

    breakpoint("after_eyes")
end)

-- =============================================================================
-- Layer 8: 橘皮/橡胶颗粒皮肤质感（确定性 PRNG 多尺度凹凸纹理）
-- =============================================================================
layer("skin_texture", function()
    -- 1. 头部中尺度微起伏（营造橡胶面具的细腻橘皮肌理）
    for i = 1, 420 do
        local x = rand_range(16, 352)
        local y = rand_range(16, 344)
        if in_head_region(x, y, 8) then
            local r = math.floor(rand_range(2, 4))
            local a_d = math.floor(rand_range(14, 30))
            local a_l = math.floor(rand_range(14, 32))
            safe_soft_dab(x + 1, y + 1, r, rgba(34, 57, 21, a_d), 0.15)
            safe_soft_dab(x - 1, y - 1, r, rgba(212, 238, 188, a_l), 0.15)
        end
    end

    -- 1b. 额头与鼻梁处柔和短纹颗粒（模拟橡胶表皮轻微折纹，非生硬线条）
    for i = 1, 180 do
        local x = rand_range(65, 305)
        local y = rand_range(55, 315)
        if in_head_region(x, y, 10) then
            local dx = rand_range(3, 7)
            local dy = rand_range(-2, 2)
            safe_soft_dab(x, y, 2, rgba(32, 54, 20, 22), 0.15)
            safe_soft_dab(x + dx, y + dy, 2, rgba(32, 54, 20, 20), 0.15)
            safe_soft_dab(x, y - 2, 2, rgba(214, 240, 190, 22), 0.15)
            safe_soft_dab(x + dx, y + dy - 2, 2, rgba(214, 240, 190, 20), 0.15)
        end
    end

    -- 2. 头部细密橘皮凹凸颗粒（暗部小点 + 左上方偏移的亮部小点形成浮雕感）
    for i = 1, 1650 do
        local x = rand_range(10, 356)
        local y = rand_range(12, 350)
        if in_head_region(x, y, 5) then
            local r = (rand() < 0.70) and 1 or 2
            local dark_a = math.floor(rand_range(20, 46))
            local light_a = math.floor(rand_range(20, 48))
            if y < 115 then
                light_a = math.floor(light_a * 1.25)
            end
            safe_soft_dab(x + 1, y + 1, r, rgba(35, 59, 22, dark_a), 0.35)
            safe_soft_dab(x - 1, y - 1, r, rgba(216, 241, 194, light_a), 0.30)
        end
    end

    -- 3. 触手表面细颗粒（沿 4 条触手中心线撒点）
    local tentacle_curves = {
        { { 104, 314 }, { 93, 352 },  { 83, 388 },  { 71, 412 },  14 },
        { { 158, 312 }, { 155, 368 }, { 147, 424 }, { 130, 476 }, 17 },
        { { 210, 312 }, { 212, 370 }, { 219, 430 }, { 228, 488 }, 18 },
        { { 266, 314 }, { 274, 354 }, { 285, 392 }, { 298, 418 }, 14 },
    }
    for _, tc in ipairs(tentacle_curves) do
        for i = 1, 110 do
            local t = rand_range(0.05, 0.96)
            local pt = cubic_pt(tc[1], tc[2], tc[3], tc[4], t)
            local spread = tc[5] * lerp(1.0, 0.72, t)
            local x = pt[1] + rand_range(-spread, spread)
            local y = pt[2] + rand_range(-4, 4)
            safe_soft_dab(x + 1, y + 1, 1, rgba(35, 58, 22, math.floor(rand_range(18, 38))), 0.3)
            safe_soft_dab(x - 1, y - 1, 1, rgba(214, 240, 192, math.floor(rand_range(18, 42))), 0.3)
        end
    end

    breakpoint("after_texture")
end)

-- =============================================================================
-- Layer 9: 细节收尾（头顶湿润微高光、触手末端橡胶光泽、触手与衣领接触影）
-- =============================================================================
layer("final_polish", function()
    -- 头顶橡胶光泽微高光点
    safe_soft_dab(178, 34, 24, hex("#edf8e244"), 0.0)
    -- 触手 2 和 3 末端橡胶反光高光
    safe_soft_dab(133, 466, 11, hex("#e2f2d255"), 0.05)
    safe_soft_dab(231, 476, 12, hex("#e6f5d866"), 0.05)

    -- 触手 1 和 4 贴近衣领的微弱接触投影
    safe_soft_dab(68, 406, 14, hex("#1a2b1066"), 0.1)
    safe_soft_dab(304, 412, 14, hex("#1a2b1066"), 0.1)

    breakpoint("final")
end)
