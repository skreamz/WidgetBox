# WidgetBox Layer 2a-2: Editor Chrome (menus, toolbar, splitter, dialog, toasts) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The editor's chrome, bound to the 2a-1 command system: menus (accelerators, submenus, checked and radio items, separators, keyboard navigation), a menu bar, context menus, a toolbar, a splitter, modal dialogs and toast notifications, all themeable through `.wbtheme` and the editor density preset. An `editor_shell` example composes them.

**Architecture:**
- **Popups grow chains:** a popup can have an owner popup (a submenu), can open at a point (a context menu), and can let one widget take Downs without dismissing (the menu bar). Menus stay in their window's overlay (Decisions).
- **Menu** is a Popup holding a ScrollArea of `MenuItem`s bound to `Command`s or plain actions; submenus are owned Menus in the same overlay. **MenuBar** is a row of `MenuBarItem`s that switch menus by hover and arrows, with F10 and Alt mnemonics as window-scoped `KeyBinding`s. Context menus attach with `Widget::setContextMenu`.
- **Toolbar** lays out `ToolButton`s (one per Command) and any widget, as one Tab stop with arrow-key roving. **Splitter** sizes panes between draggable handles. **Dialog** fills the overlay as a scrim with a centred card and makes the window modal through a core modal stack. **Toasts** live in a pass-through stack in the overlay.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§6 "2a", §6 "Commands and shortcuts", §7 "Layer 1 popups and overlay"), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md`. **Depends on** `2026-10-24-layer2a-foundations.md` (2a-1), which must be merged first; its Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2a-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core, ASCII public headers, `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, `RESOURCE_LOCK gpu` for GPU tests, Android only through `cmake -DJOB=android -P tools/ci/run.cmake`, layout units, counted (not timed) performance tests.
- **Theme rules:** every task that adds built-in rules adds them, in the same task, to `src/core/themes_builtin.cpp` (in `addRules`), to `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and every new (type, tag, part) triple to `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. The golden tests derive triples from `Theme::selectors()` and fail otherwise. Rules below use `highlight = alpha(primary, 0x33)` (`alpha($primary, 20%)` in the file), `hoverMix`/`pressMix` as in `addRules`, and the 2a-1 tokens.
- New widgets follow Layer 1's patterns: parts for composite looks (no raw pointers to children the user can remove), `ColorMix` state tints, `ScopedConnection` members for every cross-object link, auto-close marked during arrange and run after it, `inkBounds()` for anything drawn outside bounds, `holdsCapture()` before acting on a release, `focusChanged()` for internal focus bookkeeping, timers cancelled on hide and in the destructor.
- **Layout rule (2a-1 Task 2):** every new container (Menu list, MenuBar, Toolbar, Dialog card, ToastStack, Splitter) places its children with `measureCached`/`arrangeCached`; only `Popup::place` and the window roots call `measure`/`arrange` directly. Task 8 re-runs 2a-1 Task 2's grep.
- **Target:** all of 2a-2 lives in `widgetbox::core` (no new target, install component or test executable). Core input and focus routing call `Menu`, and the widgets use core's uninstalled `src/core` text and layout helpers (`detail::measureText`/`paintText`, `layout_detail.hpp`). This amends design §6.1 for the 2a chrome, as 2a-1 did for foundations. `widgetbox::editor` stays reserved, to be decided at the 2c/2d preflight.
- Builds: `build` (GCC), `build-clang`, `build-text-asan` (ASan).

## Review Focus

1. **A command's handler opens a dialog or removes the menu that triggered it.** The menu chain is already closed and focus restored before the command runs, so the dialog keeps focus and nothing dangles. Test: Task 2, "clicking an item closes the menu and then triggers its command" and "removing the menu from an item's action is safe".
2. **A right-click while a context menu is already open.** The second menu opens at once at the new point, not after a second click. Test: Task 3, "a right click outside an open context menu opens the next one at once".
3. **A dialog opened while a dropdown or menu is open, or a toast arriving under a dialog.** Popups below the dialog close; the dialog's own dropdowns work; the toast's close part still works. Tests: Task 6, "popups open before the dialog close when it opens" and "a dropdown inside a dialog opens above it and works"; Task 7, "a toast posted while a dialog is open is shown above it and its close part works".
4. **The window shrinks below the splitter's minimum pane sizes, or a menu is taller than the window.** Panes clamp without negative sizes; the menu scrolls inside the window. Tests: Task 5, "a splitter narrower than its minimums gives no pane a negative size"; Task 2, "a menu taller than the window scrolls".
5. **A typing user hits a menu mnemonic or an Alt shortcut inside a text field.** Plain letters type (2a-1 rule); Alt+letter opens the menu bar menu only when no binding or widget took it (the mnemonics are `Fallback` bindings, so an application Alt+F command wins). Tests: Task 3, "Alt plus a mnemonic opens that menu with its first item focused" and "an application Alt+F command beats the File mnemonic".

---

## Decisions

- **Target: `widgetbox::core`.** Menus, menu bar, context menus, toolbar, splitter, dialog and toasts all go in core. Reasons: core routing calls `Menu` (`input.cpp` opens context menus and applies the Menu-chain dismiss rule; `focus.cpp` suppresses bindings in an open Menu and handles Menu key and Shift+F10; `Widget::setContextMenu`); the widgets use core-internal text and layout helpers that are not installed; the L2 spec calls them general building blocks, as Layer 1 widgets were. This amends design §6.1 for the 2a chrome. `widgetbox::editor` stays reserved for later sub-plans whose parts need no core hooks or bring their own dependencies; 2c docking and 2d inspector and file dialogs decide at their own preflights. Cost: core grows by about six translation units (`menu.cpp` is always linked); every Widget grows by a `Menu*` and a `ScopedConnection`; moving these into `widgetbox::editor` later would break core-only consumers.
- **Menus and dropdowns stay inside their window** (design §7 asks 2a to decide). They do not open as OS popup windows when they would overflow; they flip, clamp, and scroll (a menu or list taller than the window scrolls). Reasons:
  - **Wayland:** a popup surface (`xdg_popup`) needs a parent, an input-serial grab and a compositor-side positioner, and the compositor may dismiss it at any time. That is a second focus and dismissal model next to the overlay's, on the platform the user develops on.
  - **Embedded mode:** the host's platform adapter would have to create popup windows. Many hosts (a game engine with one swapchain) cannot, so in-window popups are needed anyway, and two code paths would diverge in look and behaviour.
  - **Mobile:** one window; impossible there.
  - **The Layer 1 overlay model:** popups share their window's draw list, input routing, focus, scoped theme and DispatchGuard rules. An OS popup splits those across windows and needs cross-window pointer capture, which 2c is building for tear-off.
  - **Revisit in 2c:** when `PlatformBackend` gains 2c's queryable capabilities, an opt-in `Popup` mode may use a borderless OS window where the platform reports support. In-window stays the default and the fallback.
- **Menu bar in-window everywhere**, including macOS (no global NSMenu): WidgetBox draws everything (overall design §3). Mnemonics are off when `Context::appleModifiers()` is true (Alt+letter types characters on macOS).
- **Popup chains** (core, Task 1).
  - `Popup::setOwner(Popup*)`: an owned popup is part of its owner's chain. Closing a popup first closes the open popups it owns (innermost first, each emitting `closed`). Destroying the owner closes them.
  - Focus return: `Popup::close` focuses `focusReturnTarget()`, a protected virtual that defaults to the anchor; `Menu` overrides it (see Menus).
  - Light dismiss: a Down inside any open popup of the topmost dismissible popup's chain is not a dismiss. A Down outside the chain closes the chain's root (and so all of it) and is consumed, except that a secondary-button Down that dismissed a **Menu** chain is then routed as usual (so it can open another context menu). Escape still closes only the topmost popup.
  - `Popup::setPassThrough(Widget*)`: a Down inside that widget's visible bounds neither dismisses nor is consumed.
  - `Popup::openAt(anchor, point)`: the top-left at `point` (window layout units); flips left (right edge at `point.x`) or up (bottom edge at `point.y`) when it does not fit, then clamps. The point stays fixed while open; the anchor still supplies the theme, focus return and auto-close.
