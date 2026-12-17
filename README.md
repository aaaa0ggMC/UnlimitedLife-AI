# UnlimitedLife-AI

总得要继续做下去而不是一直拖延,但是我感觉现在自己一个人探索的动力还是太低了...... 嗐,那就专门分出这个项目让AI写我来主导发展吧,也算是给自己找点事干以及找点方向花掉 Token.

## 构建

项目使用 GCC 16.2、C++26 和 XMake，启用反射与异常，关闭 RTTI。Linux 完整构建需要 Vulkan、GLFW、GLM、VMA、FreeType 和 Lua 5.4 等开发文件。XMake 管理 gtest、sol2、miniaudio 和 ImGui 等包。

```bash
xmake f -m release --layer=age0 --with_tests=y --with_examples=y
xmake build age0-window
xmake run age0-window
```

`layer` 选择最高层，自动包含下层。默认构建全部三层，并启用测试和示例。

| 最高层 | 提供的能力 | 新增依赖 |
| --- | --- | --- |
| `alib0` | 错误处理、日志、IO、数据、容器、ECS | 可选 io_uring、simdjson、zlib |
| `ave0` | Vulkan 资源、渲染、窗口、图像、字体 | Vulkan、GLFW（Linux）、GLM、VMA、FreeType |
| `age0` | 场景、模型、光照、音频 | miniaudio |

仅构建基础库时可以关闭测试和示例，跳过图形、音频、Lua 以及测试依赖。使用 Lua 相关公开头文件的应用仍需提供相应依赖。

```bash
xmake f -m release --layer=alib0 --with_tests=n --with_examples=n
xmake build alib0
```

XMake 会保留上次配置。恢复完整构建时重新执行第一组配置命令。切换分支或更新公开类型布局后，请重新编译依赖这些头文件的应用和共享库。

## 回归测试

```bash
for target in test_alib0 test_ave0 test_age0 test_age0_interop; do
    xmake build "$target" && xmake run "$target" || exit 1
done
```

离屏图形测试仍需可用的 Vulkan 设备。只验证不依赖设备的基础库时可单独运行 `test_alib0`。性能基准使用 `alib0/perf.h`，部分随单测运行，也可单独构建 `bench_io`、`bench_storage` 等目标。

## 运行时约定

- 实体句柄属于创建它的管理器。`clear()` 保留槽位并使旧句柄失效，`entity_count()` 表示存活数。场景重建或跨场景缓存还需要核对 `scene_id()`。
- `Scene::update(dt)` 依次执行普通系统、层级传播和 `add_post_transform_system` 注册的系统。各阶段内部按 `order` 稳定排序。回调保留可变捕获，在一次分发内增删系统只影响后续分发。
- `AudioEngine::attach_scene` 在层级传播后同步音频。手动调用 `sync_scene` 会主动更新层级，同一帧选择一种同步方式即可。删除音源、清空场景或销毁实体会释放绑定声道。需要跨实体播放的音效可直接由 AudioEngine 播放。
- `AudioVoiceId` 只在所属引擎内有效，不保证递增，不能用作播放顺序或持久化标识。请保留 `AudioVoice` 控制播放，声道被抢占、回收或 `stop_all()` 后旧对象失效，无法控制复用槽位的新声道。
- 非映射的按需音频流使用每个解码器至多 32 KiB 的读缓存，缓存未命中仍同步读取。对延迟敏感的短音效可选择 `Predecode`。
- 网格的顶点和索引共用一次上传批次。`staging_stats().total_uploads` 统计逻辑缓冲，`total_chunks` 统计实际提交的分片。通用图像上传支持紧密排列的非压缩核心颜色格式。

## AGE0 资源生命周期

`MeshId`、`MaterialId` 和 `TextureId` 是互不隐式转换的 64 位类型。用对应的 `kInvalid…Id` 或 `{}` 初始化。旧代码中直接赋整数的地方需要调整，依赖 AGE0 的程序需要重新编译。ID 仅属于创建它的 Context，存档和网络协议应保存资源名。

- `register_*` 可按名称拒绝冲突、自动改名或复用已有资源。`reload_*` 保留 ID 和原注册名，准备失败时保留原对象。`unload_*` 立即撤销名称和 ID，旧 ID 不能访问复用槽位。模型与实体共享注册表，销毁一个实例不会卸载共享资源。
- 主绘制与阴影绘制在录制时保留网格版本。物体管线和基础色纹理也跟随帧槽，在对应 fence 完成且槽位再次使用时回收，或在目标安全销毁时回收。无需在每次卸载时等待设备空闲。
- `material_snapshot(id)` 返回可跨帧持有的只读快照。旧接口 `get_material` 返回借用指针，替换或卸载后失效。实体显式挂载的 `MaterialParams` 优先，模型实例化时会生成该组件。移除它后，绘制会实时解析 `Renderable::material`。内置着色器使用基础色贴图的 RGB，缺失纹理时回退到纯色。
- 窗口应用先创建 RenderSurface，再上传资源。异步接口使用两个共享工作线程，最多排队 64 个任务。队列已满或加载失败时 future 返回无效 ID。调用方应保存 future 并在就绪后取值，避免阻塞帧循环。同一 ID 的并行重载按发布完成顺序生效，建议串行发起。销毁 Context 外壳不会取消已提交任务。
- `load_texture_file_async` 从文件加载，`load_texture_async` 接收拥有所有权的编码字节，`upload_mesh_async` 接收 CPU 网格。纹理先完整解码为 RGBA8，再分块上传，整张就绪后发布。再次传入已有 TextureId 可热重载。文件变化检测由应用负责。

```cpp
auto pending = ctx.load_texture_file_async("wood", "textures/wood.png");
// 在加载阶段等待，或在后续帧检查 future 是否就绪
auto wood = pending.get();
if (wood != age0::kInvalidTextureId) {
    age0::MaterialParams params;
    params.albedo_map = wood;
    target.draw_mesh(mesh, model_matrix, params);
}
```

Lua 适配器可选。包含 `<age0/lua_resources.h>` 后调用 `age0::bind_lua_resources(lua, ctx)`。脚本使用 `age0_find_resource("texture", "wood")` 获取字符串引用，未找到返回 nil。使用 `age0_resource_valid(ref)` 判断引用是否仍有效。适配器只弱引用 Context 状态。

修改内置片元着色器后需同时生成两个变体。

```sh
glslc -O assets/age0/shaders/default_object.frag -o assets/age0/shaders/default-object-frag.spv
glslc -O -DAGE0_ALBEDO_MAP assets/age0/shaders/default_object.frag -o assets/age0/shaders/textured-object-frag.spv
```
