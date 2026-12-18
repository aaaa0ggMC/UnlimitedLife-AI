#pragma once

#include <aui0/layout/kernel.h>
#include <aui0/ui/ui_wrapper.h>

namespace aui0::layout {

    extern template class Engine<ui::UIWrapper>;

    using UIEngine = Engine<ui::UIWrapper>;
    using UINode = Node<ui::UIWrapper>;
    using UIChange = Change<ui::UIWrapper>;
    using UIPaintItem = PaintItem<ui::UIWrapper>;

} // namespace aui0::layout