- **Menus.**
  - Items are `MenuItem`s, built by the Menu, never by user code (a passkey: `MenuItem` has a public constructor taking `MenuItem::Passkey`, whose own constructor is private with `Menu` as a friend, so `insert<MenuItem>(i, Passkey{}, ...)` works inside `Menu` and `attach` stays private). A command item follows its command's label, shortcut, enabled, checked, group and icon through `changed`; on `removed` it disables itself and keeps its last text. An action item has a label, a function and an optional shortcut shown (not bound).
  - Before a menu opens, every bound command's `update()` runs.
  - Focus: when the chain root opens, the Menu records the window's focused widget (outside the chain, held by a `ScopedConnection`). Closing returns focus there, else to the anchor (a right-clicked Panel is not focusable, and a MenuBar title should not keep focus). A menu opened by the mouse focuses the Menu itself so arrows work.
  - Activating an item closes the whole chain (focus returns per the rule above), then triggers the command or action, inside the same dispatch scope.
  - Columns: check 16, icon 16 + 6 (only when an item of that menu has an icon), the label, 24 of gap, the shortcut text right-aligned, the submenu arrow 12. Separators are `Separator` widgets (no new rule).
  - Hover focuses the hovered enabled item (one highlight for mouse and keys). Hovering an item with a submenu opens it after 0.3 s (a Context timer, cancelled on hover change, close and destruction); hovering another item of the parent closes the open submenu at once. Press-drag-release selection is not in 2a (recorded below).
  - Keys: `MenuItem::handleEvent` handles Up/Down/Home/End/PageUp/PageDown itself and calls its menu's navigation, revealing the new item (the list's `ScrollArea` would otherwise consume Home/End/PageUp/PageDown when the offset changes; the `DropdownItem` precedent). The rest run in `Menu::handleEvent`, bubbled from the focused item. Up/Down move between enabled items and wrap, Home/End, Right opens a submenu on its first item, Left in a submenu closes it and focuses the parent item, Enter/Space activate. Left on a root menu or Right on an item without a submenu emits `navigateOut(-1 or +1)` (the MenuBar switches menus); a submenu forwards `navigateOut` to its chain root, which emits it. Tab closes the whole chain (focus returns as above) and is not consumed; D-pad up/down/left/right and A follow the arrow and Enter rules. A letter key with no Ctrl or Super is a mnemonic: one match activates it (or opens its submenu), several matches move focus to the next of them.
  - Labels: the markup (`&` marks the mnemonic, `&&` is a literal `&`) is defined in 2a-1 Task 5 (`Command::label()`, `Command::plainLabel()`). The mnemonic is underlined (1 unit, foreground colour) only while the menu shows mnemonics: opened from the keyboard, and not in Apple modifier mode.
  - While focus is inside an open Menu, no key binding fires (2a-1 routing gains this check). So Alt+mnemonic does not switch bar menus while a menu has focus (accepted, documented).
  - A Menu's `windowChanged` moves its submenus (closed at that point) into its new overlay and keeps their owner; the `setOwner` same-window check applies when `setOwner` is called.
