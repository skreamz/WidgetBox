#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

class Strings;

/// @addtogroup editor
/// @{

class Menu;
class Toolbar;

/// A toolbar button bound to a Command. typeName "ToolButton", Role::ToolButton, focusable.
///
/// It follows the command's enabled and checked state (Checked while checkable() and checked()),
/// label (plainLabel(), without the '&' marks) and icon through `changed`. When the command is
/// removed, the button disables itself, keeps its last text, icon and tooltip, and command()
/// reads null. Clicking it, or Space, Enter or gamepad A while it has focus, runs the command's
/// update() and then trigger() (a command removed by its updater is not triggered).
///
/// Content: icon-only when the command has an icon, text-only when it has none; setShowText(true)
/// shows both. The icon (its Icon::size) is drawn centred, tinted with style().foreground when
/// monochrome; the text follows it with a gap of 4 (at its left in a right-to-left layout). The
/// pair is centred in the content box.
///
/// The tooltip is the command's plainLabel(), plus the shortcut text in parentheses when it has
/// a shortcut ("Save (Ctrl+S)", Shortcut::text with the context's appleModifiers() and strings()).
/// It follows the command and the strings until the user sets a tooltip (through this class or
/// Widget::setTooltip), which then wins, also when it says the same.
///
/// In a Toolbar, only the toolbar's current item is a Tab stop (Widget::skipsTab).
class ToolButton : public Widget {
public:
    explicit ToolButton(Command& c);

    /// Null once the command is removed.
    Command* command() const { return command_; }
    /// The label without the '&' marks.
    const std::string& text() const { return text_; }
    const std::optional<Icon>& icon() const { return icon_; }
    /// Shows the text next to the icon (default false: icon-only when there is an icon).
    ToolButton& setShowText(bool on);
    bool showText() const { return showText_; }
    /// Widget::setTooltip, returning this type for fluent chains. A tooltip set by the user wins
    /// over the command's.
    ToolButton& setTooltip(std::string text);
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ToolButton& setTooltip(RichText text);
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ToolButton& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "ToolButton"; }
    Role role() const override { return Role::ToolButton; }

protected:
    /// Accessibility: name text() (the command's label), description the tooltip, checkable from
    /// the command; Activate is a click (activate()).
    void describeAccessibility(AccessInfo& out) const override;
    void activate() override;
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    bool skipsTab() const override;
    void afterLayout() override;
    void stringsChanged() override;

private:
    friend class Toolbar;
    /// The Toolbar it is a direct child of, or null.
    Toolbar* toolbar() const;
    void syncCommand();
    void commandRemoved();
    /// Rebuilds the command's tooltip, unless the user set one.
    void refreshTooltip();
    /// Whether the command's tooltip was built for other modifiers or in other texts.
    bool tooltipOutdated() const;
    /// The icon's size, sanitised (0 without an icon).
    Size iconSize() const;
    /// Whether the text is shown.
    bool textShown() const;

    Command* command_ = nullptr;
    ScopedConnection changedConn_, removedConn_;
    std::string text_;
    std::optional<Icon> icon_;
    bool showText_ = false;
    bool current_ = false;      ///< the toolbar's Tab stop: the button focused last
    bool tooltipApple_ = false; ///< the appleModifiers() the command's tooltip was built with
    std::shared_ptr<const Strings> tooltipFrom_;  ///< and the texts it was built with
};

