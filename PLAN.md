# 开发计划

## alib0 · IOContext 顺序流分页（已完成）

- [x] 给 `pages()` 增加按字节计的总读取上限 `maximum_count`，保留 `page_size` 作为单页上限。默认取计数类型的最大值，表示读到 EOF。有限值表示最多读取这么多字节，提前遇到 EOF 正常结束，零上限不发起读取。兼容现有 `pages(page_size, rep, mr)` 调用。
- [x] 顺序流无需预先调用 `size()`（新增 `IOBackend::Sequential` 与 `IOContext::from_stream()`）。每次最多请求一页且不超过剩余额度，短读时立即交付有效字节，按实际字节数推进。读取错误通过 `Reporter` 和 `failed()` 传播。
- [x] 保留内存和 mmap 的零拷贝，以及可定位文件的异步预取。顺序流按阻塞读取处理，避免预取越过上限或按整页大小推算下一次偏移。
- [x] 验证连续短读、提前 EOF、恰好达到上限、读错和跨页 DSL 事件。确认设置上限后，同一顺序流的后续字节仍可读取。

非阻塞流留到需要在帧循环里等待网络数据或同时处理多路连接时再评估。届时需区分暂时无数据和 EOF，并明确解析如何暂停与恢复。

## aui0 · 架构演进与细节打磨（已完成）

- [x] **`VulkanSubWindow` 嵌套子视口输入路由**：新增 `aui0::render::SubWindow` / `VulkanSubWindow`，基于 `ave0::EventDispatcher` 与 `WindowBinding` 实现局部坐标换算、焦点切换、模态隔离与失焦/解绑按键清理。
- [x] **Lua / C++ 数据驱动边界收敛**：新增 `ui.escape`、`ui.set_width_percent`、`ui.set_bg`，`aui0-admin` 排行榜改为结构化数据表驱动，消除引号/转义脆弱性与 C++ 硬编码 ID 协议。
- [x] **`aui0-admin` 热力图 CPU 增量更新**：拆分 `update_heatmap_cell`、`update_heatmap_detail` 与 `refresh_heatmap_all`，hover / 选中最多仅更新 2 格 + 详情面板。
- [x] **浮层与控件 P2 体验细节打磨**：
  - [x] `Tooltip` 改用绝对 deadline 时间戳避免首次 `tick(0.0)` 漏算；
  - [x] `ScrollView` 内半露锚点附着点按可见交集定位；
  - [x] `Select` 支持动态修改 `max_display_items` 并统一零选项鼠键打开行为；
  - [x] 极短滚动条（`bar_h <= 28px`）按比例最小滑块保留拖动行程；
  - [x] 超长单行文本使用倍增探测 + 二分查找加速命中与折行；
  - [x] `TextArea` 底部为右下角缩放手柄预留滚动条避让高度。
