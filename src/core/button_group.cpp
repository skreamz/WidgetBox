#include "widgetbox/button_group.hpp"

#include <algorithm>

namespace wb {

// The buttons point back at the group (Button::group_) and the group at them, and each side's
// destructor clears the other's pointer: a Button may be destroyed outside any window, where
// Widget::destroyed does not fire, and Widget carries no per-widget weak handle.
ButtonGroup::~ButtonGroup() {
    *alive_ = false;
    for (Button* b : buttons_) b->group_ = nullptr;
}

void ButtonGroup::add(Button& b) {
    if (b.group_ == this) return;
    if (b.group_) b.group_->remove(b);
    b.setCheckable(true);
    if (exclusive_ && b.checked() && checked()) b.setCheckedState(false);
    buttons_.push_back(&b);
    b.group_ = this;
}

void ButtonGroup::remove(Button& b) {
    if (b.group_ != this) return;
    forget(b);
    b.group_ = nullptr;
}

ButtonGroup& ButtonGroup::setExclusive(bool on) {
    if (on == exclusive_) return *this;
    exclusive_ = on;
    if (Button* first = on ? checked() : nullptr) uncheckOthers(*first);
    return *this;
}

Button* ButtonGroup::checked() const {
    const auto it = std::find_if(buttons_.begin(), buttons_.end(), [](const Button* b) { return b->checked(); });
    return it == buttons_.end() ? nullptr : *it;
}

std::vector<Button*> ButtonGroup::uncheckOthers(const Button& keep) {
    // setCheckedState runs no user code, so the list cannot change under the loop.
    std::vector<Button*> changed;
    for (Button* b : buttons_)
        if (b != &keep && b->checked()) {
            b->setCheckedState(false);
            changed.push_back(b);
        }
    return changed;
}

void ButtonGroup::forget(const Button& b) { std::erase(buttons_, &b); }

}  // namespace wb
