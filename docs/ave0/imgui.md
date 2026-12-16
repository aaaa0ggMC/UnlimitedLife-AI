# ave0 可选 ImGui 支持指南（`ave0/extra/imgui.h`）

`include/ave0/extra/imgui.h` 是面向 `ave0` 引擎的 **Header-Only + `inline`** ImGui 适配层，采用**半自动集成**模式：

- **零污染核心 `ave0.so`**：不包含在 `<ave0/ave0.h>` 中，无头工具与不需要 UI 的目标零依赖。
- **规避 `.so` 双份 `GImGui` 雷区**：由于全部为 `inline` 函数，ImGui 后端代码与调用方可执行文件编译在同一模块内，确保全进程共享唯一一份 `GImGui` 全局上下文（同时每个 `ave0::imgui::Layer` 仍持有独立 `ImGuiContext*` 并自动切换，兼容多窗口）。
- **零侵入 `WindowBase` / `GlfwWindow`**：通过标准回调链式转发 + 一组 `fix_*` 辅助函数，解决 GLFW 光标锁定、输入穿透、Swapchain 重建与 sRGB 色彩空间等常见坑点。

---

## 1. XMake 配置

在需要使用 ImGui 的 target 中添加 `imgui` 包（`xmake.lua` 已全局声明 `add_requires("imgui", {configs = {glfw = true, vulkan = true}})`）：

```lua
target("my-app")
    set_kind("binary")
    add_deps("ave0", "alib0")
    add_packages("imgui")
    add_files("../examples/my-app/*.cpp")
target_end()
```

---

## 2. 最小接入示例

```cpp
#include <ave0/ave0.h>
#include <ave0/window/glfw_window.h>
#include <ave0/extra/imgui.h>

// 1. 正常创建 Window -> RenderProfile -> Renderer
ave0::GlfwWindow window;
window.create({ .title = "Demo", .width = 1280, .height = 720 });

ave0::ProfileSpec spec {};
spec.window = &window;
spec.swapchain.enable_depth = false; // 有无深度缓冲均可自动适配

ave0::RenderProfile profile;
profile.build(spec, rep);
ave0::Renderer renderer(profile);

// 2. 绑定 ImGuiLayer 到 RenderProfile
ave0::imgui::Layer imgui;
ave0::imgui::Config ui_cfg {};
ui_cfg.font_path = "assets/test_data/wqy-microhei.ttf"; // 可选中文字体
ui_cfg.ui_scale = 1.15f;
imgui.bind(profile, ui_cfg, rep);

// 3. 主循环
while (!window.should_close()) {
    window.poll_events();

    imgui.begin_frame();
    ImGui::Begin("Control");
    ImGui::Text("Hello ave0!");
    ImGui::End();
    imgui.end_frame();

    if (renderer.swapchain_dirty()) {
        const auto ext = window.framebuffer_size();
        if (!ext.empty() && renderer.recreate_if_dirty(ext)) {
            imgui.fix_swapchain_image_count(profile.swapchain().image_count());
        }
    }
    if (auto frame = renderer.acquire_frame()) {
        frame.begin(0.09f, 0.10f, 0.13f, 1.0f);
        // ... 绘制你的场景 ...
        imgui.render(frame.cmd());
        frame.end();
    }
}

// 4. 释放顺序：先销毁 ImGuiLayer，再销毁 Renderer / RenderProfile / Window
imgui.destroy();
```

---

## 3. 半自动 Fix 函数与避坑清单

### 3.1 光标锁定与 ImGui 抢鼠标（`CursorMode::Disabled`）

**现象**：类似 FPS / 3D 相机按 `M` 切到 `CursorMode::Disabled` 时，如果不做处理：
1. `ImGui_ImplGlfw_NewFrame()` 会把光标形状改回系统箭头；
2. 隐藏的光标移动时依然会悬停/误点背景里的 ImGui 控件；
3. 切回 `CursorMode::Normal` 的第一帧鼠标位置可能跳变。

**解法**：
- `Config::auto_sync_cursor_lock` 默认为 `true`，`imgui.begin_frame()` 会自动调用 `ave0::imgui::fix_cursor_lock(*window)`。
- 如果你想在切换 `CursorMode` 的瞬间立刻同步（而不是等到下一帧 `begin_frame()`），可以手动调用：

```cpp
window.set_cursor_mode(locked ? ave0::CursorMode::Disabled : ave0::CursorMode::Normal);
ave0::imgui::fix_cursor_lock(window);
```

### 3.2 输入穿透到 `ave0::Input`（拖滑块时场景跟着动）

**现象**：半自动模式默认 `install_callbacks = true`，ImGui 处理完鼠标/键盘后会链式转发给 `GlfwWindow`，事件仍会进入 `ave0::Input`。

**解法**：在消费 `ave0::Input` 更新相机或画布之前，加两行标准门卫：

