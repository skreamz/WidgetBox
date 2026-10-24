#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

class Menu;
class ScrollArea;

// One entry of a Menu: a Command, a plain action, or a submenu. Built only by Menu (addCommand,
// addAction, addSubmenu). typeName "MenuItem", Role::MenuItem, focusable, parts "check",
// "shortcut" and "arrow".
//
// Columns, left to right inside the padding: the check mark (16; a tick for a checkable command,
// a dot for one in a radio group), the icon (16 + 6, only when an item of the menu has one), the
// label, then 24 of gap, the shortcut text right-aligned, and the submenu arrow (12).
//
// A command item follows its command's label, shortcut, enabled, checked, group and icon. When
// the command is removed, the item disables itself, keeps its last text and command() reads
// null. A focused item that becomes disabled moves focus to its open Menu. The label markup is
// Command's: '&' marks the mnemonic, "&&" is a literal '&'. The mnemonic is underlined (1 unit,
// the foreground colour) while its menu mnemonicsShown().
//
// Keys: Up/Down (and the D-pad) move focus to the previous or next enabled item, wrapping;
// Home/End to the first or last; PageUp/PageDown by the list's visible height (every shown row
// counts, separators and disabled items too), landing on the nearest enabled item. They are
// handled here, so the menu's list does not scroll instead, and the new item is revealed.
// Hovering with a mouse or pen focuses the item. Destroying the item removes its submenu (deferred while dispatching).
class MenuItem : public Widget {
public:
    // Only Menu can make one, so only Menu can build items.
    class Passkey {
        Passkey() = default;
        friend class Menu;
    };

    // A command item.
    MenuItem(Passkey, Command& c);
    // An action item: `fn` runs on activation; `shown` is displayed, not bound.
    MenuItem(Passkey, std::string text, std::function<void()> fn, std::optional<Shortcut> shown);
    // A submenu item.
    MenuItem(Passkey, std::string text, Menu& submenu);
    ~MenuItem() override;

    // The label without the '&' marks.
    const std::string& text() const { return text_; }
    // Null for an action or submenu item, and once the command is removed.
    Command* command() const { return command_; }
    // Null unless this item opens a submenu (and once that submenu is destroyed).
    Menu* submenu() const { return submenu_; }
    // The shortcut as displayed (Shortcut::text with the context's appleModifiers()), or empty.
    std::string shortcutText() const;
    // The mnemonic character as written in the label (0 for none).
    char32_t mnemonic() const { return mnemonic_; }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "MenuItem"; }
    Role role() const override { return Role::MenuItem; }

protected:
    void activate() override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;

private:
    friend class Menu;
    // The Menu whose list holds this item (null when it was moved elsewhere).
    Menu* menu() const;
    void setMarkup(const std::string& markup);
    // Reads the command's state (label, shortcut, enabled, checked, icon).
    void syncCommand();
    void commandRemoved();
    void setEnabledInMenu(bool on);
    void focusChanged(bool gained) override;

    std::string text_;
    std::size_t mnemonicAt_ = std::string::npos;  // byte offset of the mnemonic in text_
    std::size_t mnemonicLen_ = 0;
    char32_t mnemonic_ = 0;
    Command* command_ = nullptr;
    ScopedConnection changedConn_, removedConn_;
    std::function<void()> action_;
    std::optional<Shortcut> shown_;
    std::optional<Icon> icon_;
    bool radio_ = false;  // the command is in a group
    Menu* submenu_ = nullptr;
    ScopedConnection submenuGone_;
    Menu* owner_ = nullptr;  // the Menu that built it (null once that Menu is destroyed)
    ScopedConnection ownerGone_;
};

// A popup menu: a Popup holding a scrolling list of MenuItems and Separators. Put it in the
// window's overlay (`win.overlay().add<Menu>()`). typeName "Menu", Role::Menu, focusable.
//
// Opening: showBelow() and showAt() emit aboutToOpen(target, point) (so the host can fill the
// menu), run every command item's Command::update(), then open the menu (below the anchor, or
// with its top-left at the point, flipping and clamping into the window; a menu taller than the
// window scrolls). Opened from the keyboard, the first enabled item takes focus and the mnemonics
// show (not with Context::appleModifiers()); opened by the mouse, the Menu itself takes focus, so
// the arrows work. Every opening starts scrolled to the top (then reveals the focused item).
//
// Focus return: when a menu with no owner (the chain root) opens, it records the window's focused
// widget (unless it is inside this menu's chain); closing returns focus there, else to the
// anchor. A submenu returns focus to its item.
//
// Activating an item (click, Enter, Space, A, or its mnemonic) closes the whole chain first (so
// focus is back where it was), then triggers the command or runs the action, in the same
// dispatch scope: the handler may remove the menu or open a dialog.
//
// Submenus (addSubmenu) are Menus of the same overlay owned by this one (Popup::setOwner): they
// go when their item or this menu goes, and move with this menu to another window. Hovering a
// submenu item opens it after kSubmenuDelay seconds; hovering another item closes it at once.
//
// Keys bubbled from the focused item (or reaching the focused Menu): Right opens the item's
// submenu on its first item; Left in a submenu closes it and focuses its item. Left on a root
// menu, or Right on an item without a submenu, emits navigateOut(-1 or +1) from the chain root
// (a MenuBar switches menus). Tab closes the whole chain and is not consumed, so focus moves on
// from where it returned. Escape closes the topmost menu only. A letter or digit without Ctrl or
// Super is a mnemonic: one matching enabled item is activated (a submenu item opens), several
// take focus in turn. The D-pad and A follow the arrows and Enter. While focus is inside an open
// Menu, no key binding fires (so an Alt mnemonic does not switch menu bar menus then).
class Menu : public Popup {
public:
    static constexpr double kSubmenuDelay = 0.3;