/// The button a Toolbar shows at the end of its line when its items do not all fit; it opens
/// the toolbar's overflow menu. Created only by the Toolbar. typeName "ToolbarOverflow",
/// Role::ToolButton, focusable, tooltip "More" (from Context::strings); styled by the ToolButton rules' twins
/// ("ToolbarOverflow", base, hover, pressed, disabled). It draws a chevron (two arrowheads pointing
/// along the toolbar, to its end) in the foreground colour. A click, or Enter, Space, gamepad A or
/// Down (in a vertical toolbar Right, or Left in a right-to-left layout) while it has focus, opens
/// the menu (from the keyboard: on its first item). It is reached by the toolbar's arrow keys and
/// takes Tab only when no ToolButton can. A press leaves the focus where it is, so an Undo or Copy in
/// the menu is for the text the user is at (Window::performEdit); the menu takes the focus while it is
/// open, as any menu does, which commits a half-typed entry.
class ToolbarOverflow : public Widget {
public:
    /// Only Toolbar can make one.
    class Passkey {
        Passkey() = default;
        friend class Toolbar;
    };
    explicit ToolbarOverflow(Passkey);

    /// Widget::setTooltip, returning this type for fluent chains.
    ToolbarOverflow& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ToolbarOverflow& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ToolbarOverflow& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "ToolbarOverflow"; }
    Role role() const override { return Role::ToolButton; }

protected:
    bool focusOnPress() const override { return false; }
    /// Accessibility: named by its tooltip ("More"), expandable, expanded while the overflow menu
    /// is open; Activate is a click (activate()).
    void describeAccessibility(AccessInfo& out) const override;
    void activate() override;
    void paintContent(Painter& p) override;
    bool skipsTab() const override;
    void stringsChanged() override;

private:
    friend class Toolbar;
    /// The Toolbar it is a direct child of, or null.
    Toolbar* toolbar() const;
};

/// A row (or column) of ToolButtons and any other widgets. typeName "Toolbar", Role::Toolbar.
///
/// Layout: the visible children in order, each at its preferred size along the orientation and
/// stretched across the line, `spacing` apart (default 2), inside the style's padding.
/// setWrap(true) flows them onto further rows (columns when vertical) instead, `spacing` apart.
/// With wrap, the measured size needs a finite available width (height when vertical) to wrap:
/// in a Row, give the toolbar a preferred width or a stretch. The measured size is the size
/// that shows every item. In a right-to-left layout everything starts at the right: the items, the
/// lines of a wrapped vertical toolbar, and the padding's `left`.
///
/// Overflow: without wrap, when the items do not all fit, a ToolbarOverflow button (a square of the
/// line's cross size) appears at the end of the line, inside the padding, and the items that do not
/// fit entirely before it (with `spacing` between) are hidden: from the first one that does not fit,
/// every later item is arranged at an empty rect, so it is neither painted nor hit and the arrow
/// keys skip it (its visibleBounds() is empty; it stays visible()). The button's Menu lists the
/// hidden ToolButtons' commands in order (Menu::addCommand, so their enabled, checked and label
/// follow); other hidden widgets (separators, custom widgets) are not listed; when no hidden item
/// would give the menu an entry, no button shows and the items that do not fit are hidden without
/// it. The button is created the first time it is needed, by the toolbar's afterLayout() (never
/// during arrange: the layout that finds the need hides the items, the next one, in the same update,
/// places the button), as the toolbar's last child, and kept last; it is hidden while everything
/// fits and with wrap. The menu is created on first open in the window's overlay, refilled each time
/// it opens (Menu::aboutToOpen), moved with the toolbar to another window and removed with the
/// toolbar. A hidden item holding focus hands it to the button (after the layout); the button
/// holding focus when it hides hands it to the last shown item (else the first item). Children are
/// clipped at the start of the trailing padding (the button itself, in a toolbar too narrow for it).
///
/// Keyboard: the toolbar is one Tab stop. Of its ToolButtons only the current one (the one
/// focused last, else the first enabled one) takes Tab, never a hidden one (with every
/// ToolButton hidden, the overflow button takes it); other focusable children stay Tab stops.
/// Left/Right (Up/Down when vertical), with no modifiers, bubbled to the toolbar move focus to
/// the previous or next focusable child, wrapping, and are used; in a right-to-left layout Left goes
/// to the next one, as it points. Children with an empty
/// visibleBounds() (hidden for lack of room, or clipped away) are skipped; the overflow button
/// is reached last. With no other such child, or when focus does not land on the target (a
/// focus handler moved it on), the arrow is not used (spatial navigation moves on).
class Toolbar : public Widget {
public:
    explicit Toolbar(Orientation o = Orientation::Horizontal) : orientation_(o) {}
    ~Toolbar() override;

