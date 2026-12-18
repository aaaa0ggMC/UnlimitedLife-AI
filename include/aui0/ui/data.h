#pragma once

#include <alib0/data/kernel.h>

namespace aui0::ui {

    /// 可选节点数据挂载组件（基于 alib0::Data，按需 attach，不强塞进 BaseComponent）。
    struct DataComponent {
        alib0::Data data {};
    };

} // namespace aui0::ui
