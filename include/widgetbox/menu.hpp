#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Menu;
class MenuBar;
class MenuBarItem;
class ScrollArea;
namespace detail {
struct OwnMenuItem;
}

/// One entry of a Menu: a Command, a plain action, or a submenu. Built only by Menu (addCommand,
/// addAction, addSubmenu). typeName "MenuItem", Role::MenuItem, focusable, parts "check",
/// "shortcut" and "arrow".
///
/// Columns, from the layout's start inside the padding (the left, or the right in a right-to-left
/// layout): the check mark (16; a tick for a checkable command, a dot for one in a radio group),
/// the icon (16 + 6, only when an item of the menu has one), the label, then 24 of gap, the
/// shortcut text at the end, and the submenu arrow (12), which points to the layout's end.
///
/// A command item follows its command's label, shortcut, enabled, checked, group and icon. When
/// the command is removed, the item disables itself, keeps its last text and command() reads
/// null. A focused item that becomes disabled moves focus to its open Menu. The label markup is
/// Command's: '&' marks the mnemonic, "&&" is a literal '&'. The mnemonic is underlined (1 unit,
/// the foreground colour) while its menu mnemonicsShown().
///
/// Keys: Up/Down (and the D-pad) move focus to the previous or next enabled item, wrapping;
/// Home/End to the first or last; PageUp/PageDown by the list's visible height (every shown row
/// counts, separators and disabled items too), landing on the nearest enabled item. They are
/// handled here, so the menu's list does not scroll instead, and the new item is revealed.
/// Hovering with a mouse or pen focuses the item. Destroying the item removes its submenu (deferred while dispatching).
class MenuItem : public Widget {
public:
    /// Only Menu can make one, so only Menu can build items.
    class Passkey {
        Passkey() = default;
        friend class Menu;
    };

    /// A command item.
    MenuItem(Passkey, Command& c);
    /// An action item: `fn` runs on activation; `shown` is displayed, not bound.
    MenuItem(Passkey, std::string text, std::function<void()> fn, std::optional<Shortcut> shown);
    /// A submenu item.
    MenuItem(Passkey, std::string text, Menu& submenu);
    ~MenuItem() override;

    /// The label without the '&' marks.
    const std::string& text() const { return text_; }
    /// Null for an action or submenu item, and once the command is removed.
    Command* command() const { return command_; }
    /// Null unless this item opens a submenu (and once that submenu is destroyed).
    Menu* submenu() const { return submenu_; }
    /// The shortcut as displayed (Shortcut::text with the context's appleModifiers() and strings()),
    /// or empty.
    std::string shortcutText() const;
    /// The mnemonic character as written in the label (0 for none).
    char32_t mnemonic() const { return mnemonic_; }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "MenuItem"; }
    Role role() const override { return Role::MenuItem; }

protected:
    /// Accessibility: name text(), description shortcutText(); checkable and checked from the
    /// command; a submenu item is expandable, expanded while its submenu is open. Activate is a
    /// click (activate()); Expand, offered while the submenu is closed, opens it as Right does.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void activate() override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void stringsChanged() override;

private:
    friend class Menu;
    /// @cond WB_INTERNAL
    friend struct detail::OwnMenuItem;  // ownText_
    /// @endcond
    /// The Menu whose list holds this item (null when it was moved elsewhere).
    Menu* menu() const;
    void setMarkup(const std::string& markup);
    /// Words an item of the library again when Context::strings are not those of its label.
    void refreshOwnText();
    /// Reads the command's state (label, shortcut, enabled, checked, icon).
    void syncCommand();
    void commandRemoved();
    void setEnabledInMenu(bool on);
    void focusChanged(bool gained) override;

    std::string text_;
    std::size_t mnemonicAt_ = std::string::npos;  ///< byte offset of the mnemonic in text_
    char32_t mnemonic_ = 0;
    std::optional<StringId> ownText_;  ///< the label is this text of the library
    std::shared_ptr<const Strings> ownTextFrom_;  ///< the strings it was made from
    Command* command_ = nullptr;
    ScopedConnection changedConn_, removedConn_;
    std::function<void()> action_;
    std::optional<Shortcut> shown_;
    std::optional<Icon> icon_;
    bool radio_ = false;  ///< the command is in a group
    Menu* submenu_ = nullptr;
    ScopedConnection submenuGone_;
    Menu* owner_ = nullptr;  ///< the Menu that built it (null once that Menu is destroyed)
    ScopedConnection ownerGone_;
};

