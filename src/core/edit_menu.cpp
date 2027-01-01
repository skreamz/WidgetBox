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

void addEditItems(Menu& m, bool editable, const std::function<bool(EditAction)>& can,
                  const std::function<void(EditAction)>& run) {
    const auto add = [&](StringId label, Key k, EditAction a, bool shift = false) {
        const auto act = [run, can, a] {
            if (can(a)) run(a);  // asked again: the answer may be another than when the menu opened
        };
        OwnMenuItem::add(m, label, act, Shortcut{.key = k, .primary = true, .shift = shift}).setEnabled(can(a));
    };
    if (editable) {
        add(StringId::EditMenuUndo, Key::Z, EditAction::Undo);
        add(StringId::EditMenuRedo, Key::Z, EditAction::Redo, true);
        m.addSeparator();
        add(StringId::EditMenuCut, Key::X, EditAction::Cut);
    }
    add(StringId::EditMenuCopy, Key::C, EditAction::Copy);
    if (editable) add(StringId::EditMenuPaste, Key::V, EditAction::Paste);
    m.addSeparator();
    add(StringId::EditMenuSelectAll, Key::A, EditAction::SelectAll);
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
