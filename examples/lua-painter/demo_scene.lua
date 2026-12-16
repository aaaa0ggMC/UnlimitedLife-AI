-- =============================================================================
-- demo_scene.lua — Agent 友好分层 Lua 绘图示例
-- 演示：gradient_v / layer / with_offset / with_brush / hsv / hex /
--       cubic_bezier / polygon / flood_fill / Additive 发光叠加
-- =============================================================================

local W, H = 800, 500
local HW, HH = math.floor(W / 2), math.floor(H / 2)

-- 导入外部 Lua Stroke 插件（自动注册 CanvasObserver 并在子 ExecutionContext 中加载）
local sparkle = import_stroke("strokes/sparkle.lua")

-- 确定性 PRNG，保证每次运行画面完全可复现
local seed = 20261216
local function rand()
    seed = (seed * 1103515245 + 12345) % 2147483648
    return seed / 2147483648
end

-- 1. 夜空渐变背景（跨正负象限 [-400..+400] x [-250..+250]）
layer("sky", function()
    gradient_v(-HW, -HH, W, 340, hex("#0b1026"), hex("#262254"))
    -- 底部镜面湖水渐变
    gradient_v(-HW, 90, W, 160, hex("#161d3d"), hex("#090d1f"))
    breakpoint("after_sky")
end)

-- 2. 星空（随机微星 + 少量菱形亮星）
layer("stars", function()
    for i = 1, 140 do
        local x = math.floor(-HW + 15 + rand() * (W - 30))
        local y = math.floor(-HH + 15 + rand() * 230)
        local bright = math.floor(150 + rand() * 105)
        local is_big = (i % 14 == 0)
        with_brush({
            color = rgba(bright, bright, 255, 255),
            radius = is_big and 3 or 0,
            shape = is_big and "Diamond" or "Circle",
            blend = "Additive"
        }, function()
            stamp(x, y)
        end)
    end
end)

-- 3. 彩虹极光带（三次贝塞尔 + SoftCircle Additive 发光）
layer("aurora", function()
    local ribbons = {
        { hue = 165, y0 = -90,  y1 = -210, y2 = -45,  y3 = -165, r = 26, a = 0.11 },
        { hue = 205, y0 = -60,  y1 = -180, y2 = -130, y3 = -120, r = 22, a = 0.10 },
        { hue = 275, y0 = -35,  y1 = -150, y2 = -195, y3 = -85,  r = 20, a = 0.09 },
    }
    for _, rb in ipairs(ribbons) do
        with_brush({
            color = hsv(rb.hue, 0.85, 1.0, rb.a),
            radius = rb.r,
            shape = "SoftCircle",
            blend = "Additive",
            hardness = 0.05,
            spacing = 5.0
        }, function()
            cubic_bezier({ -380, rb.y0 }, { -140, rb.y1 }, { 130, rb.y2 }, { 380, rb.y3 })
        end)
    end
end)

-- 4. 满月与光晕（使用 with_offset 局部坐标原点）
layer("moon", function()
    with_offset(-245, -145, function()
        with_brush({
            color = hex("#ffebaf68"),
            radius = 82,
            shape = "SoftCircle",
            blend = "Additive",
            hardness = 0.0
        }, function()
            stamp(0, 0)
        end)

        with_brush({ color = hex("#fff8dc"), radius = 0, blend = "Replace" }, function()
            circle(0, 0, 34, true)
        end)
        -- 淡淡的环形山阴影
        with_brush({ color = hex("#e8dec055"), radius = 0, blend = "AlphaOver" }, function()
            circle(-10, -6, 8, true)
            circle(11, 8, 6, true)
            circle(4, -14, 4, true)
        end)
    end)
end)