/// A popup menu: a Popup holding a scrolling list of MenuItems and Separators. Put it in the
/// window's overlay (`win.overlay().add<Menu>()`). typeName "Menu", Role::Menu, focusable.
///
/// Opening: showBelow() and showAt() emit aboutToOpen(target, point) (so the host can fill the
/// menu), run every command item's Command::update(), then open the menu (below the anchor, or with
/// its top-left, or right to left its top-right, at the point, flipping and clamping into the
/// window; a menu taller than the window scrolls). Opened from the keyboard, the first enabled item
/// takes focus and the mnemonics show (not with Context::appleModifiers()); opened by the mouse,
/// the Menu itself takes focus, so the arrows work. Every opening starts scrolled to the top (then
/// reveals the focused item).
///
/// Taking the focus can change what the commands answer: a field commits its entry, an in-place editor
/// closes. So the open menu runs every Command::update() once more after the next layout, when that is
/// done (once again after that if another widget still had something to do). aboutToOpen is not emitted
/// again, and a menu that stays open asks nothing more. If the item that got the focus from the
/// keyboard is now disabled and the user hasn't moved on, the first enabled item takes it.
///
/// Focus return: when a menu with no owner (the chain root) opens, it records the window's focused
/// widget (unless it is inside this menu's chain); closing returns focus there, else to the
/// anchor. A submenu returns focus to its item.
///
/// Activating an item (click, Enter, Space, A, or its mnemonic) closes the whole chain first (so
/// focus is back where it was), then triggers the command, after a last Command::update() (a command
/// that this disables doesn't run), or runs the action, in the same dispatch scope: the handler may
/// remove the menu or open a dialog.
///
/// Submenus (addSubmenu) are Menus of the same overlay owned by this one (Popup::setOwner): they
/// go when their item or this menu goes, and move with this menu to another window. Hovering a
/// submenu item opens it after kSubmenuDelay seconds; hovering another item closes it at once.
/// A submenu opens beside its item, towards the layout's end (Placement::End).
///
/// Closing plays a theme's "Menu" on-disappear as an exit, as Popup's Exit animation describes:
/// a whole chain closes with each menu's ghost, and a secondary press that closes it still opens
/// the next context menu at once.
///
/// Keys bubbled from the focused item (or reaching the focused Menu): Right opens the item's
/// submenu on its first item; Left in a submenu closes it and focuses its item. Left on a root
/// menu, or Right on an item without a submenu, emits navigateOut(Left or Right) from the chain root
/// (a MenuBar switches menus). Tab closes the whole chain and is not consumed, so focus moves on
/// from where it returned. Escape closes the topmost menu only. A letter or digit without Ctrl or
/// Super is a mnemonic: one matching enabled item is activated (a submenu item opens), several
/// take focus in turn. The D-pad and A follow the arrows and Enter. While focus is inside an open
/// Menu, no key binding fires (so an Alt mnemonic does not switch menu bar menus then).
/// In a right-to-left layout submenus open to the left, and Left and Right change places: Left opens
/// one, Right closes it. navigateOut always tells the way the key points.
///
/// Press-drag-release: when a pointer press opens a menu (a MenuBar title, a context click, or
/// any handler of the Down calling showBelow or showAt), the window hands that press's capture
/// to the chain's root Menu (the pressed widget gets PointerAction::Cancel; the Menu's Arrow
/// cursor shows). While the button is held, moving over the chain hovers its items (submenus
/// open on hover as usual) and, for a MenuBar's menu, moving over another title of the bar
/// switches menus, the new menu taking the press. Releasing over an enabled item activates it
/// (a submenu item opens its submenu), but only once the pointer has moved more than
/// kDragThreshold (drag_drop.hpp) since the press, so a plain click that opens a context menu
/// under the pointer activates nothing; leaving a MenuBar title always moves that far. Releasing
/// on the title, over a disabled item or a separator, or outside the chain leaves the menu open.
class Menu : public Popup {
public:
    static constexpr double kSubmenuDelay = 0.3;

