#pragma once

#include <memory>
#include <vector>

#include "widgetbox/signal.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

/// A set of checkable Buttons, such as a segmented control or a toolbar's mode buttons. Not a
/// widget: the buttons stay wherever they are in the tree, and the group may outlive them or die
/// first. A button belongs to one group at a time.
///
/// Exclusive (the default): checking one button, by the user or by Button::setChecked, unchecks
/// the others. When the user checks it, as Radio does: toggled(false) on each button the group
/// unchecked, toggled(true) on this one, then checkedChanged, then its clicked; setChecked emits
/// no toggled. The user clicking the checked button leaves it checked and emits nothing but its
/// clicked. setChecked(false) may leave none checked.
///
/// A button that is destroyed (removed from the tree, or deleted outside one) leaves the group
/// without a signal; so does one taken out by remove() or Button::setCheckable(false). Destroying
/// the group leaves its buttons checkable, as they were, on their own. UI thread only.
class ButtonGroup {
public:
    ButtonGroup() = default;
    ButtonGroup(const ButtonGroup&) = delete;
    ButtonGroup& operator=(const ButtonGroup&) = delete;
    ButtonGroup(ButtonGroup&&) = delete;
    ButtonGroup& operator=(ButtonGroup&&) = delete;
    /// Lets go of its buttons, which keep their checkable and checked states.
    ~ButtonGroup();

    /// Adds b at the end and makes it checkable; takes it out of another group first, and does
    /// nothing when it is already in this one. In an exclusive group that has a checked button
    /// already, a checked b is unchecked. Emits nothing.
    void add(Button& b);
    /// Takes b out of the group; it keeps its checked state and stays checkable. Does nothing
    /// when b is not in this group. Emits nothing.
    void remove(Button& b);
    /// Whether checking one button unchecks the others. Turning it on with several checked
    /// keeps the first (in add order) and unchecks the rest, silently. True by default.
    ButtonGroup& setExclusive(bool on);
    /// Whether the group is exclusive (setExclusive).
    bool exclusive() const { return exclusive_; }
    /// The checked button (in a non-exclusive group, the first checked in add order), or null.
    Button* checked() const;
    /// The buttons, in add order.
    const std::vector<Button*>& buttons() const { return buttons_; }

    /// Fires with checked() after a button of the group is checked or unchecked, by the user (after
    /// the toggled signals, before the activated button's clicked) or by Button::setChecked. Not
    /// for add, remove, setExclusive or a button's destruction. A slot may destroy the group or the
    /// button, or take a button out of the group: the signals of that activation still left go to
    /// the buttons still in the group, while it lives.
    Signal<Button*> checkedChanged;

private:
    friend class Button;
    /// Unchecks every other button, silently (exclusive groups); returns those it unchecked.
    std::vector<Button*> uncheckOthers(const Button& keep);
    /// Drops b from buttons_ (b's group_ is the caller's to clear).
    void forget(const Button& b);

    std::vector<Button*> buttons_;
    bool exclusive_ = true;
    /// False once destroyed: Button::activate holds it across its signals' user code.
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/// @}

}  // namespace wb
