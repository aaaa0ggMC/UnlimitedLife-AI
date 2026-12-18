# FLAGS.md

所有在项目中定义的编译期宏（FLAG）均须登记于此。常规自定义宏应仅为编译开关或默认配置值，禁止使用宏玩弄复杂文法。

## alib0

| 宏名 | 默认值 | 所属文件 | 说明 |
| --- | --- | --- | --- |
| `ALIB0_REPORT_OUTPUT_MODE` | `alib0::Reporter::Config::Always` | `include/alib0/error.h` | `Reporter` 在无宿主 `Error` 时的默认输出策略（`Skip` / `IfCritical` / `Always`） |
| `ALIB0_HAS_IO_URING` | `1`（Linux 检测到 `liburing` 时由 XMake 自动定义） | `xmake.lua` / `modules/alib0/io_context.cpp` | 启用 Linux `io_uring` 异步 I/O 后端（Android 默认关闭以规避 seccomp 拦截） |
| `ALIB0_HAS_SIMDJSON` | `1`（检测到 `simdjson.h` / `libsimdjson` 时由 XMake 自动定义） | `xmake.lua` / `modules/alib0/data_simdjson.cpp` | 启用 `alib0::data::SIMDJSON` 的 `simdjson` 向量化后端（未检测到时自动回退至 RapidJSON） |
| `ALIB0_HAS_ZLIB` | `1`（检测到 `zlib.h` / `libz` 时由 XMake 自动定义） | `xmake.lua` / `modules/alib0/io_archive.cpp` / `modules/alib0/io_zip.cpp` | 启用流式 Gzip 压缩和 ZIP/JAR 读取（含 CRC 校验） |
| `ALIB0_LOG_ENABLE_REFLECTION` | `0`（默认关闭） | `include/alib0/log/streamed_context.h` | 开启后 `StreamedContext` 对无 `SelfForward` 且无 `std::formatter` 的类型自动通过 C++26 `<meta>` 反射输出类 JSON 结构 |
| `ALIB0_TERMINATE_NO_STACKTRACE` | `0`（默认开启调用栈） | `include/alib0/terminate.h` | 设为 `1` 时禁用刻意终止（`panic*`）时的 `std::stacktrace::current()` 采集 |
| `ALIB0_TERMINATE_NO_OUTPUT` | `0`（默认输出） | `include/alib0/terminate.h` | 设为 `1` 时禁止 `panic*` 默认向 `stderr`（或自定义输出流）打印诊断信息 |
| `ALIB0_TERMINATE_USE_EXCEPTION` | `0`（默认 `std::abort()`） | `include/alib0/terminate.h` | 设为 `1` 时 `panic*` 默认改为抛出 `alib0::PanicException` 而非调用 `std::abort()` |
| `ALIB0_TERMINATE_SKIP_CPP_NATIVE` | `0`（默认保留） | `include/alib0/terminate.h` | 设为 `1` 时过滤 `simplify_stacktrace` 中包含 `c++` 路径的标准库内部栈帧 |
| `$cond(EXPR)` | `PanicCondition{bool(EXPR), #EXPR}` | `include/alib0/terminate.h` | 将条件表达式与其源码文本打包为 `PanicCondition`，供 `panic*_if` 自动嵌入 `Condition:` 诊断 |
| `$debug_cond(EXPR)` | Debug 同 `$cond`；Release 折叠为 `{false, {}}` | `include/alib0/terminate.h` | Debug 专用条件打包宏，`NDEBUG` 下完全跳过 `EXPR` 求值并零开销消除 |

## AGE0 GLSL

| 宏名 | 默认值 | 所属文件 | 说明 |
| --- | --- | --- | --- |
| `AGE0_ALBEDO_MAP` | 未定义 | `assets/age0/shaders/default_object.frag` | 编译带基础色纹理的变体，使用 set 0 binding 7 |
