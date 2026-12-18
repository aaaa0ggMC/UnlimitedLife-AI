# AGENTS.md

打造融合各类实验性想法的游戏引擎——未必最好，但求最棒。

## 架构依赖与解耦
- 上层需要通用能力时，先查找并复用 `ave0`（AVE）或 `alib0` 的现有接口。已有封装就直接使用，避免绕过 AVE 裸调 Vulkan，或在上层重复实现 `alib0` 已有的能力。
- 若底层缺少通用能力、现有接口无法满足需求，或需要绕过底层抽象，**优先暂停当前目标，记录检查点（checkpoint），主动与用户讨论架构**。检查点应写明当前目标、已完成的改动与验证、遇到的缺口及恢复工作的位置。
- 讨论时说明能力应归属哪一层、建议的接口及其对依赖关系和性能的影响。热路径优先采用可内联的零开销抽象。等用户确认方案后，再按约定补齐底层能力并继续上层任务。不要先在上层临时绕过，也不要擅自扩展 `ave0` 或 `alib0` 的 API。

## 规范
- 采用 Modern C++26（新特性以源码/文档为准），暂不使用 Modules
- 保持异常开启（`-fexceptions`，用于截获标准库异常如 `std::format_error` 及可选抛出），禁用 RTTI（`-fno-rtti`）
- 整个 `alib0`（AI Library 0）以 `alib0` 报错系统（`Error` / `Reporter`）为核心进行设计，各模块错误码枚举以 `Error<Module>` 命名（如 `ErrorLog`）便于补全
- 所有宏须登记在 `FLAGS.md`；常规自定义宏应为编译 FLAG，禁止玩弄复杂文法
- 所有公开 `concept` 与 `constexpr` 常量须登记在 `REGISTRY.md`，方便统一复查
- 所有 `std::atomic` 操作必须显式指定 `std::memory_order`
- 树/图/数据结构的遍历、解析、序列化与校验严禁递归，统一使用显式迭代栈以防深层嵌套爆栈
- 处理 C++26 `std::meta::exception` 时须套一层 `[]() consteval { try { ... } catch (const std::meta::exception&) { ... } }()`，确保在编译期捕获，禁止用 `constexpr` 以防静默退化到运行时
- 内部实现统一放入 `alib0::internal` 命名空间，公开日志等基础组件直接放在 `alib0` 命名空间
- 小函数放头文件 `inline`，非模板长函数放实现文件
- 测试规范：除正确性测试（`gtest`）外，还须包含性能基准测试（使用 `alib0/perf.h`）
- 派发给外部代码审查模型（如 `or-free/openai/gpt-6.3-astra`）的提示词规范：排查底层容器/C++ 正确性时，统一使用标准工程审查措辞（如“逻辑 Bug、边界条件、异常安全、可能导致程序异常终止/卡死/`std::terminate` 的问题”），避免使用“内存安全漏洞挖掘”“触发/复现路径”等易误触发安全拒答的词汇
- 勤 Commit

## 工具链
- GCC 16.2 · C++26 · XMake · Vulkan · gtest（测试）
- 可选：Android + Java/Kotlin

## 目录
- `include/`：头文件
- `modules/`：模块实现
- `thirdparty/`：第三方 submodule（常规依赖优先走 XMake）
- `licenses/`：主要依赖的开源协议（如 `toml++.txt`、`rapidjson.txt`）
- `xmake/`：XMake 构建配置
- `examples/`：示例程序
- `tests/`：测试程序
