# FLAGS.md

所有在项目中定义的编译期宏（FLAG）均须登记于此。常规自定义宏应仅为编译开关或默认配置值，禁止使用宏玩弄复杂文法。

## alib0

| 宏名 | 默认值 | 所属文件 | 说明 |
| --- | --- | --- | --- |
| `ALIB0_REPORT_OUTPUT_MODE` | `alib0::Reporter::Config::Always` | `include/alib0/error.h` | `Reporter` 在无宿主 `Error` 时的默认输出策略（`Skip` / `IfCritical` / `Always`） |
