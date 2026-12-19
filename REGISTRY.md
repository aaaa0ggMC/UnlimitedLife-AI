# REGISTRY.md

统一登记 `alib0` 中所有公开的 `concept` 与 `constexpr` 常量，方便复查与维护（编译期宏 FLAG 见 `FLAGS.md`）。

## Concepts

| 名称 | 所属文件 | 约束说明 |
| --- | --- | --- |
| `aui0::ui::Numeric<T>` | `include/aui0/ui/widgets.h` | 去除 cvref 后为整数或浮点数，排除 bool |
| `aui0::ui::NativeComponent<C>` | `include/aui0/ui/component.h` | 原生组件，Props 可默认构造、复制、判等和无异常交换 |
| `alib0::IsValidBenchmarkFunction<T>` | `include/alib0/perf.h` | 要求 `t()` 可调用 |
| `alib0::IsLogTarget<T>` | `include/alib0/log/mod.h` | 派生自 `alib0::LogTarget` |
| `alib0::IsLogFilter<T>` | `include/alib0/log/mod.h` | 派生自 `alib0::LogFilter` |
| `alib0::IsLogMod<T>` | `include/alib0/log/mod.h` | `IsLogTarget<T> \|\| IsLogFilter<T>` |
| `alib0::StorageCleanable<T>` | `include/alib0/storage/common.h` | 要求 `t.cleanup()` 或遗留 `t.d_cleanup()` 可调用 |
| `alib0::StorageResettable<T, Args...>` | `include/alib0/storage/common.h` | 要求 `t.reset(args...)` 可调用 |
| `alib0::IsLogStringLike<T>` | `include/alib0/log/streamed_context.h` | 可转换为 `std::string_view` 且非 `std::nullptr_t` |
| `alib0::HasSelfForwardTrait<T, Context>` | `include/alib0/log/streamed_context.h` | 特化了 `alib0::LogSelfForward<T>` |
| `alib0::HasMemberSelfForward<T, Context>` | `include/alib0/log/streamed_context.h` | 提供 `t.self_forward(std::move(ctx))` |
| `alib0::CanSelfForward<T, Context>` | `include/alib0/log/streamed_context.h` | `HasSelfForwardTrait \|\| HasMemberSelfForward` |
| `alib0::IsStringLike<T>` | `include/alib0/internal/scalar_parse.h` | 可转换为 `std::string_view` 且非 `std::nullptr_t`（通用无模块依赖版本） |
| `alib0::IsDataStringLike<T>` | `include/alib0/data/value.h` | `IsStringLike<T>` 别名 |
| `alib0::IsDataValue<T>` | `include/alib0/data/value.h` | 整型 / 浮点 / `bool` / `IsDataStringLike` |
| `alib0::IsDataParser<T, DataT>` | `include/alib0/data/kernel.h` | 提供 `parse(string_view, DataT&[, Reporter])` |
| `alib0::IsDataDumper<T, DataT>` | `include/alib0/data/kernel.h` | 提供 `dump(pmr::string&, const DataT&[, Reporter])` |
| `alib0::IsDataPolicy<T, DataT>` | `include/alib0/data/kernel.h` | `IsDataParser && IsDataDumper` |
| `alib0::IsMergeFn<T, DataT>` | `include/alib0/data/kernel.h` | `fn(DataT&, const DataT&) -> MergeOperation` |
| `alib0::IsDiffFn<T, DataT>` | `include/alib0/data/kernel.h` | `fn(const DataT&, const DataT&) -> MergeOperation` |
| `alib0::IsPruneFn<T, DataT>` | `include/alib0/data/kernel.h` | `fn(const DataT&) -> bool` |
| `alib0::IsTransferMethod<M>` | `include/alib0/io.h` | `m.transfer(const Entry&, Entry&, Reporter) -> bool` |
| `alib0::IsAccessPolicy<P>` | `include/alib0/io.h` | `p.open(const Entry&, OpenMode, Reporter) -> IOContext` |
| `alib0::ecs::NeedCleanup<T>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `cleanup()` 清理钩子 |
| `alib0::ecs::NeedReset<T, Args...>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `reset(Args...)` 重置钩子 |
| `alib0::ecs::NeedBind<T>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `bind(Entity)` 绑定钩子 |
| `alib0::ecs::NeedSlotId<T>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `slot(std::size_t)` 槽位注入钩子 |
| `alib0::ecs::NeedDependency<T>` | `include/alib0/ecs/concepts.h` | 要求组件声明 `using Dependency = ComponentStack<...>` |
| `alib0::ecs::NeedBindDependency<T, Tup>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `bind_dep(Tup&)` 依赖注入钩子 |
| `alib0::ecs::NeedUpdate<T, Args...>` | `include/alib0/ecs/concepts.h` | 要求组件提供 `update(Args...)` 更新钩子 |
| `alib0::ecs::IsForEachCallable<Fn, CompT>` | `include/alib0/ecs/concepts.h` | 可调用 `fn(CompT&)` 或 `fn(Entity, CompT&)` |
| `alib0::co::CanUntil<T>` | `include/alib0/co.h` | 要求提供 `t.until() -> bool` 等待条件 |
| `alib0::co::IsTask<T>` | `include/alib0/co.h` | 可构造为 `co::Task` 或提供 `next()`/`should_next()` |
| `alib0::algo::IsForwardIterator<T>` | `include/alib0/algorithm/base.h` | `std::forward_iterator<T>` |
| `aui0::layout::HasMeasure<T>` | `include/aui0/layout/kernel.h` | 提供 `has_measure() const noexcept` 与 `measure(float) const noexcept -> Size` |
| `aui0::layout::HasOnLayout<T>` | `include/aui0/layout/kernel.h` | 提供 `on_layout(const Change<T>&) const noexcept` |
| `aui0::layout::HasOnDestroy<T>` | `include/aui0/layout/kernel.h` | 提供 `on_destroy(Node<T>*) noexcept` |
| `aui0::layout::HasOnAttach<T>` | `include/aui0/layout/kernel.h` | 提供 `on_attach(Node<T>*) -> bool`（失败回滚） |
| `aui0::layout::LayoutPayload<T>` | `include/aui0/layout/kernel.h` | `std::move_constructible<T>` |
| `alib0::algo::IsBidirectionalIterator<T>` | `include/alib0/algorithm/base.h` | `std::bidirectional_iterator<T>` |
| `alib0::algo::IsRandomAccessIterator<T>` | `include/alib0/algorithm/base.h` | `std::random_access_iterator<T>` |
| `alib0::algo::IsContiguousIterator<T>` | `include/alib0/algorithm/base.h` | `std::contiguous_iterator<T>` |
| `alib0::algo::IsCompareFn<Fn, Elem>` | `include/alib0/algorithm/base.h` | 要求 `comp(a, b) -> bool` |
| `alib0::algo::IsSwapHook<Fn>` | `include/alib0/algorithm/base.h` | `nullptr_t` 或 `hook(size_t, size_t)` |
| `alib0::algo::IsComparableIterators<It1, It2>` | `include/alib0/algorithm/base.h` | 解引用元素支持 `==` 与 `!=` |
| `alib0::IsRouterJudge<Fn>` | `include/alib0/router.h` | `nullptr_t`、`fn(TokenStream&)` 或 `fn(RouterNodeId, TokenStream&)` |
| `alib0::IsRouterRoamer<Fn>` | `include/alib0/router.h` | `nullptr_t` 或 `fn(TokenStream&)` |
| `alib0::IsCommandHandler<Fn>` | `include/alib0/command.h` | `fn(const CommandContext&) -> CommandResult \| void` |
| `alib0::IsCommandStructHandler<Fn, OptsT>` | `include/alib0/command.h` | `fn(const CommandContext&, OptsT&&) -> CommandResult \| void`（兼容 `const OptsT&` / `OptsT&&` / 按值） |
| `alib0::eval::IsValueType<T>` | `include/alib0/eval/kernel.h` | 可求值标量类型：支持默认构造、拷贝与移动赋值 |
| `alib0::eval::IsEvalNextValueFn<Fn, ValueType>` | `include/alib0/eval/kernel.h` | `fn(ValueType&, const ValueType&, const ValueType&) -> bool` |
| `alib0::eval::math::IsMathValueType<T>` | `include/alib0/eval/standard_math.h` | 支持四则、比较与 `MathTraits<T>` 的标量数值类型（兼容内置数值与自定义 BCD/定点数） |
| `ave0::Std140Compatible<T>` | `include/ave0/reflect/layout.h` | 编译期 C++26 `<meta>` 校验结构体严格满足 GLSL `std140` 布局 |
| `ave0::Std430Compatible<T>` | `include/ave0/reflect/layout.h` | 编译期 C++26 `<meta>` 校验结构体严格满足 GLSL `std430` 布局 |
| `ave0::WindowEvent<E>` | `include/ave0/window/event.h` | 具静态 `EventType type` 与 `bool handled` 字段的窗口事件类型 |
| `ave0::VkBitmaskEnum<E>` | `include/ave0/core/vk_enums.h` | 强类型 Vulkan 位掩码枚举约束（自动启用 `\|`、`&`、`^`、`~`、`has_flag`、`any_flag`） |
| `alib0::lua::ReflectedEnum<T>` | `include/alib0/lua/reflect_meta.h` | 可通过 C++26 `<meta>` 静态反射的枚举类型 |
| `alib0::lua::ReflectedStruct<T>` | `include/alib0/lua/reflect_meta.h` | 可通过 C++26 `<meta>` 静态反射的 C++ 结构体/类（排除基础类型、容器、字符串、可调用对象与 Lua 句柄） |
| `alib0::lua::LuaPushable<T>` | `include/alib0/lua/codec.h` | 支持通过 `Codec<T>::push` 压入 Lua 栈的类型 |
| `alib0::lua::LuaReadable<T>` | `include/alib0/lua/codec.h` | 支持通过 `Codec<T>::read` 从 Lua 栈解码的类型 |
| `age0::SurfaceEvent<E>` | `include/age0/event.h` | 具静态 `age0::EventType type` 与 `bool handled` 字段的 AGE0 表面事件类型 |
| `age0::Drawable<T, TargetT>` | `include/age0/render_types.h` | 支持 `obj.draw(target)` 零虚函数双分发的可绘制对象类型 |

## Constexpr Constants

| 名称 | 值 | 所属文件 | 说明 |
| --- | --- | --- | --- |
| `alib0::error_reserve_size` | `256` | `include/alib0/error.h` | `Error::records` 默认预留槽位数 |
| `alib0::error_success` | `0` | `include/alib0/error.h` | 约定成功错误码 |
| `alib0::error_failed_format_message` | `"[!FORMAT FAILED!]"` | `include/alib0/error.h` | 格式化失败兜底文案 |
| `alib0::error_no_message` | `"<no message>"` | `include/alib0/error.h` | 无消息时的占位文案 |
| `alib0::error_fmt` | 多行模板 | `include/alib0/error.h` | 无宿主错误输出格式模板 |
| `alib0::error_st_skip` | `2` | `include/alib0/error.h` | 默认跳过内部栈帧层数 |
| `alib0::warm_up_time_ms` | `100` | `include/alib0/perf.h` | 基准测试默认热身时长（ms） |
| `alib0::log_date_str_reserve` | `32` | `include/alib0/log/record.h` | 日期缓冲预留大小 |
| `alib0::log_compose_str_reserve` | `1024` | `include/alib0/log/record.h` | 合成日志行缓冲预留大小 |
| `alib0::log_rotate_default_fmt` | `"log_{1}.txt"` | `include/alib0/log/targets.h` | 轮转文件默认命名模板 |
| `alib0::log_rotate_default_size` | `4 MiB` | `include/alib0/log/targets.h` | 轮转文件默认大小上限 |
| `alib0::log_redact_default_mask` | `"[REDACTED]"` | `include/alib0/log/filters.h` | 敏感信息脱敏默认替换文案 |
| `alib0::BitSet::bits_per_word` | `64` | `include/alib0/storage/bitset.h` | 位图单字位数 |
| `alib0::BitSet::word_shift` | `6` | `include/alib0/storage/bitset.h` | `log2(bits_per_word)` |
| `alib0::BitSet::bit_mask` | `63` | `include/alib0/storage/bitset.h` | 单字内位掩码 |
| `alib0::internal::AppendOnlyPtrArray::kChunkBits` | `4` | `include/alib0/log/system.h` | 分段指针数组块大小对数（16/块） |
| `alib0::internal::AppendOnlyPtrArray::kMaxChunks` | `32` | `include/alib0/log/system.h` | 最大块数（上限 512 项） |
| `alib0::internal::ChunkedSlotStorage::kChunkBits` | `8` | `include/alib0/storage/slot_pool.h` | 稳定地址槽位池单块大小对数（256/块） |
| `alib0::internal::ChunkedSlotStorage::kMaxChunks` | `1024` | `include/alib0/storage/slot_pool.h` | 稳定地址槽位池最大块数（上限 262,144 槽位） |
| `alib0::internal::HiveBlock::kBitsPerWord` | `64` | `include/alib0/storage/hive.h` | Hive 位图单字位数 |
| `alib0::internal::HiveBlock::kWordShift` | `6` | `include/alib0/storage/hive.h` | `log2(kBitsPerWord)` |
| `alib0::io_path_sep` | `'/'` 或 `'\\'` | `include/alib0/io.h` | 平台路径分隔符 |
| `alib0::io_default_queue_depth` | `64` | `include/alib0/io/context.h` | `IOContext` 异步队列默认深度 |
| `alib0::io_default_page_size` | `64 KiB` | `include/alib0/io/context.h` | `IOContext` 分页迭代默认页大小 |
| `alib0::io_mixed_async_threshold` | `256 KiB` | `include/alib0/io/context.h` | `IOBackend::Mixed` 切换至异步后端的文件大小阈值 |
| `alib0::io_current_offset` | `~std::uint64_t{0}` | `include/alib0/io/context.h` | 读写偏移哨兵，表示沿用并推进顺序游标 |
| `alib0::IORequest::invalid_slot` | `~std::uint32_t{0}` | `include/alib0/io/context.h` | 无效异步请求槽位哨兵 |
| `alib0::log_reflect_max_depth` | `16` | `include/alib0/log/streamed_reflect.inl` | `StreamedContext` 反射递归输出最大深度保护 |
| `alib0::data_value_compare_epsilon` | `1e-12` | `include/alib0/data/value.h` | `Data` 标量浮点比较默认容差 |
| `alib0::data_array_auto_expand` | `4` | `include/alib0/data/kernel.h` | `DataArray` 下标访问允许的自动扩展步长 |
| `alib0::BasicData::object_hive_options` | `{1, 16, true, 8}` | `include/alib0/data/kernel.h` | `DataObject` 底层 `Hive` 编译期策略（首块 8 槽） |
| `alib0::internal::BufferedDumpSink::kFlushThreshold` | `16 KiB` | `include/alib0/io/stream_reader.h` | 流式 Dumper 写盘刷新缓冲阈值 |
| `alib0::data_schema_self_key` | `"$alib0_self"` | `include/alib0/data/validator.h` | Validator Schema 对象自约束键名 |
| `alib0::data_schema_list_key` | `"$alib0_list"` | `include/alib0/data/validator.h` | Validator Schema 同质列表标记 |
| `alib0::data_schema_tuple_key` | `"$alib0_tuple"` | `include/alib0/data/validator.h` | Validator Schema 定长位置元组标记 |
| `alib0::Validator::schema_hive_options` | `{1, 16, true, 16}` | `include/alib0/data/validator.h` | 动态 `Validator` 的 `Hive<SchemaNode>` 池策略（首块 16 槽） |
| `alib0::attr::skip` / `skip_serialize` / `skip_deserialize` / `skip_schema` | `Scope` 位掩码 | `include/alib0/attributes.h` | C++26 通用反射跳过注解标签 |
| `alib0::attr::optional` / `required` | Tag | `include/alib0/attributes.h` | C++26 通用反射零括号标签注解 |
| `alib0::attr::override_conflict` / `strict` / `omit_empty` | Tag | `include/alib0/data/attributes.h` | Data/Validator 反射零括号标签注解 |
| `alib0::schema_v<T>` | `std::string_view` | `include/alib0/data/reflect.h` | 编译期 `consteval` 生成并冻结至只读段的紧凑 JSON Schema 字符串 |
| `alib0::compiled_schema_v<T>` | `StaticSchema` | `include/alib0/data/reflect.h` | 编译期 `consteval` 预编译并冻结至只读段的 Validator 静态 Schema 树 |
| `alib0::ecs::ecs_hive_options` | `{1, 64, true, 0}` | `include/alib0/ecs/component_pool.h` | ECS 组件池 `Hive` 块策略（64 起跳，最大 4096 槽/块） |
| `alib0::ecs::ecs_sparse_page_shift` | `12` | `include/alib0/ecs/component_pool.h` | ECS 分页稀疏索引页大小对数（4096 槽/页） |
| `alib0::algo::algo_search_npos` | `size_t::max()` | `include/alib0/algorithm/base.h` | 搜索未命中哨兵索引 |
| `alib0::algo::algo_quick_insertion_threshold` | `16` | `include/alib0/algorithm/base.h` | 内省快排切换至插入排序的小区间阈值 |
| `alib0::router_invalid_node` | `uint32_t::max()` | `include/alib0/router.h` | 无效路由节点 ID 哨兵 |
| `alib0::router_root_node` | `0` | `include/alib0/router.h` | 路由树根节点 ID |
| `alib0::router_empty_dispatcher` | `0` | `include/alib0/router.h` | 未绑定/默认路由分发器 ID |
| `alib0::router_default_match_settings` | `RouterMatchSettings{}` | `include/alib0/router.h` | `Router::match` 默认编译期 NTTP 匹配开关 |
| `alib0::command_ok_code` | `0` | `include/alib0/command.h` | `CommandResult` 默认成功退出码 |
| `alib0::command_error_code` | `1` | `include/alib0/command.h` | `CommandResult` 默认错误退出码 |
| `alib0::command_handler_id_base` | `1` | `include/alib0/command.h` | `Command` 处理器分发器 ID 起始基准（1-based） |
| `alib0::command_help_color_category` | `0` | `include/alib0/command.h` | `Command::help` 使用的 Console 颜色标签分类 ID |
| `alib0::command_short_opt_none` | `'\0'` | `include/alib0/command.h` | 无短选项哨兵字符 |
| `alib0::command_long_opt_prefix` | `"--"` | `include/alib0/command.h` | 长选项前缀 |
| `alib0::command_short_opt_prefix` | `"-"` | `include/alib0/command.h` | 短选项前缀 |
| `alib0::command_opt_terminator` | `"--"` | `include/alib0/command.h` | 选项解析终止分隔符 |
| `alib0::command_opt_kv_sep` | `"="` | `include/alib0/command.h` | 选项键值分隔符 |
| `alib0::eval::eval_invalid_id` | `0` | `include/alib0/eval/kernel.h` | 无效符号或运算符 ID 哨兵 |
| `alib0::eval::eval_id_base` | `1` | `include/alib0/eval/kernel.h` | 有效符号与运算符 ID 起始基准（1-based） |
| `alib0::eval::eval_cacheline_auto_expand` | `4` | `include/alib0/eval/kernel.h` | `CacheLine` 默认自动扩容预留余量 |
| `alib0::eval::eval_invalid_slot` | `uint32_t::max()` | `include/alib0/eval/kernel.h` | 无效缓存槽位哨兵 |
| `alib0::eval::math::op_add` .. `op_clamp` | `1` .. `27` | `include/alib0/eval/standard_math.h` | 标准数学引擎预置固定运算符 ID |
| `alib0::eval::math::math_pi` / `math_e` / `math_tau` | `π` / `e` / `2π` | `include/alib0/eval/standard_math.h` | 标准数学内置常量 |
| `alib0::eval::math::eval_math_simd_threshold` | `8` | `include/alib0/eval/standard_math.h` | 触发 C++26 `<simd>` 向量归约的最小操作数阈值 |
| `alib0::eval::adv::op_add` .. `op_make_vec` | `1` .. `36` | `include/alib0/eval/advanced_math.h` | 高级张量/复数数学引擎预置固定运算符 ID |
| `alib0::eval::adv::adv_math_pivot_epsilon` | `1e-12` | `include/alib0/eval/advanced_math.h` | 矩阵主元奇异判定与复数虚部零判定容差 |
| `alib0::eval::adv::adv_math_default_max_den` | `1'000'000` | `include/alib0/eval/advanced_math.h` | 连分数倒推分式默认最大分母上限 |
| `alib0::eval::adv::adv_math_fraction_tol` | `1e-12` | `include/alib0/eval/advanced_math.h` | 连分数倒推分式默认精确误差容差 |
| `alib0::eval::adv::adv_math_fraction_max_iter` | `64` | `include/alib0/eval/advanced_math.h` | 连分数展开最大迭代步数 |
| `ave0::ave0_vk_1_0` .. `ave0::ave0_vk_1_4` | `ApiVersion{0,1,0..4,0}` | `include/ave0/core/vk_info.h` | Vulkan 1.0–1.4 标准 API 版本常量 |
| `ave0::ave0_validation_layer_name` | `"VK_LAYER_KHRONOS_validation"` | `include/ave0/core/vk_info.h` | Khronos 标准校验层名称常量 |
| `ave0::ave0_max_vertex_locations` | `64` | `include/ave0/reflect/vertex.h` | 顶点属性 Location 位图检查上限 |
| `ave0::ave0_render_build_stage_order` | 16 阶段 `std::array` | `include/ave0/profile/report.h` | `RenderProfile` 标准构建流水线阶段顺序表（11 常驻 + 5 Swapchain 依赖） |
| `ave0::ave0_fps_histogram_buckets` | `6` | `include/ave0/profile/fps_detective.h` | `FPSResult` 帧时间直方图桶数 |
| `ave0::ave0_stutter_mild_ratio` / `ave0_stutter_mild_jitter_ms` / `ave0_stutter_hard_ratio` | `1.5` / `4.0` / `2.5` | `include/ave0/profile/fps_detective.h` | 卡顿双判据默认阈值 |
| `ave0::ave0_gpu_score_discrete` .. `ave0_gpu_score_dedicated_transfer` | `10000` / `2000` / `500` / `200` / `200` | `include/ave0/render/physical_device.h` | 物理设备默认评分权重常量 |
| `ave0::ave0_default_swapchain_image_count` | `3` | `include/ave0/render/swapchain.h` | 交换链默认三缓冲帧数 |
| `ave0::ave0_default_frames_in_flight` | `2` | `include/ave0/render/sync_objects.h` | 默认最大同时在飞帧数 |
| `ave0::ave0_max_key_code` | `512` | `include/ave0/window/input.h` | 跨平台键盘状态机支持的最大键码上限 |
| `ave0::ave0_max_mouse_buttons` | `8` | `include/ave0/window/input.h` | 跨平台鼠标按键状态机支持的最大按键数 |
| `ave0::ave0_event_type_count` | `10` | `include/ave0/window/event.h` | 窗口事件类型枚举数量 |
| `ave0::ave0_default_resize_debounce_ms` | `80` | `include/ave0/window/window_base.h` | 帧缓冲 Resize 防抖默认延迟（毫秒） |
| `ave0::is_std140_compatible_v<T>` / `is_std430_compatible_v<T>` | `bool` | `include/ave0/reflect/layout.h` | 编译期 GLSL `std140` / `std430` 布局兼容性常量模板 |
| `alib0::panic_fmt` | 多行模板 `string_view` | `include/alib0/terminate.h` | `panic*` 刻意终止时的默认格式化诊断输出模板 |
| `alib0::panic_st_skip` | `2` | `include/alib0/terminate.h` | `panic*` 采集调用栈时默认跳过的内部包装帧数 |
| `ave0::is_vk_bitmask_enum_v<E>` | `bool` | `include/ave0/core/vk_enums.h` | 标记强类型枚举启用 Vulkan 位掩码运算符的特化常量模板 |
| `alib0::FlatMap::kCtrlEmpty` / `kCtrlDeleted` / `kCtrlOccupiedBit` / `kMinCapacity` | `0x00` / `0x01` / `0x80` / `8` | `include/alib0/storage/flat_map.h` | `FlatMap` 开放寻址控制字节标记与最小非空容量 |
| `alib0::sparse_grid_default_hive_options` | `{1, 16, true, 16}` | `include/alib0/storage/sparse_grid.h` | `SparseGrid2D` 底层 `Hive` 默认块策略（首块 16 槽） |
| `alib0::is_stable_address_v<Container>` | `bool` | `include/alib0/storage/common.h` | 容器元素地址稳定性特征常量模板（`Hive` 为 `true`，`vector` 为 `false`） |
| `alib0::hash_map_default_hive_options` | `{1, 32, true, 16}` | `include/alib0/storage/hash_map.h` | `HashMap` 默认 `Hive` 元素容器块策略（首块 16 槽） |
| `alib0::lua::lua_is_luajit` / `lua_version_num` | `bool` / `LUA_VERSION_NUM` | `include/alib0/lua/compat.h` | Lua 运行时后端编译期探测常量（兼顾 Lua 5.4 与 LuaJIT） |
| `alib0::lua::lua_default_max_depth` | `64` | `include/alib0/lua/compat.h` | Lua 嵌套表/容器/Data 互转默认最大深度（防循环引用与栈溢出） |
| `alib0::lua::readonly` | `ReadonlyTag` | `include/alib0/lua/compat.h` | C++26 反射只读字段注解标签（Usertype 拦截写入，亦被 `sol_lua.h` 复用） |
| `alib0::lua::nil` | `NilTag` | `include/alib0/lua/compat.h` | Lua `nil` 哨兵标签常量 |
| `ave0::ave0_default_acquire_timeout_ns` | `1'000'000'000ULL` | `include/ave0/render/sync_objects.h` | `SyncObjects` / `Renderer::acquire_frame` 默认等待超时（1 秒） |
| `alib0::StringPool::kMinBucketCount` | `16` | `include/alib0/storage/string_pool.h` | `StringPool` 最小哈希桶数量（2 的幂） |
| `ave0::kInvalidFontId` | `0xFFFFu` | `include/ave0/text/types.h` | 无效字体索引哨兵值 |
| `age0::age0_event_type_count` | `10` | `include/age0/event.h` | AGE0 窗口与输入事件种类数量 |
| `age0::age0_max_key_code` | `512` | `include/age0/input.h` | AGE0 键盘状态机支持的最大键码上限 |
| `age0::age0_max_mouse_buttons` | `8` | `include/age0/input.h` | AGE0 鼠标按键状态机支持的最大按键数 |
| `age0::age0_max_touch_points` | `10` | `include/age0/input.h` | AGE0 同步追踪的最大多点触控数量 |
| `age0::age0_default_resize_debounce_ms` | `80` | `include/age0/render_surface.h` | AGE0 帧缓冲 Resize 防抖默认延迟（毫秒） |
| `age0::age0_default_frames_in_flight` | `2` | `include/age0/render_surface.h` | AGE0 默认最大同时在飞帧数 |
| `age0::kInvalidMeshId` / `kInvalidMaterialId` / `kInvalidTextureId` / `kInvalidShaderId` | `0` | `include/age0/render_types.h` | AGE0 无效网格/材质/纹理/着色器句柄哨兵常量 |
| `age0::kInvalidFontId` | `0xFFFFu` | `include/age0/text.h` | AGE0 无效字体索引哨兵常量 |
| `age0::age0_text_backend_count` | `4` | `include/age0/text.h` | AGE0 内置文字渲染后端数量 |
| `age0::age0_max_local_lights` | `1024` | `include/age0/render_types.h` | AGE0 Clustered Forward+ 光照管线单帧最大局部光源数（SSBO 点光源+聚光灯） |
| `age0::age0_cluster_dim_x` / `dim_y` / `dim_z` / `total_count` / `max_lights_per_cluster` | `16` / `9` / `24` / `3456` / `64` | `include/age0/render_types.h` | AGE0 视锥 3D Cluster 网格维度与单簇最大局部光源索引数（兼容 Froxel 体积雾复用） |
| `age0::age0_shadow_atlas_size` / `grid` / `max_tiles` | `2048` / `4` / `16` | `include/age0/render_types.h` | AGE0 Cached Time-Sliced Shadow Atlas 纹理尺寸（2048×2048）与 4×4 分块数 |
| `age0::age0_max_materials_per_frame` | `2048` | `include/age0/render_types.h` | AGE0 单帧每物体材质 SSBO 最大容量 |
| `age0::kBuiltinObjectShaderId` / `kBuiltinTextShaderId` | `1` / `2` | `include/age0/context.h` | AGE0 内置 3D 物体与文字着色器 ID（供 PipelineCache 按 `(ShaderId, ResolvedSpec)` 索引与钩子覆写） |
| `age0::kInvalidAudioClipId` / `kInvalidAudioBusId` / `kInvalidAudioVoiceId` | `0` | `include/age0/audio/types.h` | AGE0 无效音频剪辑/总线/声道句柄哨兵常量 |
| `age0::kMasterBusId` .. `kAmbientBusId` | `1` .. `6` | `include/age0/audio/types.h` | AGE0 内置默认混音总线 ID（Master / Music / Sfx / Ui / Voice / Ambient） |
| `age0::age0_audio_default_sample_rate` / `channels` / `max_voices` / `max_listeners` | `48000` / `2` / `64` / `4` | `include/age0/audio/types.h` | AGE0 音频引擎默认采样率、声道数、并发声道上限与最大 3D 监听器数 |
| `age0::age0_audio_auto_predecode_threshold` | `256 KiB` | `include/age0/audio/types.h` | `AudioDecodeMode::Auto` 自动切换预解码与按需流式解码的文件大小阈值 |
| `aui0::layout::Engine<T>::hive_options` | `{1, 64, true, 16}` | `include/aui0/layout/kernel.h` | `aui0` 布局节点 `Hive` 块策略（空块回收、首块 16 槽） |
