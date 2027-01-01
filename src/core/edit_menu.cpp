// The editing context menu TextEdit and TextField share.
#include "edit_menu.hpp"

#include <utility>

#include "overlay.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/own_menu_item.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"

namespace wb::detail {

void addEditItems(Menu& m, const EditMenuState& state, const std::function<void(EditCommand)>& run) {
    const auto add = [&](StringId label, Key k, EditCommand c, bool on, bool shift = false) {
        OwnMenuItem::add(m, label, [run, c] { run(c); }, Shortcut{.key = k, .primary = true, .shift = shift})
            .setEnabled(on);
    };
    if (state.editable) {
        add(StringId::EditMenuUndo, Key::Z, EditCommand::Undo, state.undo);
        add(StringId::EditMenuRedo, Key::Z, EditCommand::Redo, state.redo, true);
        m.addSeparator();
        add(StringId::EditMenuCut, Key::X, EditCommand::Cut, state.cut);
    }
    add(StringId::EditMenuCopy, Key::C, EditCommand::Copy, state.copy);
    if (state.editable) add(StringId::EditMenuPaste, Key::V, EditCommand::Paste, state.paste);
    m.addSeparator();
    add(StringId::EditMenuSelectAll, Key::A, EditCommand::SelectAll, state.selectAll);
}

bool clipboardHasText(const Context* c) { return c && c->platform() && c->platform()->hasClipboardText(); }

Menu& EditMenu::build(Window& win, std::function<void(Widget&)> fill) {
    remove();
    menu_ = &win.overlay().add<Menu>();
    gone_ = menu_->destroyed.connect([this] {
        menu_ = nullptr;
        fill_.disconnect();
        gone_.disconnect();
    });
    fill_ = menu_->aboutToOpen.connect([fn = std::move(fill)](Widget& target, Vec2) { fn(target); });
    return *menu_;
}

void EditMenu::moveTo(Window* win) {
    if (!menu_ || !win || menu_->window() == win) return;
    if (!menu_->moveTo(win->overlay())) remove();  // it is being removed: forget it
}

void EditMenu::remove(bool close) {
    if (!menu_) return;
    gone_.disconnect();
    fill_.disconnect();
    Menu* const m = std::exchange(menu_, nullptr);
    if (close && m->isOpen()) m->close();  // removing an open popup would not return the focus
    m->remove(Transition::Immediate);
}

}  // namespace wb::detail