    Menu();
    ~Menu() override;

    // Appends an item bound to `c` (removing the command later disables the item).
    MenuItem& addCommand(Command& c);
    // Appends an action item; `shown` is the shortcut displayed (not bound).
    MenuItem& addAction(std::string text, std::function<void()> fn, std::optional<Shortcut> shown = std::nullopt);
    // Appends an item opening a new, empty submenu, created in this menu's window's overlay and
    // owned by this menu. Throws std::logic_error when the menu is not in a window.
    Menu& addSubmenu(std::string text);
    Separator& addSeparator();
    // Removes every item and separator (and the items' submenus). With the menu open and focus in
    // its chain, the Menu itself takes focus first. A focused item removed otherwise hands focus to
    // the open Menu after the next layout.
    void clear();

    // Opens below `anchor` (flipping above when there is more room there).
    Menu& showBelow(Widget& anchor, bool fromKeyboard = false);
    // Opens with its top-left at `windowPoint` (window layout units); `target` is the anchor.
    Menu& showAt(Widget& target, Vec2 windowPoint, bool fromKeyboard = false);
    // Whether the mnemonics are underlined: opened from the keyboard, not in Apple mode.
    bool mnemonicsShown() const { return mnemonicsShown_; }

    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "Menu"; }
    Role role() const override { return Role::Menu; }

    // Emitted before the menu opens, with the anchor and the point (the anchor's bottom-left for
    // showBelow, the item's top-right for a submenu).
    Signal<Widget&, Vec2> aboutToOpen;
    // -1 (Left on the root) or +1 (Right on an item without a submenu), emitted by the chain root.
    Signal<int> navigateOut;

protected:
    Widget* focusReturnTarget() const override;
    void windowChanged(Window* old) override;
    // Gives focus back to the open menu when a focused item was removed.
    void afterLayout() override;

private:
    friend class MenuItem;
    enum class FocusOnOpen { Keep, Self, FirstItem };

    ScrollArea& list();
    // Records `it` as built by this menu (owner_, the icon column).
    MenuItem& adopt(MenuItem& it);
    // The icon column may have appeared or gone: recount, and every item measures again.
    void iconsChanged();
    // Asks afterLayout() to focus the menu if focus is then nowhere.
    void requestRefocus();
    bool removalPending(const Widget& w) const;
    // Closes the open submenus of every item but `keep`.
    void closeOtherSubmenus(const MenuItem* keep);
    // The enabled item a page (the list's viewport height, every shown row counted) from `from`,
    // or from the top (dir > 0) or bottom (dir < 0) when `from` is null: the nearest enabled item
    // to the row there.
    MenuItem* pageTarget(const MenuItem* from, int dir) const;
    // Emits aboutToOpen, updates the commands, opens (at `point`, or next to the anchor with
    // `placement`), then focuses as asked.
    void show(Widget& target, std::optional<Vec2> point, Placement placement, Vec2 announced,
              FocusOnOpen focus, bool fromKeyboard);
    // The outermost Menu reached through owner().
    Menu* chainRoot();
    // The enabled, visible items in order.
    std::vector<MenuItem*> enabledItems() const;
    bool hasIcons() const;
    // Every item measures again (the icon column appeared or went).
    void invalidateItems();
    // The item that has focus, or null (also when the Menu itself has it).
    MenuItem* focusedItem() const;
    // Moves focus from `from` (null: the Menu itself) by `step` items (wrapping) or to an end
    // (`jump`: -1 first, +1 last), or by a page (`page`: +-1, see pageTarget). Reveals the new
    // item.
    void navigate(MenuItem* from, int step, int jump, int page);
    void focusItem(MenuItem& it);
    void activateItem(MenuItem& it, bool fromKeyboard);
    void openSubmenu(MenuItem& it, FocusOnOpen focus, bool fromKeyboard);
    // Hover moved to `it`: focus it, close another item's open submenu, (re)start the timer.
    void hoverItem(MenuItem& it);
    void cancelHoverTimer();
    bool mnemonicKey(const KeyEvent& k);

    ScrollArea* list_ = nullptr;
    ScopedConnection listGone_;
    bool mnemonicsShown_ = false;
    Widget* returnFocus_ = nullptr;  // the chain root's focus when it opened
    ScopedConnection returnGone_;
    MenuItem* hoverItem_ = nullptr;
    ScopedConnection hoverGone_;
    TimerId hoverTimer_ = TimerId::Invalid;
    mutable bool iconsKnown_ = false, hasIcons_ = false;  // hasIcons() cache (iconsChanged)
    ScopedConnection closedConn_;  // cancels the hover timer
};

}  // namespace wb