    Menu();
    ~Menu() override;

    /// Appends an item bound to `c` (removing the command later disables the item).
    MenuItem& addCommand(Command& c);
    /// Appends an action item; `shown` is the shortcut displayed (not bound).
    MenuItem& addAction(std::string text, std::function<void()> fn, std::optional<Shortcut> shown = std::nullopt);
    /// Appends an item opening a new, empty submenu, created in this menu's window's overlay and
    /// owned by this menu. Throws std::logic_error when the menu is not in a window.
    Menu& addSubmenu(std::string text);
    Separator& addSeparator();
    /// Removes every item and separator (and the items' submenus). With the menu open and focus in
    /// its chain, the Menu itself takes focus first. A focused item removed otherwise hands focus to
    /// the open Menu after the next layout.
    void clear();

    /// Opens below `anchor` (flipping above when there is more room there).
    Menu& showBelow(Widget& anchor, bool fromKeyboard = false);
    /// Opens with its top-left (right to left its top-right) at `windowPoint` (window layout
    /// units); `target` is the anchor.
    Menu& showAt(Widget& target, Vec2 windowPoint, bool fromKeyboard = false);
    /// Whether the mnemonics are underlined: opened from the keyboard, not in Apple mode.
    bool mnemonicsShown() const { return mnemonicsShown_; }

    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "Menu"; }
    Role role() const override { return Role::Menu; }

    /// Emitted before the menu opens, with the anchor and the point (the anchor's bottom-left for
    /// showBelow, the item's top-right for a submenu; right to left the bottom-right and the top-left).
    Signal<Widget&, Vec2> aboutToOpen;
    /// NavDirection::Left (Left on the root) or NavDirection::Right (Right on an item without a
    /// submenu), emitted by the chain root. Right to left it is Right on the root, and Left on an item
    /// without a submenu. Never Up or Down.
    Signal<NavDirection> navigateOut;
    /// Connects fn to aboutToOpen.
    Menu& onAboutToOpen(std::function<void(Widget&, Vec2)> fn) {
        aboutToOpen.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to navigateOut.
    Menu& onNavigateOut(std::function<void(NavDirection)> fn) {
        navigateOut.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to closed (inherited from Popup; returns the Menu).
    Menu& onClosed(std::function<void()> fn) {
        closed.connect(std::move(fn));
        return *this;
    }

protected:
    /// Accessibility: Popup's (Dismiss closes this menu, as Escape; named by its anchor), without
    /// Activate. Still unnamed: its menu bar title's text, or the text of the item it is the
    /// submenu of, else "Menu".
    void describeAccessibility(AccessInfo& out) const override;
    Widget* focusReturnTarget() const override;
    /// A MenuBar title's Checked look follows isOpen().
    void openChanged() override;
    void windowChanged(Window* old) override;
    /// Gives focus back to the open menu when a focused item was removed, and asks the commands again
    /// after an opening.
    void afterLayout() override;

private:
    friend class MenuItem;
    friend class MenuBar;
    friend class MenuBarItem;
    friend class Window;  // hands a press to the menu it opened (pressTaken)
    enum class FocusOnOpen { Keep, Self, FirstItem };

    /// A press handed to this chain root (press-drag-release).
    struct Press {
        PointerType type;
        std::uint64_t id;
        int button;
        Vec2 origin;       ///< where the press went down
        bool moved = false;  ///< it has moved more than kDragThreshold since
    };
    /// The window moved press e's capture to this menu. No user code.
    void pressTaken(const PointerEvent& e);
    /// Moves the press `from` holds (e's pointer) to this menu, which just opened in its place.
    void takePressFrom(Menu& from, const PointerEvent& e);
    /// A pointer event of the held press: hovers, switches bar menus, activates on release.
    bool pressEvent(const PointerEvent& e);

    /// Where closing returns focus (MenuBar: the focus from before its titles took it, or that of
    /// the bar menu it switched from). Null falls back to the anchor.
    void setReturnFocus(Widget* w);

    ScrollArea& list();
    /// Records `it` as built by this menu (owner_, the icon column).
    MenuItem& adopt(MenuItem& it);
    /// The icon column may have appeared or gone: recount, and every item measures again.
    void iconsChanged();
    /// Asks afterLayout() to focus the menu if focus is then nowhere.
    void requestRefocus();
    /// Runs Command::update() of every command item. User code.
    void updateCommands();
    /// From afterLayout(): updateCommands() once more after an opening.
    void askAgain();
    /// Focuses the first enabled item that takes the focus (revealed), or nothing. User code.
    void focusFirstItem();
    /// Closes the open submenus of every item but `keep`.
    void closeOtherSubmenus(const MenuItem* keep);
    /// The enabled item a page (the list's viewport height, every shown row counted) from `from`,
    /// or from the top (dir > 0) or bottom (dir < 0) when `from` is null: the nearest enabled item
    /// to the row there.
    MenuItem* pageTarget(const MenuItem* from, int dir) const;
    /// Emits aboutToOpen, updates the commands, opens (at `point`, or next to the anchor with
    /// `placement`), then focuses as asked.
    void show(Widget& target, std::optional<Vec2> point, Placement placement, Vec2 announced,
              FocusOnOpen focus, bool fromKeyboard);
    /// The outermost Menu reached through owner().
    Menu* chainRoot();
    /// The enabled, visible items in order.
    std::vector<MenuItem*> enabledItems() const;
    bool hasIcons() const;
    /// Every item measures again (the icon column appeared or went).
    void invalidateItems();
    /// The item that has focus, or null (also when the Menu itself has it).
    MenuItem* focusedItem() const;
    /// Moves focus from `from` (null: the Menu itself) by `step` items (wrapping) or to an end
    /// (`jump`: -1 first, +1 last), or by a page (`page`: +-1, see pageTarget). Reveals the new
    /// item.
    void navigate(MenuItem* from, int step, int jump, int page);
    void focusItem(MenuItem& it);
    void activateItem(MenuItem& it, bool fromKeyboard);
    void openSubmenu(MenuItem& it, FocusOnOpen focus, bool fromKeyboard);
    /// Hover moved to `it`: focus it, close another item's open submenu, (re)start the timer.
    void hoverItem(MenuItem& it);
    void cancelHoverTimer();
    bool mnemonicKey(const KeyEvent& k);

    ScrollArea* list_ = nullptr;
    ScopedConnection listGone_;
    bool mnemonicsShown_ = false;
    static constexpr int kAsks = 3;  ///< the layouts askAgain() waits at most
    int asksLeft_ = 0;
    /// The focus is where an opening from the keyboard put it, and the user hasn't moved it.
    bool openingFocus_ = false;
    Widget* returnFocus_ = nullptr;  ///< the chain root's focus when it opened
    ScopedConnection returnGone_;
    MenuItem* hoverItem_ = nullptr;
    ScopedConnection hoverGone_;
    TimerId hoverTimer_ = TimerId::Invalid;
    mutable bool iconsKnown_ = false, hasIcons_ = false;  ///< hasIcons() cache (iconsChanged)
    ScopedConnection closedConn_;  ///< cancels the hover timer
    MenuBarItem* barTitle_ = nullptr;  ///< the MenuBar title opening it (cleared by ~MenuBarItem)
    std::optional<Press> press_;       ///< the press this chain root holds, if any
};

/// One title of a MenuBar, opening its menu. Built only by MenuBar::addMenu (MenuBarItem::Passkey).
/// typeName "MenuBarItem", Role::MenuItem. The title text is markup ('&' marks the mnemonic, "&&"
/// is a literal '&'); the mnemonic is underlined (1 unit, the foreground colour) while the bar
/// mnemonicsShown(). Checked exactly while its menu isOpen() (also when it closes by hiding).
///
/// Titles are focusable only while the bar has the keyboard (F10, below), and never Tab stops
/// (skipsTab): a click on a title leaves focus where it was, so the menu returns it there.
/// Destroying the title removes its menu (deferred while dispatching).
class MenuBarItem : public Widget {
public:
    /// Only MenuBar can make one, so only MenuBar can build titles.
    class Passkey {
        Passkey() = default;
        friend class MenuBar;
    };

    MenuBarItem(Passkey, std::string text, Menu& menu);
    ~MenuBarItem() override;

    /// The title without the '&' marks.
    const std::string& text() const { return text_; }
    /// The menu it opens; null once that menu is destroyed.
    Menu* menu() const { return menu_; }
    /// The mnemonic character as written in the title (0 for none).
    char32_t mnemonic() const { return mnemonic_; }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override;
    std::string_view typeName() const override { return "MenuBarItem"; }
    Role role() const override { return Role::MenuItem; }

protected:
    /// Accessibility: name text(), expandable, expanded while its menu is open. Activate (while
    /// enabled, focusable or not) closes the open menu as a press on the title does, or opens it
    /// as Enter does (on its first item).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    /// Menu bar titles are never Tab stops: F10 and Alt mnemonics focus them.
    bool skipsTab() const override { return true; }

private:
    friend class MenuBar;
    friend class Menu;
    friend class Window;  // bar(), from a focused title to the focus before it (editTarget)
    /// The MenuBar it is a direct child of (null when moved elsewhere).
    MenuBar* bar() const;
    /// Checked while its menu isOpen() (Menu::openChanged).
    void syncChecked();
    /// Forgets the menu (destroyed, or being removed): no more links either way.
    void dropMenu();

    std::string text_;
    std::size_t mnemonicAt_ = std::string::npos;
    char32_t mnemonic_ = 0;
    Menu* menu_ = nullptr;
    ScopedConnection menuGone_, outConn_;
};

/// A row of titles (spacing 0) opening menus below them, the in-window menu bar (macOS too).
/// typeName "MenuBar", Role::MenuBar. Put it in a window first, then call addMenu.
///
/// Mouse: a click (press) on a title opens its menu, a press on the open title closes it. While a
/// menu of the bar is open, hovering another title switches to its menu. A press held after
/// opening a menu drags into it (Menu, press-drag-release): releasing over an item activates it,
/// releasing on the title leaves the menu open. While a menu is open, a press anywhere
/// on the bar is delivered as usual (the menus pass it through, Popup::setPassThrough): on
/// another title it switches menus, elsewhere on the bar it closes the open menu once the
/// widget under the pointer declined it. Focus stays where it was and returns there on close.
///
/// Keys: Left and Right in an open menu (Menu::navigateOut, also from a submenu) open the
/// previous or next title's menu, wrapping, from the keyboard. F10 (a window-scoped
/// KeyBinding::Fallback binding) focuses the first title and shows the mnemonics (not with
/// Context::appleModifiers()); there Left and Right move between titles (wrapping), Down, Enter
/// and Space (and the D-pad and A) open the focused title's menu on its first item, a letter or
/// digit is a mnemonic (below), and Escape or F10 returns focus to where it was before (nowhere,
/// through Window::clearFocus, when nothing was focused); a held F10 does not toggle. Focus
/// leaving the titles any other way ends bar mode too. Alt plus a title's mnemonic
/// (window-scoped Fallback bindings, one per letter or digit) opens that title's menu from the
/// keyboard; when several titles share it, they take focus in turn instead (bar mode, as F10),
/// and Enter or Down opens the focused one. In Apple modifier mode the handlers decline (checked when they fire), so the key
/// passes on. Being Fallback bindings, an application or window binding of the same key (an
/// Alt+F command) wins. While focus is inside an open Menu no binding fires, so Alt+mnemonic
/// does not switch menus then (use Left and Right).
///
/// In a right-to-left layout the titles go from the right to the left, and Left and Right go the way
/// they point: Left is the next title.
///
/// The menus are created in the window's overlay and belong to their titles: removing a title
/// (or the bar) removes its menu and its submenus. Moving the bar to another window (moveTo)
/// moves its menus (closed by the move) and their submenus into the new overlay and rebinds the
/// keys there.
class MenuBar : public Widget {
public:
    MenuBar();
    ~MenuBar() override;

    /// Appends a title (markup, as MenuItem) and returns its new, empty menu, created in this
    /// window's overlay. Throws std::logic_error outside a window
    /// ("wb::MenuBar: add the bar to a window before adding menus").
    Menu& addMenu(std::string text);
    /// Whether the titles underline their mnemonics: the bar has the keyboard (F10), not in Apple
    /// modifier mode.
    bool mnemonicsShown() const;

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "MenuBar"; }
    Role role() const override { return Role::MenuBar; }

protected:
    void windowChanged(Window* old) override;

private:
    friend class MenuBarItem;
    friend class Menu;  // a held press switching titles (openMenu)
    friend class Window;  // savedFocus_ (editTarget)
    /// The visible, enabled titles that have a menu, in order.
    std::vector<MenuBarItem*> titles() const;
    /// The title whose menu is open, or null.
    MenuBarItem* openTitle() const;
    /// Opens t's menu (from the keyboard: on its first item), switching from another open menu
    /// of the bar; focus will return where it was before the bar or that menu took it. `press`:
    /// the switched-from menu holds that press (press-drag-release), which moves to the new one.
    void openMenu(MenuBarItem& t, bool fromKeyboard, const PointerEvent* press = nullptr);
    /// The title `step` places from `from` among titles(), wrapping (null when there is none).
    MenuBarItem* stepFrom(const MenuBarItem* from, int step) const;
    /// F10: focuses the first title, remembering the focus (F10 on a title leaves instead).
    bool enterKeyboard();
    /// Focuses t, entering bar mode (remembering the focus) unless a title already has focus.
    bool enterAt(MenuBarItem& t);
    /// The title of this bar that has focus, or null.
    MenuBarItem* focusedTitle() const;
    /// Bar mode ended: the focus from before it is no longer needed. No user code.
    void forgetSavedFocus();
    /// Focuses t (titles are focusable only during this call or while they have focus).
    void focusTitle(MenuBarItem& t);
    /// Escape or F10 on a title: focus goes back to where it was before bar mode, or nowhere
    /// (Window::clearFocus) when nothing was focused then.
    void leaveKeyboard();
    /// Alt plus c, or a plain c on a focused title: opens the first title with that mnemonic.
    bool mnemonicKey(char32_t c);
    /// A title's menu emitted navigateOut.
    void navigateOut(MenuBarItem& from, int dir);
    void rebind();

    std::vector<KeyBinding> bindings_;
    bool focusing_ = false;            ///< inside focusTitle
    Widget* savedFocus_ = nullptr;     ///< the focus from before F10
    ScopedConnection savedGone_;
};

/// @}

}  // namespace wb