-- 5. 远近山脉剪影（多边形填充）
layer("mountains", function()
    with_brush({ color = hex("#1f2852"), blend = "Replace" }, function()
        polygon({
            { -HW, 95 }, { -HW, 30 }, { -270, -45 }, { -145, 25 },
            { -25, -65 }, { 105, 20 }, { 235, -50 }, { HW, 35 }, { HW, 95 }
        }, true)
    end)

    with_brush({ color = hex("#131936"), blend = "Replace" }, function()
        polygon({
            { -HW, 95 }, { -HW, 65 }, { -210, 5 }, { -90, 60 },
            { 50, 15 }, { 185, 65 }, { 310, 10 }, { HW, 60 }, { HW, 95 }
        }, true)
    end)
end)

-- 6. 悬浮发光菱形水晶（演示闭区域容差 flood_fill 多色晶面）
layer("crystal", function()
    with_offset(0, -15, function()
        -- 柔光背景
        with_brush({
            color = hex("#4cd4ff58"),
            radius = 85,
            shape = "SoftCircle",
            blend = "Additive",
            hardness = 0.0
        }, function()
            stamp(0, 0)
        end)

        -- 晶格线框
        with_brush({ color = hex("#f0fbff"), radius = 1, shape = "Circle", blend = "Replace" }, function()
            line(0, -85, 58, 0)
            line(58, 0, 0, 85)
            line(0, 85, -58, 0)
            line(-58, 0, 0, -85)
            line(0, -85, 0, 85)
            line(-58, 0, 58, 0)
        end)
        breakpoint("crystal_wireframe")

        -- 四个晶面分别使用边界色填充（无视内部光晕/山脉渐变，严丝合缝填满尖角）
        local opts = { require_closed = true, boundary_color = hex("#f0fbff"), tolerance = 12 }
        flood_fill(-18, -24, hex("#55e6ff"), opts)
        flood_fill( 18, -24, hex("#2b99eb"), opts)
        flood_fill(-18,  24, hex("#8360fa"), opts)
        flood_fill( 18,  24, hex("#4c38c2"), opts)
        breakpoint("crystal_filled")
    end)
end)

-- 7. 湖面波光倒影与浮灯（HSV 暖色灯笼 + 水平水波）
layer("lake_lanterns", function()
    -- 水晶在湖面的微弱倒影
    with_brush({
        color = hex("#50c8ff26"),
        radius = 55,
        shape = "SoftCircle",
        blend = "Additive",
        hardness = 0.0
    }, function()
        stamp(0, 155)
    end)

    -- 5 盏漂浮暖色河灯 + 水波纹
    local lanterns = {
        { x = -230, y = 145, s = 1.0 },
        { x = -115, y = 175, s = 1.2 },
        { x =   75, y = 185, s = 1.1 },
        { x =  195, y = 150, s = 0.9 },
        { x =  295, y = 195, s = 1.3 },
    }
    for _, l in ipairs(lanterns) do
        with_offset(l.x, l.y, function()
            local r_glow = math.floor(28 * l.s)
            with_brush({
                color = hex("#ffaa3c50"),
                radius = r_glow,
                shape = "SoftCircle",
                blend = "Additive",
                hardness = 0.0
            }, function()
                stamp(0, 0)
            end)
            with_brush({ color = hex("#ffe082"), radius = 0, blend = "Replace" }, function()
                rect(-5, -8, 10, 13, true)
            end)
            with_brush({ color = hex("#ff9f43aa"), radius = 0, blend = "Additive" }, function()
                ellipse(0, 10, math.floor(14 * l.s), 3, false)
            end)
        end)
    end
end)

-- 8. 使用导入的外部 Lua Stroke 插件点缀水晶与夜空星芒
layer("sparkles", function()
    sparkle.draw(0, -100, { size = 22, halo = hex("#6be8ff55") })
    sparkle.draw(64, -15, { size = 14, halo = hex("#9d7cff44") })
    sparkle.draw(-64, -15, { size = 14, halo = hex("#5eeeff44") })
    sparkle.draw(-210, -170, { size = 12, halo = hex("#fff0b844") })
    breakpoint("after_lua_sparkles")
end)