    /// Appends a ToolButton bound to c.
    ToolButton& addCommand(Command& c);
    /// Appends a Separator across the toolbar (vertical in a horizontal toolbar).
    Separator& addSeparator();
    /// Non-finite or negative values count as 0.
    ///@{
    Toolbar& setSpacing(float s);
    float spacing() const { return spacing_; }
    ///@}
    /// Whether items that do not fit flow onto further lines instead of into the overflow menu
    /// (default false; see Layout in the class description).
    ///@{
    Toolbar& setWrap(bool on);
    bool wrap() const { return wrap_; }
    ///@}
    Orientation orientation() const { return orientation_; }

    /// The overflow button: null before it is first needed.
    ToolbarOverflow* overflowButton() const { return overflow_; }
    /// The menu the overflow button opens (in the window's overlay): null before it first opens.
    Menu* overflowMenu() const { return menu_; }
    /// The items hidden for lack of room, in order, as of the last layout. Entries may be stale
    /// (an item removed since) until the next layout: compare them, do not dereference them then.
    std::vector<Widget*> overflowItems() const { return overflowItems_; }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "Toolbar"; }
    Role role() const override { return Role::Toolbar; }

protected:
    /// Creates, shows, hides and moves last the overflow button (see Overflow).
    void afterLayout() override;
    void windowChanged(Window* old) override;
    bool clipsChildren() const override { return true; }
    /// The bounds with the trailing padding along the orientation cut off, so a clipped item
    /// does not draw over it. The other sides keep the padding for the items' focus rings.
    Rect childClipRect() const override;

private:
    friend class ToolButton;
    friend class ToolbarOverflow;
    /// The child that takes Tab: the current ToolButton when usable, else the first usable one
    /// (hidden ones are not), else the shown overflow button.
    const Widget* tabStop() const;
    void makeCurrent(const ToolButton& b);
    struct Placed;
    /// Lays the visible children out in lines within innerMain (wrapping only with wrap_).
    /// `cross` is the available size across the lines (for measuring).
    void flow(float innerMain, float cross, std::vector<Placed>& out, std::vector<float>& lines);

    /// Whether w is one of the items hidden for lack of room.
    bool hiddenForRoom(const Widget& w) const;
    /// Whether focus is in an item hidden for lack of room.
    bool overflowFocusHidden() const;
    /// aboutToOpen: refills the menu with the hidden ToolButtons' commands.
    void fillOverflowMenu();
    /// Opens the overflow menu next to the button (from the keyboard: on its first item),
    /// creating it on first use. A no-op while the button is not shown or outside a window.
    void openOverflowMenu(bool fromKeyboard);
    /// Where a vertical toolbar's menu opens: the upper corner of the shown button at the layout's end.
    Vec2 besideOverflow() const;

    Orientation orientation_;
    float spacing_ = 2;
    bool wrap_ = false;
    ToolbarOverflow* overflow_ = nullptr;
    ScopedConnection overflowGone_;
    Menu* menu_ = nullptr;
    ScopedConnection menuGone_, menuFill_;
    std::vector<Widget*> overflowItems_;  ///< as of the last arrange
    bool overflowNeeded_ = false;         ///< the last arrange hid items
    bool fromRight_ = false;              ///< laid out from right to left by the last arrange
    Vec2 menuAt_;                         ///< the window point a vertical bar's menu was last opened at
    bool menuStale_ = false;              ///< the open menu is to be moved by afterLayout()
};

/// @}

}  // namespace wb
