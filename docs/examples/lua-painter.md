# lua-painter：Lua 分层绘图 DSL 示例

`examples/lua-painter/` 是一个"让 Agent / 人用 Lua 脚本像人类一样用画笔作画"的小工具：脚本发出的每一笔都会被 `StrokeTape` 录制，可以导出 PNG，也可以在 GUI 里逐笔回放、按断点暂停。

## 构建与运行

```bash
xmake build lua-painter

# 无头渲染为 PNG
xmake run lua-painter render -s examples/lua-painter/demo_scene.lua -o /tmp/out.png [--bg "#0a0e1c"] [-c]

# GUI 逐笔回放（-d 总时长秒，--pause-bp 遇 breakpoint 暂停）
xmake run lua-painter view -s examples/lua-painter/demo_scene.lua -d 4 --pause-bp

# 无头导出帧序列（用于 Agent 检查中间过程）
xmake run lua-painter view -s xxx.lua --headless --bp-only --frames-dir /tmp/frames
```

| 选项 | 说明 |
| :-- | :-- |
| `-s FILE` | Lua 脚本 |
| `-o PNG` | 输出路径 |
| `-b/--bg HEX` | 画布背景色，如 `#00000000` 透明 |
| `-c` | `render` 时只导出有内容的包围盒 |
| `--headless / --bp-only / --frames-dir / --max-frames` | `view` 无头导出相关 |

## 坐标系

- 画布无限，**允许负坐标**，原点为任意；`render` 默认导出完整画布，`-c` 导出包围盒。
- `with_offset(dx, dy, fn)` 在 `fn` 内整体平移局部坐标（可嵌套），适合画"部件"。

## DSL 速查

### 颜色
`rgb(r,g,b)` · `rgba(r,g,b,a)` · `hex("#rrggbb[aa]")` · `hsv(h°,s,v[,a])` · `palette.Red/...`。凡接受颜色处也可直接传 `{r,g,b,a}` 之类由 `decode_color_arg` 支持的形式。

### 笔刷（有状态）
```lua
brush{ color=hex("#5a8f4e"), radius=3, shape="Circle", blend="AlphaOver", hardness=0.8, spacing=1.0 }
color(c)  radius(n)  shape("Circle"|"Square"|"Diamond"|"SoftCircle")
blend("Replace"|"AlphaOver"|"Additive"|"Multiply")
with_brush({ ...补丁... }, function() ... end)   -- 作用域内临时换笔，结束自动恢复
```

### 绘图原语（均受 `with_offset` 与当前笔刷影响）
| 函数 | 说明 |
| :-- | :-- |
| `stamp(x,y)` / `dot(x,y)` | 盖章 / 单点 |
| `line(x0,y0,x1,y1)` | 用笔刷画线（粗细 = radius） |
| `rect(x,y,w,h[,filled])` `circle(cx,cy,r[,filled])` `ellipse(cx,cy,rx,ry[,filled])` | 基本图形 |
| `polyline(pts[,closed])` `polygon(pts[,filled])` | `pts = {{x,y},...}` |
| `quad_bezier(...)` `cubic_bezier(...)` | 贝塞尔曲线（模拟手绘弧线） |
| `flood_fill(x,y,color[,{tolerance=,require_closed=,blend=,boundary_color=}])` | **油漆桶**；返回 `{ok,status,pixels,cache_hit}`。先用线条围出封闭轮廓再填色，`require_closed=true` 时漏了会失败且不污染画布 |
| `fill_rect(x,y,w,h,color)` `gradient_v(x,y,w,h,top,bottom)` | 背景/渐变 |
| `get_pixel(x,y)` `set_pixel(x,y,c)` `load_image(path,ox,oy)` `canvas_bounds()` | 像素级工具，**仅供插件/调试使用，作画时请勿滥用** |

### 结构化与调试
```lua
layer("head", function() ... end)    -- 逻辑图层，统计每层调用数与耗时
breakpoint("label")  -- 或 bp("label")：view 模式可在此暂停
```

### 插件（Stroke）
```lua
local sparkle = import_stroke("strokes/sparkle.lua")   -- 相对脚本目录，在独立子上下文中加载
```
插件可导出 `on_dirty(rect, gen)` / `on_clear(gen)` / `on_destroyed()` 接收画布观察者事件。示例见 `strokes/sparkle.lua`、`strokes/bg_remover.lua`。

## 作画心法（"拟人笔法"）

1. **先构图后细节**：`layer` 按 背景 → 大色块轮廓 → 填色 → 阴影/高光 → 细节 依次排列，每层末尾放 `breakpoint`，便于回放检查。
2. **勾线 + 油漆桶**：用 `polyline/cubic_bezier` + 小笔刷勾出闭合轮廓，再 `flood_fill` 上色，而不是 `set_pixel` 逐点。
3. **用曲线而非折线**：头部、触手等有机形状用 `cubic_bezier`/`ellipse` 组合。
4. **笔刷分工**：硬圆勾线、`SoftCircle` + `AlphaOver` 做明暗过渡和高光、`Multiply` 做阴影。
5. **纹理**：用确定性 PRNG 撒少量 `stamp` 点模拟皮肤颗粒（保持可复现）。
6. **`with_offset`** 把眼睛等对称/重复部件写成函数，复用并平移。

## 示例脚本

- `demo_scene.lua`：夜空 + 极光 + 湖面，演示渐变、贝塞尔、发光叠加、油漆桶。
- `demo_bg_remove.lua`：`import_stroke` 调用纯 Lua 去背景插件。
- `octopus_astra.lua` / `octopus_subagent.lua`：纯画笔手绘章鱼人对比示例（分别由 GPT-6.3 Astra 与 Gemini 4 Neon 编写）。