```cpp
// 1. 抑制鼠标 delta 累积（防止拖 ImGui 控件时视角乱转）
ave0::imgui::fix_input_capture(input);

// 2. 按需跳过场景的鼠标 / 键盘逻辑
if (!imgui.want_capture_mouse()) {
    update_camera_mouse(input);
}
if (!imgui.want_capture_keyboard()) {
    update_camera_keyboard(input);
}
```

### 3.3 sRGB 纹理在 `ImGui::Image` 中发灰/偏浅

**现象**：Vulkan Swapchain 默认为 `VK_FORMAT_B8G8R8A8_SRGB`。若把 sRGB 字节按 `Format::R8G8B8A8Unorm` 上传并用 `ImGui::Image` 绘制，硬件会再次执行一次 sRGB 编码（双重 Gamma），画面明显发白。

**解法**：创建供 `ImGui::Image` 预览的纹理时，使用 `imgui.matched_texture_format()` 或 `ave0::imgui::fix_srgb_texture_format(profile.swapchain().format())`：

```cpp
const auto tex_fmt = imgui.matched_texture_format();
ave0::Image preview = ave0::Image::from_pixels(
    profile.device(), profile.upload_context(), pixels, tex_fmt
);
VkDescriptorSet ds = ave0::imgui::register_texture(sampler.handle(), preview.view());
// 销毁或重建前：
renderer.wait_idle();
ave0::imgui::unregister_texture(ds);
```

### 3.4 窗口 Resize / Swapchain 重建

推荐在 `AfterWindowFramebufferResizeEvent`（已内置防抖）中直接重建，并同步 ImGui 图像数：

```cpp
window.on<ave0::AfterWindowFramebufferResizeEvent>([&](const auto& ev) {
    if (ev.width == 0 || ev.height == 0) return;
    if (renderer.recreate_swapchain({ ev.width, ev.height })) {
        imgui.fix_swapchain_image_count(profile.swapchain().image_count());
    }
});
```

- 渲染前仍可用 `if (renderer.swapchain_dirty()) { renderer.recreate_if_dirty(fb); }` 兜底非 Resize 引起的 `VK_ERROR_OUT_OF_DATE_KHR`。
- `imgui.begin_frame()` 也会自动检测 `profile.swapchain().image_count()` 变化并同步 `ImGui_ImplVulkan_SetMinImageCount`。

### 3.5 高帧率下限频刷新 UI（`alib0::RateLimiter` + 复用 `ImDrawData`）

**现象**：在 MAILBOX / IMMEDIATE 呈现模式下，渲染循环可能跑出 1000+ FPS；如果每帧都重跑 `begin_frame()` / `build_ui()` / `end_frame()`，会白白浪费 CPU 布局开销，且性能曲线滚得太快看不清。

**解法**：用 `alib0::RateLimiter` 将 UI 重建限制在固定频率（如 60 Hz），未到刷新点时跳过 UI 构建，渲染 Pass 中直接调用 `imgui.render(frame.cmd())` 复用上一帧的 `ImDrawData`：

```cpp
alib0::RateLimiter ui_limiter(60.0);
bool ui_dirty = true; // 窗口 Resize 时置 true，保证立刻重算布局

while (!window.should_close()) {
    window.poll_events();

    if (ui_dirty || !imgui.has_draw_data() || ui_limiter.trig.test(false)) {
        ui_limiter.trig.reset(); // 防止卡顿后连续追赶多次重建 UI
        ui_dirty = false;
        imgui.begin_frame();
        build_ui();
        imgui.end_frame();
    }

    if (renderer.swapchain_dirty()) {
        const auto ext = window.framebuffer_size();
        if (!ext.empty() && renderer.recreate_if_dirty(ext)) {
            imgui.fix_swapchain_image_count(profile.swapchain().image_count());
            ui_dirty = true;
        }
    }
    if (auto frame = renderer.acquire_frame()) {
        frame.begin(0.09f, 0.10f, 0.13f, 1.0f);
        // ... 绘制场景 ...
        imgui.render(frame.cmd()); // 未重建 UI 的帧自动复用缓存的 ImDrawData
        frame.end();
    }
}
```

### 3.6 析构顺序（重要）

`Layer::destroy()` 需要调用 `vkDeviceWaitIdle` 与 `ImGui_ImplVulkan_Shutdown()` / `ImGui_ImplGlfw_Shutdown()`，因此 **`ave0::imgui::Layer` 的声明顺序必须在 `GlfwWindow`、`RenderProfile`、`Renderer` 之后**（确保先析构 `Layer`，再析构 Vulkan 设备与窗口），或在退出主循环后显式调用 `imgui.destroy()`。

### 3.7 Multi-Viewport 说明

`Config` 默认显式关闭 `ImGuiConfigFlags_ViewportsEnable`。多视口模式会让 ImGui 绕过 `ave0` 自行创建额外 GLFW 窗口与 Vulkan Swapchain，与引擎生命周期耦合较重，现阶段不建议开启。
