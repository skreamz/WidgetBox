#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

class Toolbar;

// A toolbar button bound to a Command. typeName "ToolButton", Role::ToolButton, focusable.
//
// It follows the command's enabled and checked state (Checked while checkable() and checked()),
// label (plainLabel(), without the '&' marks) and icon through `changed`. When the command is
// removed, the button disables itself, keeps its last text, icon and tooltip, and command()
// reads null. Clicking it, or Space, Enter or gamepad A while it has focus, runs the command's
// update() and then trigger() (a command removed by its updater is not triggered).
//
// Content: icon-only when the command has an icon, text-only when it has none; setShowText(true)
// shows both. The icon (its Icon::size) is drawn centred, tinted with style().foreground when
// monochrome; the text sits right of it with a gap of 4. The pair is centred in the content box.
//
// The tooltip is the command's plainLabel(), plus the shortcut text in parentheses when it has
// a shortcut ("Save (Ctrl+S)", Shortcut::text with the context's appleModifiers()). It follows
// the command until the user sets a tooltip (through this class or Widget::setTooltip), which
// then wins.
//
// In a Toolbar, only the toolbar's current item is a Tab stop (Widget::skipsTab).
class ToolButton : public Widget {
public:
    explicit ToolButton(Command& c);

    // Null once the command is removed.
    Command* command() const { return command_; }
    // The label without the '&' marks.
    const std::string& text() const { return text_; }
    const std::optional<Icon>& icon() const { return icon_; }
    // Shows the text next to the icon (default false: icon-only when there is an icon).
    ToolButton& setShowText(bool on);
    bool showText() const { return showText_; }
    // Widget::setTooltip, returning this type for fluent chains. A tooltip set by the user wins
    // over the command's.
    ToolButton& setTooltip(std::string text);

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "ToolButton"; }
    Role role() const override { return Role::ToolButton; }

protected:
    void activate() override;
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    bool skipsTab() const override;
    void afterLayout() override;

private:
    friend class Toolbar;
    // The Toolbar it is a direct child of, or null.
    Toolbar* toolbar() const;
    void syncCommand();
    void commandRemoved();
    // Rebuilds the command's tooltip, unless the user set one.
    void refreshTooltip();
    // The icon's size, sanitised (0 without an icon).
    Size iconSize() const;
    // Whether the text is shown.
    bool textShown() const;

    Command* command_ = nullptr;
    ScopedConnection changedConn_, removedConn_;
    std::string text_;
    std::optional<Icon> icon_;
    bool showText_ = false;
    bool current_ = false;      // the toolbar's Tab stop: the button focused last
    bool userTooltip_ = false;  // the user set the tooltip
    bool tooltipApple_ = false; // the appleModifiers() the command's tooltip was built with
    std::string autoTooltip_;   // the tooltip last built from the command
};

// A row (or column) of ToolButtons and any other widgets. typeName "Toolbar", Role::Toolbar.
//
// Layout: the visible children in order, each at its preferred size along the orientation and
// stretched across the line, `spacing` apart (default 2), inside the style's padding. Items past
// the end are clipped at the start of the trailing padding (they are neither drawn nor hit
// there, nor outside the toolbar); setWrap(true) flows them onto further
// rows (columns when vertical) instead, `spacing` apart. With wrap, the measured size needs a
// finite available width (height when vertical) to wrap: in a Row, give the toolbar a preferred
// width or a stretch.
//
// Keyboard: the toolbar is one Tab stop. Of its ToolButtons only the current one (the one
// focused last, else the first enabled one) takes Tab; other focusable children stay Tab stops.
// Left/Right (Up/Down when vertical), with no modifiers, bubbled to the toolbar move focus to
// the previous or next focusable child, wrapping, and are used. Children clipped away entirely
// (an empty visibleBounds()) are skipped, so until the overflow menu (Layer 2c) a fully clipped
// button cannot be reached from the keyboard; a partly visible one can. With no other such
// child, or when focus does not land on the target (a focus handler moved it on), the arrow is
// not used (spatial navigation moves on).
class Toolbar : public Widget {
public:
    explicit Toolbar(Orientation o = Orientation::Horizontal) : orientation_(o) {}

    // Appends a ToolButton bound to c.
    ToolButton& addCommand(Command& c);
    // Appends a Separator across the toolbar (vertical in a horizontal toolbar).
    Separator& addSeparator();
    // Non-finite or negative values count as 0.
    Toolbar& setSpacing(float s);
    float spacing() const { return spacing_; }
    Toolbar& setWrap(bool on);
    bool wrap() const { return wrap_; }
    Orientation orientation() const { return orientation_; }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "Toolbar"; }
    Role role() const override { return Role::Toolbar; }

protected:
    bool clipsChildren() const override { return true; }
    // The bounds with the trailing padding along the orientation cut off, so a clipped item
    // does not draw over it. The other sides keep the padding for the items' focus rings.
    Rect childClipRect() const override;

private:
    friend class ToolButton;
    // The ToolButton that takes Tab: the current one when usable, else the first usable one.
    const ToolButton* tabStop() const;
    void makeCurrent(const ToolButton& b);
    struct Placed;
    // Lays the visible children out in lines within innerMain (wrapping only with wrap_).
    // `cross` is the available size across the lines (for measuring).
    void flow(float innerMain, float cross, std::vector<Placed>& out, std::vector<float>& lines);

    Orientation orientation_;
    float spacing_ = 2;
    bool wrap_ = false;
};

}  // namespace wb