- **Context menus.** `Widget::setContextMenu(Menu*)` (null clears; the widget holds a `ScopedConnection` on the menu's `destroyed`). A secondary-button (button 2) mouse or pen Down is routed as usual, then the hit widget's nearest ancestor-or-self with a context menu in the same window shows it at the pointer (`aboutToOpen(target, point)` first, so the host can fill it). `Key::Menu` or `Shift+F10`, unhandled by the focused widget, show the focused widget's nearest context menu below it from the keyboard (before key bindings). Touch long-press is Layer 4.
- **MenuBar.** Click a title to open its menu below it (the title gets `Checked` while open); click it again to close. While a menu is open, hovering another title switches menus, and `navigateOut` moves to the previous or next title (wrapping), opened from the keyboard. Its menus pass Downs on the bar through (`setPassThrough(bar)`). F10 (a window-scoped `Fallback` binding) focuses the first title and shows mnemonics; in that mode Left/Right move between titles, Down/Enter/Space open the menu on its first item, Escape returns focus to where it was. Alt+mnemonic (window-scoped `Fallback` bindings; the handlers check `context()->appleModifiers()` when they fire and return false in Apple mode so the binding passes on, since `setAppleModifiers` has no change signal; so a user's application-scope Alt+F command beats the File mnemonic) opens that title's menu from the keyboard. Bindings are rebuilt in `windowChanged`, and the menus move to the new overlay with the bar (`moveTo` has already closed any open menu, so only closed popups move). `MenuBarItem` is not a Tab stop (`skipsTab()`, Task 4); F10 and Alt focus titles through `focus()`. `MenuBarItem` is built only by the bar (`MenuBarItem::Passkey`, as `MenuItem`).
- **Toolbar.** A `Toolbar` lays out its children in a row (or column), spacing 2. Items past its end are clipped (`clipsChildren`); `setWrap(true)` flows them onto further rows instead. An overflow menu is deferred to 2c (recorded below). ToolButtons are icon-only when their command has an icon and text-only otherwise (`setShowText(true)` shows both). Their tooltip is the command's `plainLabel()` plus the shortcut text in parentheses, unless the user set one.
  - **One Tab stop with roving arrows:** a core hook `virtual bool Widget::skipsTab() const` (default false) removes a focusable widget from Tab order only. A ToolButton skips Tab unless it is its toolbar's current item (the one focused last, else the first enabled). Left/Right (Up/Down when vertical) bubbled to the Toolbar move focus to the previous/next focusable item, wrapping, and are consumed.
  - **Radio arrow keys** (notes, 1e-1 final review) use the same hook: arrows move focus to the previous/next enabled, visible Radio sibling (wrapping) and check it; an unchecked Radio skips Tab while a sibling is checked.
- **Splitter.** Panes are its children; handles sit between visible panes. Handle hit thickness 6 (16 for touch, through `claimsPointerAt`'s pointer type), cursor `ResizeH` (horizontal splitter) or `ResizeV`. Dragging handle *i* moves only panes *i* and *i+1*, clamped to their `layout().minSize` along the axis. On resize, panes with `layout().stretch > 0` absorb the change by stretch; with none, every pane scales proportionally. When the room is below the sum of minimums, panes shrink proportionally to 0, never negative. The hovered or dragged handle is drawn with the animated `handle` part style; the others with the resting resolution of that part. Keyboard resizing is deferred to 2c, with dock splitters.
- **Modal layer** (core, Task 6). `Window::pushModal(Widget&)`, `popModal(Widget&)`, `Widget* modal() const`. While a modal is set: focus order and `Widget::focus()` are limited to the modal's subtree plus overlay children stacked after it; application and window key bindings do not fire, and widget-scoped ones fire only for scopes inside that region; popups open below the modal close when it is pushed; hiding or destroying the modal pops it (purged by `onSubtreeUnavailable`).
- **Dialog.** A `Dialog` is an overlay child that fills the window (anchors 0 to 1): its own background is the scrim, and it swallows pointer input outside its card. The card (part `card`) is centred, at least 320 wide when that fits, at most 90 % of the window on each axis (the 90 % cap wins below about 356 wide); the title (part `title`) sits at its top. User children are laid out as a column (spacing 8) inside the card; `addButton` adds to a trailing Row tagged `dialog-buttons` (right-aligned, spacing 8), creating it when the last child is not one. No pointer to that row is kept. Escape bubbling to the dialog rejects (unless `setEscapeRejects(false)`). A new Dialog is hidden (as `Popup` is); `open()` shows it and `close()` hides it. `open()` focuses the default (`primary`) button when there is one, else the first focusable descendant, else the dialog. `Dialog::handleEvent` acts on Enter (clicking the first `primary`-tagged button in the row) only when focus is the dialog itself or a descendant whose role is not Button, Checkbox, Radio, Dropdown or ToolButton; otherwise it returns false and the focused control activates. Enter in a TextField submits the field only (documented). There is no blocking `exec()`: results arrive through `finished(int)`. `showMessage` builds a dialog that removes itself after finishing.
- **Toasts.** `notify(window, text, options)` adds a `Toast` to the window's `ToastStack` (an internal overlay child found by `typeName()`, never stored; it fills the overlay inset by 16, is not hit-test visible, and is raised on every notify, so toasts show above an open dialog and stay clickable; `Dialog::open` raises the toasts again after raising itself, through an internal `detail::raiseToasts(Window&)`, not installed). A Down on a toast while a menu is open dismisses the menu and is consumed (the toast is not a popup; documented). Toasts are 360 wide (the window width minus 32 when narrower), stacked from the bottom-right upward, newest at the bottom, 8 apart, at most 4 shown (the rest wait in order). Default 4 s; a value that is not positive and finite keeps the toast until closed. A mouse, pen or touch hover pauses the timer (a finger's hover lasts while it is down), which resumes with the remaining time, through the core hook `Widget::hoverWithinChanged(bool)` (Task 7); a waiting toast starts its timer when shown. Toasts never take focus, including clicks on the action button (an internal non-focusable Button subclass). Kinds are tags `info` (default), `success`, `warning`, `error`, which colour the `accent` part (a 3-unit bar on the left). The `close` part (an x, 16 square, top right) closes it. Enter and exit animations are Layer 3.
- **Out of scope, recorded:** OS popup windows (2c revisit), press-drag-release menu selection and toolbar overflow menus (2c, with docked panel toolbars), splitter keyboard resizing (2c), touch long-press context menus (Layer 4), toast animations (Layer 3), dialog dragging and resizing (2d, with file dialogs).

---

## File Structure

```
include/widgetbox/widget.hpp      Role additions, skipsTab, hoverWithinChanged, setContextMenu/contextMenu
include/widgetbox/context.hpp     Window::pushModal/popModal/modal, modal stack
include/widgetbox/popup.hpp       openAt, setOwner/owner, setPassThrough, focusReturnTarget
include/widgetbox/menu.hpp        (new) MenuItem, Menu, MenuBarItem, MenuBar
include/widgetbox/toolbar.hpp     (new) ToolButton, Toolbar
include/widgetbox/splitter.hpp    (new) Splitter
include/widgetbox/dialog.hpp      (new) Dialog, showMessage
include/widgetbox/toast.hpp       (new) ToastKind, ToastOptions, Toast, notify
include/widgetbox/widgets.hpp     Radio comment (arrow keys)
include/widgetbox/widgetbox.hpp   includes the new headers
src/core/popup.cpp, input.cpp, focus.cpp, widget.cpp, toggles.cpp, text_field.cpp, themes_builtin.cpp
src/core/menu.cpp, menu_bar.cpp, toolbar.cpp, splitter.cpp, dialog.cpp, toast.cpp   (new)
CMakeLists.txt                    WIDGETBOX_CORE_SOURCES
examples/editor_shell/main.cpp    (new), examples/CMakeLists.txt
examples/theme_switcher/themes/widgets.wbtheme
tests/core/test_popup.cpp, test_menu.cpp, test_menu_bar.cpp, test_toolbar.cpp, test_toggles.cpp,
  test_splitter.cpp, test_dialog.cpp, test_toast.cpp (new as named), test_theme_file_examples.cpp
README.md, docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Popup chains, opening at a point, pass-through; Role values

**Files:**
- Modify: `include/widgetbox/popup.hpp`, `include/widgetbox/widget.hpp` (Role), `include/widgetbox/context.hpp`, `src/core/popup.cpp`, `src/core/input.cpp` (light dismiss)
- Test: `tests/core/test_popup.cpp`

**Interfaces:**
- Produces (widget.hpp): `Role` appends `Menu, MenuItem, MenuBar, Toolbar, ToolButton, Splitter, Dialog, Toast`. All of 2a-2 uses these.
- Produces (popup.hpp):
  - `Popup& openAt(Widget& anchor, Vec2 windowPoint)`: same refusals and throws as `open`.
  - `Popup& setOwner(Popup* owner)`, `Popup* owner() const`: throws `std::logic_error` when the chain would loop or the owner is in another window. Holds `ScopedConnection ownerGone_`.
  - `Popup& setPassThrough(Widget* w)`, `Widget* passThrough() const`: holds `ScopedConnection passGone_`.
  - Private: `std::optional<Vec2> point_` (set by `openAt`, cleared by `open`).
  - `protected: virtual Widget* focusReturnTarget() const`: default the anchor; `close()` focuses it. `Menu` overrides it in Task 2.
- Produces (context.hpp, private): `Window::popupDismissedAt` returns the chain root to close and whether the Down must still be routed (a `struct Dismiss { Popup* root; bool route; }`).

- [ ] **Step 1: Write the failing tests** (`test_popup.cpp`):
  - "openAt places the popup's top-left at the point": window 400x300, point (50, 60): `bounds().x == 50`, `bounds().y == 60`.
  - "openAt flips left and up at the window's right and bottom edges": window 200x200, a 60x40 popup at (190, 190): `bounds() == Rect{130, 150, 60, 40}`.
  - "openAt keeps the point when the anchor moves".
  - "a Down inside an owned popup's chain does not dismiss it": root popup and an owned one; a Down in the root keeps both open and is delivered.
  - "a Down outside the chain closes the whole chain, innermost first": the `closed` log is `owned`, `root`; the Down is not delivered.
  - "Escape closes only the topmost popup of a chain".
  - "closing an owner closes its owned popups" and "destroying an owner closes its owned popup" (ASan).
  - "a Down inside the pass-through widget is delivered and does not dismiss".
  - "an owner cycle throws logic_error".
  - "close focuses focusReturnTarget, which defaults to the anchor": a test Popup subclass overriding it sends focus to another widget.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `Popup::openAt`.
- [ ] **Step 3: Implement** as specified. The secondary-button rule for Menu chains is added in Task 3 (it needs `Menu`).
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "popup|overlay|dropdown|tooltip" --output-on-failure`, then the whole suite and `ctest --test-dir build-text-asan -R popup`.
- [ ] **Step 5: Commit.** `feat(core): popup owner chains, openAt with flip and clamp, pass-through widgets; Role values for the editor chrome`

---

### Task 2: Menu and MenuItem

**Files:**
- Create: `include/widgetbox/menu.hpp` (Menu and MenuItem; MenuBar lands in Task 3), `src/core/menu.cpp`, `tests/core/test_menu.cpp`
- Modify: `src/core/focus.cpp` (no binding fires while focus is inside an open Menu), `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 (`openAt`, `setOwner`, `focusReturnTarget`); `Command`, `Shortcut::text`, `Context::appleModifiers()`, `Icon` (2a-1 Tasks 4-5); `ScrollArea`, `Separator`. Lives in core (Global Constraints, Target): it uses `detail::measureText`/`paintText` and `layout_detail.hpp`, and `input.cpp` and `focus.cpp` call it.
- Produces (menu.hpp):
  - `class MenuItem : public Widget`: `const std::string& text() const` (without `&` marks), `Command* command() const`, `Menu* submenu() const`, `std::string shortcutText() const`, `char32_t mnemonic() const` (0 for none). typeName `"MenuItem"`, `Role::MenuItem`, focusable, `styleParts()` `{"check", "shortcut", "arrow"}`. `handleEvent` handles Up/Down/Home/End/PageUp/PageDown itself and calls its menu's navigation (revealing the new item). Constructed only by Menu through a passkey: a public constructor whose first parameter is `MenuItem::Passkey`, a type with a private constructor and `Menu` as a friend, so `insert<MenuItem>(i, Passkey{}, ...)` works inside `Menu` (C2).
  - `class Menu : public Popup`: typeName `"Menu"`, `Role::Menu`, focusable.
    - `MenuItem& addCommand(Command& c)`; `MenuItem& addAction(std::string text, std::function<void()> fn, std::optional<Shortcut> shown = std::nullopt)`; `Menu& addSubmenu(std::string text)` (throws `std::logic_error` outside a window); `Separator& addSeparator()`; `void clear()`.
    - `Menu& showBelow(Widget& anchor, bool fromKeyboard = false)`, `Menu& showAt(Widget& target, Vec2 windowPoint, bool fromKeyboard = false)`: emit `aboutToOpen(target, point)` (the anchor's bottom-left for `showBelow`), run the commands' `update()`, open, and with `fromKeyboard` focus the first enabled item and show mnemonics.
    - `bool mnemonicsShown() const`.
    - `Signal<Widget&, Vec2> aboutToOpen;`, `Signal<int> navigateOut;`.
  - Overrides: `focusReturnTarget()` (the widget focused when the chain root opened, held by a `ScopedConnection` and recorded outside the chain, else the anchor; a mouse-opened menu focuses the Menu itself), `windowChanged` (moves its closed submenus into its new overlay, keeping their owner). A submenu forwards `navigateOut` to its chain root, which emits it. Tab closes the whole chain and is not consumed.
  - Private: `ScrollArea* list_` with `ScopedConnection listGone_`; a submenu pointer per item with `ScopedConnection submenuGone_`, and `~MenuItem` removes its submenu (the Dropdown pattern); the hover timer id, cancelled on close and in `~Menu`.
- Built-in rules (and widgets.wbtheme, and triples `Menu`, `MenuItem`, `MenuItem::check`, `MenuItem::shortcut`, `MenuItem::arrow`):
  - `Menu {background surfaceRaised, border border, borderWidth 1, radius radiusMd, padding all(4), shadow elevation2}`
  - `MenuItem {background transparent, foreground text, radius radiusSm, padding {itemPadX, itemPadY, itemPadX, itemPadY}, transitionSeconds}`; `MenuItem:hover {background highlight}`; `MenuItem:focus {background highlight}`; `MenuItem:disabled {foreground textMuted}`
  - `MenuItem::check {foreground text}`, `MenuItem::shortcut {foreground textMuted}`, `MenuItem::arrow {foreground textMuted}`

- [ ] **Step 1: Write the failing tests** (`test_menu.cpp`; `setAppleModifiers(false)` unless noted; the menu is `w.overlay().add<wb::Menu>()`):
  - "a menu lists command items with their shortcut text": `Primary+S` gives `shortcutText() == "Ctrl+S"`; with Apple modifiers `"⌘S"`.
  - "clicking an item closes the menu and then triggers its command": a log records `closed` before `triggered`; focus is back on the anchor (the test focuses the anchor first).
  - "a context menu on a non-focusable panel returns focus to the TextField that had it": `showAt(panel, point)` with a TextField focused; after the menu closes the TextField is focused.
  - "Tab closes an open menu": the whole chain closes, focus moves on, and the Tab is not consumed.
  - "Right on a leaf item of a submenu emits navigateOut once from the chain root".
  - "a disabled command's item is disabled and skipped by arrows".
  - "a checkable command shows checked and toggles": the item has the `Checked` state; after clicking, the command is unchecked and so is the item on the next open.
  - "radio commands in a group check one item".
  - "Down, Up, Home and End move between enabled items and wrap".
  - "Right opens a submenu on its first item and Left closes it back to the parent item".
  - "hovering a submenu item opens it after 0.3 s": not open after `update(0.29)`, open after `update(0.02)`.
  - "Escape closes a submenu first, then the menu, and focus returns to the anchor".
  - "a mnemonic letter activates its item, and repeated mnemonics cycle": items `&Save`, `&Select`, `&Open`: `S` focuses Save, `S` again focuses Select, `O` activates Open.
  - "&& is a literal ampersand": `text() == "Fish & Chips"` from `"Fish && Chips"`.
  - "mnemonics are underlined only when opened from the keyboard": the underline quad count is 0 after `showBelow(a)` and 1 per item after `showBelow(a, true)`; 0 with Apple modifiers.
  - "the updater runs before the menu opens": the item's text is `"Undo Move"` after the updater set it.
  - "a shortcut does not fire while a menu is open": an application `Primary+S` command, focus on an item, Ctrl+S: not triggered.
  - "a menu taller than the window scrolls": 60 items in a 200-high window: `bounds().h <= 200`; End makes the last item's `visibleBounds()` non-empty and focus is on the last item.
  - "removing a command while its item is shown is safe" (ASan): the item becomes disabled.
  - "removing the menu from an item's action is safe" (ASan).
  - "a submenu goes with its parent menu": removing the parent menu drops the overlay child count by two (menu and submenu).
  - "clear() removes the item's submenu": `clear()` drops the overlay child count by one.
  - "a separator is not focusable and has the Separator style".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/menu.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places. The menu list places its items with `measureCached`/`arrangeCached`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "menu|theme" --output-on-failure`, the whole suite, `ctest --test-dir build-text-asan -R menu`.
- [ ] **Step 5: Commit.** `feat(core): Menu and MenuItem with commands, submenus, check and radio items, keys and mnemonics`

---

### Task 3: MenuBar and context menus

**Files:**
- Create: `src/core/menu_bar.cpp`, `tests/core/test_menu_bar.cpp`
- Modify: `include/widgetbox/menu.hpp`, `include/widgetbox/widget.hpp` (`setContextMenu`), `src/core/widget.cpp`, `src/core/input.cpp` (secondary Down; the Menu-chain dismiss rule), `src/core/focus.cpp` (Menu key, Shift+F10), `src/core/text_field.cpp` (Alt letters pass through), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2 (`Menu::showBelow`, `showAt`, `navigateOut`), Task 1 (`setPassThrough`), 2a-1 (`bindKey`, `KeyBinding`, `windowChanged`, `moveTo`).
- Produces (menu.hpp):
  - `class MenuBarItem : public Widget`: `const std::string& text() const`, `Menu* menu() const`. typeName `"MenuBarItem"`, `Role::MenuItem`, focusable. Built only by `MenuBar` through `MenuBarItem::Passkey` (a public constructor taking it; the passkey's constructor is private with `MenuBar` a friend), so `insert<MenuBarItem>(i, Passkey{}, ...)` works inside `MenuBar`. Its menu returns focus per Task 2 (to the widget focused before opening, not the bar).
  - `class MenuBar : public Widget`: `Menu& addMenu(std::string text)` (throws `std::logic_error("wb::MenuBar: add the bar to a window before adding menus")` outside a window). Laid out as a row, spacing 0. typeName `"MenuBar"`, `Role::MenuBar`. Holds `std::vector<KeyBinding>`; overrides `windowChanged` (moves its menus, rebinds). The Alt-mnemonic handlers check `context()->appleModifiers()` when they fire and return false in Apple mode.
  - `TextField::handleKey` (`src/core/text_field.cpp`): for Key A, C, V, X, Z and Space it consumes only a plain key, Shift, or a Ctrl/Super shortcut; with Alt and neither Ctrl nor Super it returns false (the text, if any, still arrives as a TextInputEvent). Without this, Alt+letter mnemonics never reach routing while a field is focused.
- Produces (widget.hpp): `Widget& setContextMenu(Menu* m)`, `Menu* contextMenu() const`; private `Menu* contextMenu_` and `ScopedConnection contextMenuGone_`.
- Built-in rules (and widgets.wbtheme, and triples `MenuBar`, `MenuBarItem`):
  - `MenuBar {background surface, padding {4, 2, 4, 2}}`
  - `MenuBarItem {background transparent, foreground text, radius radiusSm, padding {itemPadX, itemPadY, itemPadX, itemPadY}, transitionSeconds}`; `MenuBarItem:hover {background highlight}`; `MenuBarItem:checked {background highlight}`; `MenuBarItem:focus {background highlight}`

- [ ] **Step 1: Write the failing tests** (`test_menu_bar.cpp`):
  - "clicking a title opens its menu below it and clicking again closes it": the menu's `bounds().y == title.bounds().y + title.bounds().h + 4`; the title has `Checked` while open.
  - "hovering another title while a menu is open switches menus".
  - "Right and Left in an open menu move to the next and previous title's menu, wrapping": including Right on a leaf item of an open submenu.
  - "F10 focuses the first title and Escape returns focus".
  - "Alt plus a mnemonic opens that menu with its first item focused": `&File` opens on Alt+F with a TextField focused; with `setAppleModifiers(true)` Alt+F does nothing, also when Apple mode is switched on after the bar was built.
  - "Alt+V opens &View with a TextField focused": a menu `&View` and a focused TextField; Alt+V opens it (the field's Alt+V is not consumed).
  - "an application Alt+F command beats the File mnemonic": an application-scoped `Alt+F` command and a `&File` menu: Alt+F triggers the command and the menu stays closed; with no such command Alt+F opens the menu.
  - "a click on the bar while a menu is open is delivered, not swallowed".
  - "a MenuBar moved to another window takes its menus and bindings along": an open menu is closed by the move, then Alt+F in window 2 opens the menu in window 2's overlay; in window 1 it does nothing; a submenu opened in window 2 works (submenus move with their menu).
  - "addMenu outside a window throws logic_error".
  - "MenuBarItem cannot be built by user code": the passkey constructor is not callable outside `MenuBar` (checked with `std::is_constructible` on `MenuBarItem` from no `Passkey`).
  - "removing the bar while a menu is open is safe" (ASan).
  - "a right click opens the nearest context menu at the pointer after the Down is delivered": a log records the target's Down before `aboutToOpen`; the menu's top-left is the pointer.
  - "the Menu key and Shift+F10 open the focused widget's context menu below it with the first item focused".
  - "a right click outside an open context menu opens the next one at once".
  - "a context menu in another window is ignored".
  - "clearing or destroying the context menu leaves the widget safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::MenuBar`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places. The bar places its titles with `measureCached`/`arrangeCached`; the Alt mnemonics and F10 are bound with `KeyBinding::Fallback`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "menu|popup|theme" --output-on-failure`, the whole suite, `ctest --test-dir build-text-asan -R menu`.
- [ ] **Step 5: Commit.** `feat(core): MenuBar with hover switching, F10 and Alt mnemonics; context menus by right click, Menu key and Shift+F10`

---

### Task 4: Toolbar and ToolButton; Tab stops and Radio arrow keys

**Files:**
- Create: `include/widgetbox/toolbar.hpp`, `src/core/toolbar.cpp`, `tests/core/test_toolbar.cpp`
- Modify: `include/widgetbox/widget.hpp` (`skipsTab`), `src/core/focus.cpp` (Tab order filters it in `navigateTab` only, not in `focusOrder()`, which spatial navigation also uses), `include/widgetbox/menu.hpp` and `src/core/menu_bar.cpp` (`MenuBarItem::skipsTab`), `include/widgetbox/widgets.hpp` and `src/core/toggles.cpp` (Radio), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_toggles.cpp`

**Interfaces:**
- Consumes: `Command`, `Icon`, `Shortcut::text` (2a-1); Task 3's `MenuBarItem`.
- Produces (widget.hpp): `protected: virtual bool skipsTab() const { return false; }` (Window is a friend and reads it). `MenuBarItem` overrides it to return true (menu bar titles are not Tab stops; F10 and Alt still focus them through `focus()`).
- Produces (toolbar.hpp):
  - `class ToolButton : public Widget`: `explicit ToolButton(Command& c)`, `Command* command() const`, `ToolButton& setShowText(bool)`. Follows the command like MenuItem (enabled, checked, label, icon; disabled on `removed`); a click triggers it. typeName `"ToolButton"`, `Role::ToolButton`, focusable. Icon drawn centred, tinted with `style().foreground` when monochrome; text right of it with a gap of 4.
  - `class Toolbar : public Widget`: `explicit Toolbar(Orientation o = Orientation::Horizontal)`, `ToolButton& addCommand(Command& c)`, `Separator& addSeparator()` (vertical in a horizontal toolbar), `Toolbar& setSpacing(float)` (default 2), `Toolbar& setWrap(bool)`. Clips its children. typeName `"Toolbar"`, `Role::Toolbar`.
- Radio: `handleEvent` consumes Left/Up and Right/Down as in Decisions; `skipsTab()`.
- Built-in rules (and widgets.wbtheme, and triples `Toolbar`, `ToolButton`):
  - `Toolbar {background surface, padding all(2)}`
  - `ToolButton {background transparent, foreground text, radius radiusSm, padding all(controlPadY), transitionSeconds}`; `ToolButton:hover {background highlight}`; `ToolButton:pressed {backgroundMix pressMix}`; `ToolButton:checked {background highlight, foreground primary}`; `ToolButton:disabled {foreground textMuted}`

- [ ] **Step 1: Write the failing tests:**
  - "a ToolButton follows its command's enabled, checked, label and icon".
  - "clicking a ToolButton triggers its command".
  - "a ToolButton's tooltip is the label with the shortcut text": `"Save (Ctrl+S)"` (a command labelled `"&Save"` gives the same: the tooltip uses `plainLabel()`); a user tooltip wins.
  - "a removed command disables its ToolButton" (ASan).
  - "icon-only when the command has an icon, text when it has none": measured width with a 16 icon and padding 6 is 28.
  - "Tab enters a toolbar once, at the last focused item": Tab order is `before`, (one item), `after`; after focusing item 3 by arrows, Tab from `before` lands on item 3.
  - "Left and Right move between toolbar items and wrap".
  - "a toolbar clips items past its end, and setWrap flows them onto a second row": width 100, five 28-wide buttons, spacing 2, padding 2: without wrap the fourth button's `visibleBounds().w` is less than 28; with wrap its `y` is the first's `y + 28 + 2`.
  - "menu bar titles are not Tab stops": Tab order across a MenuBar skips every `MenuBarItem`; `focus()` still focuses one.
  - test_toggles: "arrow keys move to and check the next radio in a group, wrapping" (each emits `toggled`); "Tab enters a radio group at its checked radio and leaves it"; "with no checked radio, Tab visits every radio"; "arrows skip disabled radios".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/toolbar.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places. The Toolbar places its items with `measureCached`/`arrangeCached`. Update Radio's header comment (arrow keys are no longer "Layer 2").
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "toolbar|toggle|focus|theme" --output-on-failure`, the whole suite.
- [ ] **Step 5: Commit.** `feat(core): Toolbar and ToolButton bound to commands, one Tab stop with roving arrows; Radio arrow keys`

---

### Task 5: Splitter

**Files:**
- Create: `include/widgetbox/splitter.hpp`, `src/core/splitter.cpp`, `tests/core/test_splitter.cpp`
- Modify: `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `measureCached`/`arrangeCached` (2a-1 Task 2), `Orientation`.
- Produces (splitter.hpp): `class Splitter : public Widget`:
  - `explicit Splitter(Orientation o = Orientation::Horizontal)` (Horizontal: panes side by side).
  - `std::vector<float> sizes() const` (visible panes' main sizes after the last layout), `Splitter& setSizes(std::vector<float>)` (applied at the next layout, scaled to fit), `Splitter& setHandleThickness(float)` (default 6).
  - `Signal<std::size_t> handleMoved;` (during a drag), `Signal<> sizesChanged;` (at the end of a drag, and after `setSizes` is applied). `arrange` runs no user code, so when it applies sizes it calls `requestAfterLayout()`, and `sizesChanged` is emitted from `afterLayout()`.
  - typeName `"Splitter"`, `Role::Splitter`, `styleParts()` `{"handle"}`, `cursor()` per hovered handle, `claimsPointerAt` for handles (pane children must not steal a touch within 8 of a handle's centre line).
- Built-in rules (and widgets.wbtheme, and triple `Splitter::handle`):
  - `Splitter::handle {background transparent, border border, borderWidth 1, transitionSeconds}` (a centred 1-unit line in `border`, the full handle filled with `background`); `Splitter::handle:hover {background alpha(primary, 0x66)}`; `Splitter::handle:pressed {background primary}`

- [ ] **Step 1: Write the failing tests** (`test_splitter.cpp`):
  - "a horizontal splitter gives panes their sizes and handles between them": width 306, `setSizes({100, 200})`: pane 0 `{0, 0, 100, h}`, pane 1 `x == 106`, `w == 200`.
  - "dragging a handle moves it and clamps to min sizes": drag from x 103 to 153 gives `sizes() == {150, 150}`; to x 0 with pane 0 `minSize.w = 40` gives 40.
  - "only the dragged handle's neighbours change size" (three panes).
  - "a resize goes to stretch panes": pane 1 `stretch = 1`, width 406: `{100, 300}`.
  - "without stretch a resize scales every pane": width 406: `{133.333, 266.667}` (Approx).
  - "a splitter narrower than its minimums gives no pane a negative size".
  - "setSizes is scaled to fit the available space".
  - "sizesChanged after setSizes is emitted after the layout pass, not inside arrange": a handler that reads `sizes()` sees the applied sizes; a counter inside a Leaf's `arrange` shows the handler ran after it.
  - "the cursor is ResizeH over a handle and Arrow over a pane" (FakePlatform cursor); vertical gives ResizeV.
  - "a touch within 8 units of a handle grabs the handle".
  - "the hovered handle uses the hover part style and the others the resting style".
  - "a hidden pane drops its handle".
  - "removing a pane from a sizesChanged handler is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/splitter.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places. Panes are placed with `measureCached`/`arrangeCached`; `arrange` applies sizes and calls `requestAfterLayout()`, and `afterLayout()` emits `sizesChanged`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "splitter|theme" --output-on-failure`, the whole suite, `ctest --test-dir build-text-asan -R splitter`.
- [ ] **Step 5: Commit.** `feat(core): Splitter with draggable handles, min sizes, stretch-weighted resize and touch slop`

---

### Task 6: Modal layer and Dialog

**Files:**
- Create: `include/widgetbox/dialog.hpp`, `src/core/dialog.cpp`, `tests/core/test_dialog.cpp`
- Modify: `include/widgetbox/context.hpp`, `src/core/focus.cpp` (focus order, `focus()` refusal, binding rules), `src/core/input.cpp` (nothing outside the modal region is hit), `src/core/popup.cpp` (purge, closing popups below), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Lives in core (Global Constraints, Target).
- Produces (context.hpp): `void Window::pushModal(Widget& w)` (throws `std::logic_error` unless `w` is in this window), `void Window::popModal(Widget& w)` (a no-op if not on the stack), `Widget* Window::modal() const` (topmost, or null).
- Produces (dialog.hpp):
  - `class Dialog : public Widget`: `explicit Dialog(std::string title = {})`; `static constexpr int Rejected = 0, Accepted = 1;`
  - `Dialog& open()` (throws `std::logic_error` unless a direct child of its window's overlay; shows and raises it, pushes the modal, focuses the default (`primary`) button, else the first focusable descendant, else the dialog itself; a no-op while open), `void close(int result)`, `void accept()`, `void reject()`, `bool isOpen() const`.
  - `Dialog& setTitle(std::string)`, `const std::string& title() const`, `Button& addButton(std::string text, int result, bool isDefault = false)` (a default button is tagged `primary`), `Dialog& setEscapeRejects(bool)`.
  - `Signal<int> finished;`, `Dialog& onFinished(std::function<void(int)>)`.
  - The constructor hides the dialog (as `Popup` does), so a new Dialog neither fills the window nor swallows input.
  - `Dialog::handleEvent` acts on Enter (clicks the first `primary` button) only when focus is the dialog itself or a descendant whose role is not Button, Checkbox, Radio, Dropdown or ToolButton; otherwise it returns false and the focused control activates. Enter in a TextField submits the field only (it consumes Enter).
  - Card width: at least 320 when that fits, at most 90 % of the window on each axis; the cap wins below about 356 wide.
  - `close` pops the modal, hides the dialog, returns focus to the widget focused before `open()` if it can still take it, then emits `finished`.
  - typeName `"Dialog"`, `Role::Dialog`, focusable, `styleParts()` `{"card", "title"}`, `inkBounds()` = its bounds (the whole overlay).
  - `Dialog& showMessage(Window& w, std::string title, std::string text, std::vector<std::pair<std::string, int>> buttons = {{"OK", Dialog::Accepted}}, std::function<void(int)> done = {})`: the last button is the default; the dialog removes itself after `finished`.
- Built-in rules (and widgets.wbtheme, and triples `Dialog`, `Dialog::card`, `Dialog::title`); `scrim` is the 2a-1 palette token `palette.scrim` (file name `$scrim`; dark `#00000080`, light `#0000004D`), so the distinct-token golden test covers it:
  - `Dialog {background palette.scrim}` (`background: $scrim` in the file)
  - `Dialog::card {background surface, border border, borderWidth 1, radius radiusLg, padding all(panelPad), shadow elevation2}`
  - `Dialog::title {foreground text, fontSize 16, padding {0, 0, 0, 8}}`

- [ ] **Step 1: Write the failing tests** (`test_dialog.cpp`):
  - "an open dialog blocks clicks and hover outside its card": the Button under the scrim gets 0 clicks and is not hovered.
  - "Tab cycles only inside the dialog".
  - "focus outside the modal is refused while it is open".
  - "Escape rejects and Enter activates the default button": the test focuses the dialog itself; `finished` gives 0, then on a new open 1.
  - "Enter on a focused non-default button activates that button": the default button does not fire.
  - "open focuses the default button, else the first focusable descendant, else the dialog".
  - "a new dialog is hidden and lets clicks through": before `open()`, `visible()` is false and a click on a root Button under the overlay is delivered.
  - "focus returns to the widget focused before open".
  - "an application shortcut does not fire while a dialog is open, one scoped inside it does".
  - "a dropdown inside a dialog opens above it and works".
  - "popups open before the dialog close when it opens".
  - "nested dialogs: the inner one is modal over the outer".
  - "the card is centred and clamped to 90 percent of the window": window 400x300 with content 1000 wide: card `w == 360`, `x == 20`; window 300 wide: card `w == 270` (the cap wins over the 320 minimum).
  - "showMessage removes its dialog after finishing": the overlay child count is back after `update(0)`.
  - "removing an open dialog releases the modal" (ASan): `w.modal() == nullptr`, a root Button clicks again.
  - "a finished handler may open another dialog".
  - "open on a dialog outside the overlay throws logic_error".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/dialog.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places (no new theme-file token: `scrim` comes from 2a-1 Task 7). The card places its children with `measureCached`/`arrangeCached`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "dialog|popup|focus|command|theme|example_theme_switcher" --output-on-failure`, the whole suite, `ctest --test-dir build-text-asan -R dialog`.
- [ ] **Step 5: Commit.** `feat(core): window modal stack and Dialog with scrim, focus trap, default and escape buttons, showMessage`

---

### Task 7: Toast notifications

**Files:**
- Create: `include/widgetbox/toast.hpp`, `src/core/toast.cpp`, `tests/core/test_toast.cpp`
- Modify: `include/widgetbox/widget.hpp` (`hoverWithinChanged`), `src/core/input.cpp` (`Window::setHover` calls it), `src/core/dialog.cpp` (`Dialog::open` raises toasts), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: palette `success`/`warning` (2a-1 Task 7), Context timers; Task 6's `Dialog::open`. Lives in core (Global Constraints, Target).
- Produces (widget.hpp): `protected: virtual void hoverWithinChanged(bool inside)`. `Window::setHover` calls it, like `focusChanged` (no user code, no throw), on the widgets whose subtree gains or loses the hovered widget: the ancestors of the old hovered widget that are not ancestors of the new one (`false`), and the reverse (`true`). O(depth) per hover change. The toast and its action button use it.
- Produces (internal, `src/core`, not installed): `detail::raiseToasts(Window&)`, which raises the window's ToastStack to the top of the overlay. `notify` calls it, and so does `Dialog::open` after raising itself.
- Produces (toast.hpp):
  - `enum class ToastKind { Info, Success, Warning, Error };`
  - `struct ToastOptions { ToastKind kind = ToastKind::Info; double seconds = 4; std::string actionText{}; std::function<void()> action{}; bool closable = true; };`
  - `class Toast : public Widget`: `const std::string& text() const`, `void close()` (emits `closed` once, then removes itself, deferred when dispatching), `Signal<> closed;`. typeName `"Toast"`, `Role::Toast`, not focusable, `styleParts()` `{"accent", "close"}`. The action, when set, is a child of an internal Button subclass with `focusable() == false` (typeName stays `"Button"`, tag `toast-action`, so styling is unchanged) whose click runs the action, then closes. The timer is cancelled on close, on hide and in `~Toast`; a hover pauses it through `hoverWithinChanged`, and a waiting (not yet shown) toast starts its timer when it is shown. `Toast::close:hover` styles the whole toast's hover, not only the x (accepted, documented in the theming guide).
  - `Toast& notify(Window& w, std::string text, ToastOptions o = {})`.
- Built-in rules (and widgets.wbtheme, and triples `Toast`, `Toast::accent`, `Toast::close`, `Toast.success::accent`, `Toast.warning::accent`, `Toast.error::accent`):
  - `Toast {background surfaceRaised, foreground text, border border, borderWidth 1, radius radiusMd, padding all(panelPad), shadow elevation2}`
  - `Toast::accent {background primary}`, `Toast.success::accent {background success}`, `Toast.warning::accent {background warning}`, `Toast.error::accent {background danger}`
  - `Toast::close {foreground textMuted}`, `Toast::close:hover {foreground text}`

- [ ] **Step 1: Write the failing tests** (`test_toast.cpp`):
  - "notify shows a toast at the bottom right": window 800x600: right edge 784, bottom 584, width 360.
  - "toasts stack upward, newest at the bottom, 8 apart".
  - "a toast closes after its seconds and a hover pauses the timer": hover (through `hoverWithinChanged`, with no polling timer) at 3 s, `update(5)`: still open; leave, `update(1.01)`: closed.
  - "seconds that are not positive keep a toast until closed" (0, -1 and NaN).
  - "at most 4 show and the rest wait": the fifth shows when one closes.
  - "the close part closes the toast and emits closed once".
  - "the action button runs the action and closes".
  - "narrow windows give toasts the window width minus 32": window 300 wide gives width 268.
  - "a toast never takes focus": focus stays on the root Button after notify, a click on the toast body and a click on the action button.
  - "hoverWithinChanged fires on the ancestors that gain or lose the hovered widget" (test_toast.cpp, with a probe Widget subclass): moving the pointer between two descendants of one parent fires `true` on the new branch only, `false` on the old branch only, and nothing on the shared ancestors.
  - "a dialog opened while a toast shows keeps the toast above it, and its close part works": the toast posted before `open()`; after it, the toast is above the dialog and clicking its close part closes it.
  - "kind tags style the accent bar": `Toast.error` accent background equals `palette.danger`.
  - "destroying the window with pending toasts cancels their timers" (ASan).
  - "a toast posted while a dialog is open is shown above it and its close part works".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/toast.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places. The ToastStack places toasts with `measureCached`/`arrangeCached`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "toast|theme" --output-on-failure`, the whole suite, `ctest --test-dir build-text-asan -R toast`.
- [ ] **Step 5: Commit.** `feat(core): toast notifications with kinds, timers paused on hover, actions and a bottom-right stack`

---

### Task 8: editor_shell example, docs, dispositions, CI

**Files:**
- Create: `examples/editor_shell/main.cpp`
- Modify: `examples/CMakeLists.txt` (`widgetbox_editor_shell`, desktop only, and `example_editor_shell` in the smoke-test loop), `README.md` (the Layer 2a widget and service list, which records that 2a-2's widgets live in `widgetbox::core` and that `widgetbox::editor` stays reserved for 2c/2d), `docs/guides/theming.md` (section 2's parts table gains Menu, MenuItem, MenuBar, MenuBarItem, Toolbar, ToolButton, Splitter, Dialog, Toast with their parts and states), `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (2a-2's disposition rows only, since 2a-1 Task 7 already wrote the 2a-1 table; and a "From Layer 2a" section for anything new; the 2a-1 table already holds 2a-2 rows for Radio arrow keys and native popups, so update those in place, add only the missing rows (menus, toolbar, splitter, dialog, toasts, and the rulings that defer work), and duplicate none)

**Interfaces:**
- Consumes: everything above.
- The example: `wb::App` with `themes::editorDark()`; a MenuBar (File: New, Open, Save `Primary+S`, a Recent submenu, Quit; Edit: Undo, Redo bound to an `UndoStack`; View: checkable Show Toolbar, a radio group Dark/Light/Editor Dark/Editor Light); a Toolbar of the same commands; a horizontal Splitter of three Panels (left and right fixed, centre stretch 1); a TextField in the centre panel (so Alt+V opens `&View` with a text field focused) and a context menu on it; Save shows a success toast; Quit shows a `showMessage` confirmation. The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) exercises it headless.

- [ ] **Step 1: Write the example and register the smoke test.** `ctest --test-dir build -R example_editor_shell` fails until it builds and runs.
- [ ] **Step 2: Implement** it with no new library API (if the example needs one, that is a gap in an earlier task: fix it there).
- [ ] **Step 3: Update the docs and the notes** as listed. Document the accepted behaviours: a Down on a toast while a menu is open dismisses the menu and is consumed; Alt+mnemonic does not switch bar menus while a menu has focus; Enter in a TextField inside a dialog submits the field only; `Toast::close:hover` styles the whole toast.
- [ ] **Step 4: Verify.** Re-run 2a-1 Task 2's grep, `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the new containers (Menu list, MenuBar, Toolbar, Dialog card, ToastStack, Splitter) appear only through the cached forms. Then `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, then `cmake -DJOB=default -P tools/ci/run.cmake` and `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke still runs with the new keys and popup rules; this is the only device step).
- [ ] **Step 5: Commit.** `feat(examples): editor_shell example; docs and follow-up dispositions for Layer 2a`

---

## Disposition (2a scope)

| Scope item | Where |
|---|---|
| Reparent / insert-at-index | 2a-1 Task 1 |
| Subtree relayout (performance target, counted) | 2a-1 Task 2 ("a leaf change re-measures only its ancestors") |
| Shaped-text cache (performance target, counted) | 2a-1 Task 3 ("painting the same labels twice shapes each once") |
| Command registry, Cmd as Ctrl on Apple, window and panel scopes | 2a-1 Tasks 4-5 |
| UndoStack (do, undo, merge) | 2a-1 Task 6 |
| Editor density preset in `.wbtheme` | 2a-1 Task 7 |
| Menu bar, context menus, accelerators, submenus, checked/radio items, separators, keyboard navigation, command binding | 2a-2 Tasks 1-3 |
| Toolbar | 2a-2 Task 4 |
| Splitter | 2a-2 Task 5 |
| Modal dialog | 2a-2 Task 6 |
| Notifications (toasts) | 2a-2 Task 7 |
| OS popup windows when menus overflow (design §7) | Decided: no; revisit in 2c (Decisions) |
| Follow-up notes, Layer 2 items | 2a-1 "Follow-up disposition" table |
| Press-drag-release menus, toolbar overflow menu, splitter keyboard resizing | 2c (docking reuses splitters and panel toolbars) |
| Touch long-press context menus | Layer 4 |
| Toast enter and exit animations | Layer 3 |
| Dialog dragging and resizing | 2d (file dialogs) |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-24-layer2a-foundations/preflight.md`) applied to this plan. The P-rulings listed are those that reach 2a-2 through 2a-1's interfaces.

- C1: Alt mnemonics and F10 are bound as `KeyBinding::Fallback`; Review Focus 5, Decisions and Task 3 updated; test "an application Alt+F command beats the File mnemonic" (Task 3).
- C2: `MenuItem` passkey constructor (`MenuItem::Passkey`, private constructor, `Menu` friend) replaces the private constructor (Decisions, Task 2).
- C3: label markup now defined in 2a-1 Task 5; ToolButton tooltip uses `plainLabel()` (Decisions, Task 4).
- C4: Dialog rule reads `palette.scrim` from 2a-1 Task 7; the custom `scrim` token is removed from the theme files, the Files lists and the Task 8 docs (Task 6, File Structure, Task 8).
- C5: Splitter calls `requestAfterLayout()` in `arrange` and emits `sizesChanged` from `afterLayout()`; test added (Task 5).
- C6: Global Constraints gain the cached-layout rule for new containers; Tasks 2-7 Step 3 name it; Task 8 re-runs 2a-1 Task 2's grep.
- P2: MenuBar's `windowChanged` moves only closed menus (`moveTo` closes them first); test text updated (Decisions, Task 3).
- P26: Task 8's notes update adds only 2a-2's disposition rows; 2a-1 Task 7 writes the 2a-1 table (Task 8).
- P27: Global Constraints record that 2a-2's target (`widgetbox::core` or `widgetbox::editor`) is decided at 2a-2's preflight.
- 2a-1 final review item 7: Task 2's MenuItem line now matches C2 (passkey constructor, constructible through `insert<T>`); the passkey is named `MenuItem::Passkey` throughout, so it does not hide `wb::Key` inside MenuItem (Decisions, Task 2, this log).

2a-2 preflight rulings (`.superpowers/sdd/2026-10-24-layer2a2-chrome/preflight.md`) applied to this plan; "2a-2 P" numbers are that file's, not the earlier P2/P26 above.

- Target: all of 2a-2 lives in `widgetbox::core`; `widgetbox::editor` stays reserved for the 2c/2d preflight (Global Constraints, Decisions, Task 2, Task 6, Task 7, Task 8 README text).
- 2a-2 P1: `MenuItem::handleEvent` handles Up/Down/Home/End/PageUp/PageDown itself; the tall-menu test asserts focus on the last item after End (Decisions, Task 2).
- 2a-2 P2: `Popup::focusReturnTarget()` added in Task 1 (with a test); `Menu` records and returns focus, mouse-opened menus focus themselves; new context-menu focus test (Decisions, Tasks 1-3).
- 2a-2 P3: `Menu::windowChanged` moves its closed submenus and keeps their owner; Task 3's move test opens a submenu in window 2 (Decisions, Tasks 2-3).
- 2a-2 P4: Tab closes the whole menu chain and is not consumed; test "Tab closes an open menu" (Decisions, Task 2).
- 2a-2 P5: a submenu forwards `navigateOut` to its chain root; cases added to Tasks 2 and 3 tests.
- 2a-2 P6: `TextField::handleKey` lets Alt+letter (no Ctrl or Super) through for A/C/V/X/Z/Space; `src/core/text_field.cpp` added to Task 3; test "Alt+V opens &View with a TextField focused" (Task 3, Task 8 example).
- 2a-2 P7: `MenuBarItem::skipsTab()` returns true in Task 4, with menu.hpp and menu_bar.cpp in its Files and a new test.
- 2a-2 P8: Alt-mnemonic handlers check `appleModifiers()` when they fire (Decisions, Task 3, test).
- 2a-2 P9: Dialog `open()` focuses the default button; Enter handled by the Dialog only from the dialog itself or non-activating roles; tests added (Decisions, Task 6).
- 2a-2 P10: a new Dialog is hidden; `open()` shows, `close()` hides; test added (Decisions, Task 6).
- 2a-2 P11: the 90 % cap wins over the 320 minimum; assertion added (Decisions, Task 6).
- 2a-2 P12: `detail::raiseToasts(Window&)` called from `notify` and `Dialog::open`; test added (Decisions, Task 7).
- 2a-2 P13: `Widget::hoverWithinChanged(bool)` hook, called from `Window::setHover`, drives the toast pause; `widget.hpp` and `input.cpp` added to Task 7's Files; the close part's hover styles the whole toast (accepted, documented).
- 2a-2 P14: the toast action is an internal non-focusable Button subclass; "a toast never takes focus" covers clicking it (Decisions, Task 7).
- 2a-2 P15: the toolbar clip test asserts the fourth button's `visibleBounds().w` is less than 28 (Task 4).
- 2a-2 P16: the submenu removal test is split: parent menu removal drops 2, `clear()` drops 1 (Task 2).
- 2a-2 P17: Task 8 updates the existing 2a-2 rows in the notes table in place and adds only the missing ones (Task 8).
- 2a-2 P18: `MenuBarItem::Passkey` (private constructor, `MenuBar` friend) as for MenuItem (Decisions, Task 3).
- 2a-2 Task 7 review: a touch hover (a finger that is down on a toast) also pauses the timer, as the hook fires for every hover; the Decisions now say "mouse, pen or touch" (Decisions, Task 7).
