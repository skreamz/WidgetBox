#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/region.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/text_scale.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup app
/// @{

class Context;
class Timer;
class Popup;
class ScrollArea;
class WorldScreen;
namespace detail {
class BindingCapture;
class CommandWindowScope;
class PopupWait;
struct DragEndHook;
struct PlatformChangeHook;
struct WindowGoingHook;
struct DockHitTest;
class GamepadState;
class TouchHeld;
struct TouchHook;
struct ContextMenuHook;
struct HoldHook;
struct InputBlockHook;
class PressObserver;
struct PressHook;
class ScrollMotionObserver;
struct ScrollMotionHook;
class GestureArena;
struct FollowedThemeHook;
struct ThemeReloadHook;
struct UpdateHook;
}

/// A timer's handle (Context::addTimer). Invalid names no timer.
enum class TimerId : std::uint64_t { Invalid = 0 };

/// A moment of user interaction an app may give a sound or other feedback (Context::feedback).
/// - Hover: a mouse or pen pointer enters an enabled widget that takes activation
///   (Widget::takesActivation) from outside it, because the pointer moved; touch never hovers.
///   Content scrolled, flung or animated under a resting pointer, and a widget revealed under
///   it (a popup closing, a screen pushed), change the hover but emit no Hover.
/// - Activate: a Button is activated without toggling (one that toggles emits Toggle instead),
///   or a menu item or an item view's row is activated, or the user picks a Dropdown's or
///   ComboBox's entry (with the Dropdown or ComboBox, before its list's Close; setSelected and
///   setCurrentIndex emit nothing).
/// - Toggle: a Checkbox, Radio, Switch or checkable Button changes its checked state by the user.
/// - Step: a Slider or NumberField moves one step by the user: once per key press (PageUp's ten
///   steps too) or accessibility increment, and during a drag or scrub of a stepped one each time
///   it lands on another step.
/// - FocusMove: keyboard or gamepad navigation (Tab, arrows, D-pad, a menu's own keys, a player's
///   D-pad, a Toolbar's or MenuBar's arrows) moves focus to another widget, or a key or button
///   moves an item view's current item, a TabBar's tab or a Calendar's date to another (with the
///   view, bar or calendar); pointer and code focus, and pointer or code moves, do not count.
/// - Back: a back input (Escape, Key::Back, gamepad B) that a widget consumed: a ScreenStack pop,
///   a Dialog's reject, a popup's dismissal by key. An unhandled one (Window::backRequested) is not.
/// - Open and Close: a dismissible Popup (a Menu, a Dropdown's list) or a Dialog opens or closes,
///   or a screen is pushed onto or leaves a ScreenStack (one Close for a popTo; a replace is a
///   Close then an Open). Popups closing because their owner closes add no Close of their own.
/// - Error: a refused edit (TextField or TextEdit `rejected`) or a commit that is refused (a NumberField or
///   ColorPicker hex entry that does not evaluate and reverts).
enum class UiFeedback : std::uint8_t { Hover, Activate, Toggle, Step, FocusMove, Back, Open, Close, Error };

/// The system's dark or light appearance (Context::setSystemAppearance). Unknown: not reported.
enum class Appearance : std::uint8_t { Unknown, Light, Dark };

/// The themes Context::followSystemAppearance switches between, and the blend between them.
struct AppearanceThemes {
    std::shared_ptr<const Theme> dark;   ///< null: themes::dark()
    std::shared_ptr<const Theme> light;  ///< null: themes::light()
    float transitionSeconds = 0.25f;     ///< 0: snap. Reduced motion snaps too.
};

/// What Context::trimMemory freed, in bytes (and glyph atlas pages).
struct MemoryTrimReport {
    std::size_t textLayoutBytes = 0;   ///< TextCache bytes freed
    std::size_t glyphPages = 0;        ///< glyph atlas pages dropped (FontTrim::pages)
    std::size_t glyphBytes = 0;        ///< their CPU bytes
    std::size_t imagePixelBytes = 0;   ///< CPU copies of reloadable textures dropped
    std::size_t rendererBytes = 0;     ///< RendererBackend::trimMemory()
    /// Every byte count summed (glyphPages is a count of pages, not bytes).
    std::size_t total() const { return textLayoutBytes + glyphBytes + imagePixelBytes + rendererBytes; }
};

/// Gives a texture's pixels back after Context::trimMemory dropped its CPU copy: the texture's
/// full pixels, as passed to createTexture (the same size and format), or nullopt on failure.
using TextureReloader = std::function<std::optional<std::vector<std::byte>>()>;

/// Units and scales.
/// - Window::size(), and every PointerEvent / ScrollEvent position, are in platform logical
///   units: physical pixels / dpiScale.
/// - Context::userScale() zooms the UI. Layout space is size / userScale: the root, and with it
///   its children, is arranged in contentRect() (below; {0, 0, size.w / userScale,
///   size.h / userScale} when there are no safe insets; moved up by Window::keyboardLift() while
///   the keyboard lifts the content), and widget bounds are in these layout units.
/// - Input routing divides pointer and scroll positions by userScale before hit-testing and
///   dispatch, so widgets always see layout units.
/// - Window::safeInsets() are platform logical units, like size(). Layout divides them by
///   userScale: with respectSafeArea() the root is arranged in contentRect(), which is
///   {0, 0, layoutSize()} with each edge inset by max(safe inset / userScale, overscan x that
///   dimension) plus the scale preset's safeMargin (see ScalePreset). The background clear
///   still covers the whole window.
/// - Painting multiplies layout units by dpiScale * userScale (FrameOutput::scale), and
///   FrameOutput::pixelSize = size * dpiScale (userScale does not change the window's pixels).
/// - Scales (user and dpi) must be finite and within [1/64, 64]; other values are ignored.
/// - setUserScale and setDpiScale invalidate layout and request a redraw. resize treats NaN and
///   negative components as 0.
class Window {
public:
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// The id the Context and the platform backend know this window by.
    WindowId id() const { return id_; }
    /// The window's content: the widget tree arranged in rootRect().
    Widget& root() { return *rootPtr_; }
    /// The overlay layer (typeName "Overlay", not hit-test visible) floats above the root. It is
    /// arranged in rootRect() after the root, painted after the root with the window rect as
    /// its only clip (ScrollArea and Panel clips do not apply), hit-tested before the root, and
    /// visited after the root by focus navigation. Each open Popup child is placed by its anchor;
    /// other children are placed like Canvas children (anchors and offsets). An empty overlay
    /// lets every pointer event through to the root. It lives as long as the window: during
    /// teardown the popups go first, then the root (whose destroyed handlers may still use the
    /// overlay), then the overlay with anything those handlers added.
    Widget& overlay() { return *overlayPtr_; }
    Size size() const { return size_; }  ///< Platform logical units.
    /// The window's space in layout units: size() / userScale.
    Size layoutSize() const;
    /// The area the window must keep content out of (notches, status and navigation bars), in
    /// platform logical units. NaN and negative components become 0. A no-op when unchanged;
    /// otherwise it invalidates layout (with respectSafeArea() false, every widget's, as
    /// safeRect() changed under a root that did not move) and requests a redraw.
    ///@{
    void setSafeInsets(Insets platformLogical);
    Insets safeInsets() const { return safeInsets_; }
    ///@}
    /// Whether the root is laid out inside the safe insets (default true). A change invalidates
    /// layout and requests a redraw.
    ///@{
    void setRespectSafeArea(bool b);
    bool respectSafeArea() const { return respectSafeArea_; }
    ///@}
    /// The rect the root is arranged in when the keyboard lifts nothing (rootRect()), in layout
    /// units: safeRect() when respectSafeArea(), otherwise {0, 0, layoutSize()}.
    Rect contentRect() const;
    /// {0, 0, layoutSize()} with each edge inset by max(the platform safe inset / userScale,
    /// scalePreset().overscan * the layout width or height) + the preset's safeMargin, whether
    /// or not respectSafeArea(). A WorldScreen's window has none of these: {0, 0, layoutSize()}.
    Rect safeRect() const;
    /// The rect the root and the overlay are arranged in, in layout units: contentRect() moved up
    /// by keyboardLift().
    Rect rootRect() const;

    /// The on-screen keyboard (keyboard avoidance).
    /// - setKeyboardRect is called by the platform (the native module on Android and iOS) with
    ///   the keyboard's rectangle in platform logical units, like setSafeInsets. Empty, a height
    ///   <= 0 or a non-finite component means hidden (keyboardRect() is then empty). A change
    ///   emits keyboardChanged (inside a Context::DispatchGuard) and requests a redraw; setting
    ///   the same value again does nothing. On desktop nothing sets it.
    /// - Keyboard avoidance runs in Context::update after layout, before the text-input area is
    ///   sent to the platform. While text input is active and the keyboard covers the focused
    ///   widget's textInputArea() plus kKeyboardMargin, it first scrolls the nearest ScrollArea
    ///   that can scroll vertically (the focused widget itself, or an ancestor) so the area lands
    ///   above the keyboard, then lifts the root and the overlay (rootRect()) by what is still
    ///   covered, at most the keyboard's height. Hit testing, the IME rectangle, popups placed
    ///   relative to an anchor and overlay children placed in canvas coordinates follow the
    ///   lift; popups opened with openAt or openNear do not. It runs again only when the
    ///   keyboard rectangle, the focused widget, the area (relative to the widget: the caret
    ///   moving or the widget resizing, not a scroll), the content rect or the layout epoch
    ///   changed, so a ScrollArea the user scrolls afterwards is left alone until the caret moves.
    /// - When the keyboard hides or no focused text-input widget remains, the lift goes to 0 and
    ///   each ScrollArea avoidance scrolled gets its earlier offset back, unless it was scrolled
    ///   since (its offset is no longer the one avoidance set) or removed.
    /// - Moves are instant (no animation).
    ///@{
    void setKeyboardRect(std::optional<Rect> platformLogical);
    std::optional<Rect> keyboardRect() const { return keyboardRect_; }  // platform logical units
    ///@}
    /// keyboardRect() divided by userScale (layout units).
    std::optional<Rect> keyboardLayoutRect() const;
    /// Emitted when keyboardRect() changes.
    Signal<> keyboardChanged;
    /// Default true. Off, the lift stays 0 and nothing scrolls (what avoidance scrolled goes
    /// back as when the keyboard hides); keyboardRect() is still reported.
    ///@{
    void setKeyboardAvoidance(bool on);
    bool keyboardAvoidance() const { return keyboardAvoidance_; }
    ///@}
    /// The content's current upward shift, in layout units (0 without a keyboard).
    float keyboardLift() const { return keyboardLift_; }
    /// Layout units kept between the focused input area and the keyboard's top.
    static constexpr float kKeyboardMargin = 8;
    /// A no-op when the cleaned size is unchanged. Otherwise emits `resized` before returning.
    void resize(Size logical);
    /// The new size() (platform logical units), emitted by resize when the size changes, after
    /// the root's new bounds are set and before the next layout. For the size in layout units,
    /// after the layout, connect to root().resized instead.
    Signal<Size> resized;
    /// Physical pixels per platform logical unit.
    float dpiScale() const { return dpi_; }
    /// Ignores invalid values (see the scale range above) and is a no-op when unchanged.
    void setDpiScale(float s);
    /// Changes (to a value no other window of the Context has had) whenever every widget of the
    /// window must measure and arrange again: Context::setTheme, setUserScale, setFontProvider,
    /// setLayoutDirection, setDpiScale, setWordBreaker, setKeepKoreanWords, and a change of the provider's
    /// fontsGeneration() seen by Context::update. Widget::measureCached and arrangeCached miss when
    /// it differs from their entries'.
    std::uint64_t layoutEpoch() const { return layoutEpoch_; }
    /// How many times Context::paintWindow has painted this window (read-only): a widget that
    /// animates a skin stops asking for redraws once its window painted a frame without it.
    std::uint64_t paintCount() const { return paintCount_; }
    /// A 64-bit FNV-1a of the DrawList the last paintWindow produced: every vertex (position, uv,
    /// colour), index and command field, and each layer's key, rect, nesting, effects and
    /// contentHash. 0 before the first paint. Computed on the first call after each paint
    /// (cached against paintCount()); it allocates nothing. Equal drawing gives an equal hash,
    /// so a host may skip re-rendering an offscreen window (WorldScreen::needsRender). Caveats:
    /// texture pixels are not in it (only the id and uv are), so an external texture's new
    /// content, or an ordinary texture updated in place by Context::updateTexture under the same
    /// id and uv, leaves it unchanged (WorldScreen::invalidateRender); and a time-driven effect
    /// (a shader, a deform, a moving shine, a blinking caret) changes it on every frame it is
    /// drawn.
    std::uint64_t contentHash() const;
    /// The Context that owns this window.
    Context& context() { return *ctx_; }
    /// True for a detached window that has no OS window of its own (no platform, or one without
    /// multi-window support): the layer above should float it inside the host window.
    bool isFallbackFloating() const { return fallbackFloating_; }
    /// WindowDesc::kind. A Preview window takes no focus (Widget::focus() in it is a no-op, focus
    /// navigation finds nothing) and is never a drop target. Context::setPlatform re-homes a
    /// window with its kind.
    WindowKind kind() const { return kind_; }
    /// What closing the window means (its OS close button, the host's close event). The handler
    /// decides: it may destroy the window, hide it, dock its content back, or keep it open (under
    /// wb::App the main window's handler keeps it open or calls App::quit(); see requestClose).
    /// Replaces any earlier handler; an empty function removes it.
    Window& setCloseHandler(std::function<void()> handler);
    /// Runs the close handler inside a dispatch scope (removals and window destruction it
    /// requests happen when it returns) and returns true; returns false when there is none, and
    /// then does nothing. wb::App calls it for a detached window's close request and destroys the
    /// window only when it returns false. It calls it for the main window's too (its close
    /// request, and SDL_EVENT_QUIT on the desktop) and quits only when it returns false: the main
    /// window's handler must keep the window open or call App::quit(), never destroy it.
    /// Embedded hosts call it from their own close events. An exception from the handler
    /// propagates.
    bool requestClose();
    /// The window's focused widget, or null. Focus is per window.
    Widget* focusedWidget() const { return focused_; }
    /// Emitted (old, now) once per change of focusedWidget(), to and from null too, after the
    /// change: before the old widget's `blurred` and the new one's `focused`, so a handler that
    /// moves focus again reports its own change after this one. Never emitted for a focus that
    /// did not change. Removing, hiding or disabling the focused widget reports the change at
    /// once, while the widget still exists. Only on the destructor path, where no user code may
    /// run (the window's teardown), focus goes silently: the change is then reported as
    /// (nullptr, nullptr) after the next routed event or in the next Context::update, or before
    /// the next change's report if that comes first; none is reported once the window is being
    /// destroyed. Runs inside a dispatch scope, never inside layout or paint, so a handler may
    /// run any code.
    Signal<Widget*, Widget*> focusChanged;
    /// The widget a pointer of `type` at windowPoint (layout units, the window's frame) would hit:
    /// the same hit test pointer routing uses, with hit slop (Widget::setHitSlop), render
    /// transforms, clipping and Widget::claimsPointerAt. The overlay (popups, toasts) is tried
    /// before the root. Hidden and input-excluded subtrees are never hit; a hit-test-invisible
    /// widget is skipped (its children are still tried); with a modal set, a hit outside the
    /// modal region gives null. It ignores any pointer capture, so it answers
    /// "what is here", not "who gets this event". Null over empty space. It uses the last
    /// layout's bounds and runs no user code but claimsPointerAt overrides.
    Widget* widgetAt(Vec2 windowPoint, PointerType type = PointerType::Mouse) const {
        return hitTest(windowPoint, type);
    }
    /// Per-player focus (couch co-op menus). A player's scope is the first widget in tree order
    /// (the root's tree, then the overlay's) whose Widget::playerScope() is that player and that
    /// is visible, enabled, not input-excluded, not awaiting removal and in the modal region.
    /// The pad the player is on (Context::setGamepadPlayer) then routes inside the scope, while
    /// no dismissible popup is open in the window:
    /// - its buttons and axes go to the player's focused widget (the scope itself when there is
    ///   none), bubbling up to the scope and no further;
    /// - an unconsumed D-pad or left-stick direction moves the player's focus spatially among the
    ///   scope's focusable descendants (neighbours, focus groups and their wrap rules as for
    ///   the window focus, the scope bounding the search; focus groups' memory is not used), and
    ///   an unconsumed A (not a repeat) activates the player's focused widget; the first D-pad
    ///   or A of a player with no focus focuses the scope's first Tab stop instead;
    /// - every other unconsumed button down, and a move or A that did nothing, goes to the button
    ///   bindings, whose widget scopes are the player's focused widget (else the scope) and its
    ///   ancestors.
    /// Pads with no player, and pads whose player has no scope in the window, route as before
    /// (the window focus), as do keyboard, mouse, touch and accessibility, which may also focus
    /// a widget inside a scope without changing any player's focus. A player-focused widget has
    /// the Focused state (theme rules and the focus ring, which shows while focusVisible()) and
    /// Widget::hasAnyFocus(), so it handles the pad as a window-focused one does (a GridView's
    /// D-pad moves its current item, also at its edges), but not Widget::hasFocus() (text input,
    /// menus and accessibility stay the window focus's). It gets no focused or blurred signal.
    /// One widget focused by two players shares its internal state (an item view's current
    /// item). focusWithinChanged follows the window focus only. A widget focused by the window
    /// and a player, or by two players, keeps the state until all let go.
    /// playerFocus: the player's focused widget in this window, or null. setPlayerFocus: w must
    /// be a focusable descendant of the player's scope that navigation could focus now
    /// (otherwise the call is ignored); null clears it. A player's focus is cleared when its
    /// widget is removed, hidden, disabled, made unfocusable, moved out of the scope or to
    /// another window, or left outside a new modal's region, and when the scope is hidden,
    /// removed, given another player, or stops being the player's first scope (an earlier one
    /// added, shown, enabled or given the player). One that navigation could no longer focus
    /// for another reason (input-excluded, a singular render transform) is dropped at the
    /// player's next button or axis, and never receives it.
    ///@{
    Widget* playerFocus(int player) const;
    void setPlayerFocus(int player, Widget* w);
    ///@}
    /// Moves focus nowhere: the holder's Focused state clears, then its `blurred` fires (as when
    /// another widget is focused). A no-op when nothing is focused.
    void clearFocus();
    /// An app's Edit menu. canPerformEdit: whether `a` would do something for the text the user is at;
    /// performEdit does it, as its key would, and returns whether anything was done. An app needs a
    /// command for each action and nothing else:
    /// @code
    /// wb::Command& copy = ctx.commands().add("edit.copy", "&Copy", wb::Shortcut{.key = wb::Key::C, .primary = true});
    /// copy.setUpdater([&win](wb::Command& c) { c.setEnabled(win.canPerformEdit(wb::EditAction::Copy)); });
    /// copy.onTriggered([&win] { win.performEdit(wb::EditAction::Copy); });
    /// @endcode
    /// An app with several windows asks Context::commandWindow() in place of `win`.
    /// - **Who gets it.** The search starts at the focused widget, and while a menu, a menu bar or another
    ///   popup of this window has the focus it goes on from the widget the focus returns to when that
    ///   closes. So it is the same widget while the Edit menu opens, while it is open and when its command
    ///   runs, and a text field inside a popup (a command palette) comes before the one behind it. From
    ///   there the nearest widget that can do the action takes it: the widget itself, else an ancestor.
    ///   A text widget ends the search, also when it can't do the action now: with nothing to undo in a
    ///   field, nothing outside it is undone. canPerformEdit is then false, and an app with an undo of
    ///   its own for the rest of the window decides itself when to use that.
    /// - **What can do what.** TextField (with NumberField, ComboBox, a DateField's text and the find bar's
    ///   fields) and TextEdit: what their own edit menu has enabled. A list, table, tree or grid in
    ///   SelectionMode::Multi: SelectAll. A custom widget: Widget::performEditAction.
    /// - **Never** for a widget that could not take the focus now: disabled, hidden, being removed, or
    ///   outside the topmost modal (pushModal).
    /// - **Entries.** A field that commits its text when it loses the focus (NumberField, ComboBox, DateField,
    ///   an item view's in-place editor) does so when the menu takes the focus. The action is then for the
    ///   text it shows after that, and a closed in-place editor gets none: the menu asks its commands again
    ///   after the commit (see Menu), so the items are enabled for that text. The fields' own edit menus
    ///   and the keys act on the open entry.
    /// - **Keys.** The focused text widget handles Ctrl+C and the like (Cmd on Apple) itself, before any
    ///   command sees them, so giving the commands those shortcuts shows them in the menu and does nothing
    ///   twice. A key it leaves alone (Ctrl+Y in a TextField, Ctrl+X in a read-only one) reaches the
    ///   command, which the updater above disables when it can do nothing.
    /// - **Buttons.** A button, a ToolButton included, takes the focus when it is clicked, and the field is
    ///   then no longer the one asked. Give the buttons of edit commands setFocusable(false).
    /// - **Windows.** Each window answers for its own focus: ask the one whose menu or button it is.
    ///
    /// canPerformEdit allocates nothing and runs no user code but the widgets' canPerformEditAction (and a
    /// Popup's focusReturnTarget), so it may be asked in every frame. For Paste it asks the platform
    /// whether the clipboard has text, without reading it. The handlers that performEdit runs may remove
    /// the widget or destroy this window.
    ///@{
    bool performEdit(EditAction a);
    bool canPerformEdit(EditAction a) const;
    ///@}
    /// Whether the focus ring should show (CSS :focus-visible). Initially false. Keyboard and
    /// gamepad navigation or activation (Tab, arrows, D-pad, Enter, Space, A) set it, except a
    /// key that a focused text-input widget consumes (typing a space, moving the caret); any
    /// pointer Down clears it; programmatic Widget::focus() leaves it unchanged.
    bool focusVisible() const { return focusVisible_; }
    /// When true, paintWindow fills the window with the theme background (default false).
    ///@{
    void setClearBackground(bool b) { clearBackground_ = b; }
    bool clearBackground() const { return clearBackground_; }
    ///@}
    /// The title starts as WindowDesc::title. While a platform is attached, setTitle and
    /// setScreenRect forward to PlatformBackend::setWindowTitle / setWindowRect for every window
    /// (the platform ignores ids it does not know). setScreenRect then calls resize({r.w, r.h}),
    /// so size() follows the rect (kept within the size limits below while the platform has
    /// PlatformCapabilities::windowLimits, as the OS window is); if setWindowRect throws, the size
    /// is left unchanged.
    ///@{
    void setTitle(std::string title);
    const std::string& title() const { return title_; }
    void setScreenRect(Rect screenLogical);
    ///@}

    /// The OS window's size limits, in platform logical units as size(): they hold on a display
    /// with another scale too. They need PlatformCapabilities::windowLimits (not on phones);
    /// without it the values are only kept, for a platform set later. A WindowKind::Preview window
    /// ignores them.
    /// - setMinSize, setMaxSize: a zero width or height means no limit on that axis, and so does a
    ///   negative or non-finite one. A maximum below the minimum counts as the minimum, and
    ///   maxSize() returns it raised. A limit the current size breaks resizes the window.
    /// - setResizable: whether the user can resize the window (default true). Code still can. A
    ///   window that is not resizable cannot be maximised.
    /// For a host window given to sdl3::Platform::attachWindow, a limit that was never set here
    /// leaves the host's own alone (the getters do not know those).
    ///@{
    void setMinSize(Size logical);
    void setMaxSize(Size logical);
    void setResizable(bool on);
    Size minSize() const { return limits_.min; }
    Size maxSize() const { return limits().max; }
    bool resizable() const { return limits_.resizable; }
    ///@}
    /// Asks the platform to resize the OS window without moving it, within the limits above;
    /// size() follows when the platform reports the new size. A maximised or fullscreen window
    /// takes it when it is back to normal, if the system allows. Ignored unless both sides are
    /// finite and positive, and without PlatformCapabilities::windowLimits. Unlike it,
    /// setScreenRect also moves the window and sets size() at once.
    void setWindowSize(Size logical);

    /// The OS window's state. The requests ask the platform; state() is what the platform last
    /// reported, never what was asked for, so it also follows the window's own buttons, and a
    /// system that applies a change later, or refuses it, is seen as it is. They need
    /// PlatformCapabilities::windowStates (Context::platform()->capabilities(), to hide a
    /// Fullscreen setting where it cannot work): without a platform that has it, for a window
    /// with no OS window of its own and for a WindowKind::Preview window they do nothing. Asked
    /// before the window is first shown, they take effect when it is shown. The last request wins.
    /// - setFullscreen: the whole display at the desktop's size. Leaving returns to the state
    ///   before it (maximised stays maximised). On Android it hides the system bars.
    /// - maximize, minimize: nothing on phones; a window that is not resizable cannot be
    ///   maximised.
    /// - restore: back from minimised (to the state before it) or from maximised. It does not
    ///   leave fullscreen.
    /// Each returns whether the platform took the request: false without the capability, for a
    /// window with no OS window of its own or a Preview window, and when the platform refused it
    /// (SDL answers false). True does not mean the change happens: a system that ignores a
    /// request it took (some Wayland compositors) sends no stateChanged, and that cannot be
    /// detected. A setting that follows the state resets itself from state() on false.
    ///@{
    bool setFullscreen(bool on);
    bool maximize();
    bool minimize();
    bool restore();
    WindowState state() const { return state_; }
    /// state() is WindowState::Fullscreen (false while a fullscreen window is minimised).
    bool isFullscreen() const { return state_ == WindowState::Fullscreen; }
    ///@}
    /// The new state(), once per change the platform reported, whoever made it. Emitted inside a
    /// dispatch scope: a slot may destroy the window (it goes when the emit ends) or ask for
    /// another state (a change reported meanwhile is emitted after the current one).
    Signal<WindowState> stateChanged;
    /// Reports the OS window's real state: called by the platform (sdl3::Platform does it from
    /// SDL's window events), or by an embedded host that handles its window's events itself. A
    /// no-op when unchanged; otherwise it emits stateChanged. It asks the platform for nothing.
    void applyState(WindowState s);

    /// Tooltips. When a mouse or pen moves to a widget that has a tooltip (or whose nearest
    /// ancestor with one has it), a Context timer starts; if the widget under the pointer has not
    /// changed when it fires kTooltipDelay seconds later (and that pointer is not pressed), the
    /// tooltip shows in a popup (typeName "Tooltip", in the overlay) below that widget, centred,
    /// at most kTooltipMaxWidth wide (text wraps). A widget's tooltip is its setTooltipContent
    /// widget, else its rich text (Widget::setTooltip(RichText), a wrapped Label tagged
    /// "tooltip-text" in the popup), else its plain tooltip() text (drawn by the popup itself).
    /// Per-position tooltips (Widget::tooltipAt: a tab, an elided cell) are asked on every hover
    /// change and every Move over the same hovered widget; a spot's answer wins over all of
    /// those, shows below the spot's anchor rect, centred (Popup::openNear), and a different
    /// answer hides the tooltip and restarts the timer. The tooltip and everything in it are
    /// never hit-test visible, never focused, and never dismiss anything. Any hover change,
    /// pointer Down (of any pointer), scroll or key-down hides a hover tooltip and cancels a
    /// pending timer, and so does pushing a modal or destroying the window.
    /// A disabled widget under the pointer counts as a hovered one in all of this, so its tooltip
    /// can say why it is disabled, though it gets nothing else of a hover (no WidgetState::Hovered,
    /// no hoverChanged, no cursor, no event). Enabling or disabling it, or an ancestor, leaves a
    /// hover tooltip waiting or shown, unless a tooltipAt answers something else from then on.
    /// While a drag runs (Context::dragActive(): a press-drag, a sticky one or one from the OS) no
    /// hover or focus tooltip opens in any window, and its start hides or cancels them;
    /// showTooltip still works, and its tooltip stays. When the drag ends, the widget the mouse or
    /// pen is over shows its tooltip after the usual delay, without a move, or the focused widget
    /// does: setTooltipOnFocus tells which. Touch never shows
    /// hover tooltips (an app may still call showTooltip on a touch device). Accessibility: the
    /// popup has the Tooltip role; its name is the text (a rich text's RichText::plainText(), the
    /// Label inside being hidden from screen readers), and a content widget keeps its own subtree
    /// under it (the tooltip is named by the widget's text if it has one, else by its anchor).
    /// Hiding is immediate unless a theme rule naming "Tooltip" gives it an on-disappear (a rule
    /// for every widget does not count): then the tooltip is hidden at once (tooltipAnchor() null)
    /// and painted as a ghost, its content widget included, until the exit ends, at most
    /// Animator::kMaxExitSeconds later; then the content widget is removed. Showing a tooltip
    /// meanwhile drops the ghost and that content, and one tooltip replacing another replaces it
    /// at once.
    ///@{
    static constexpr double kTooltipDelay = 0.5;
    static constexpr float kTooltipMaxWidth = 320;
    ///@}
    /// A programmatic tooltip: shows a tooltip for `anchor` at once, with no hover and no delay,
    /// placed as a hover tooltip (below the anchor, centred, at most kTooltipMaxWidth wide) in
    /// the same popup, replacing the one shown or pending. The first form shows the anchor's own
    /// tooltip of any kind (content, else rich, else plain; not an ancestor's and no tooltipAt
    /// spot) and does nothing when the anchor has none; the second shows `text` as a plain
    /// tooltip whatever the anchor has (an empty text does nothing). Either does nothing when
    /// the anchor is not in this window, is not effectively visible or is being removed, or
    /// while the window tears down, and when a modal (pushModal) is up and the anchor is outside
    /// its region. It stays until hideTooltip(), a hover that opens another tooltip (it replaces
    /// this one after the usual delay; pointer movement alone, presses, scrolls and keys leave
    /// it), another showTooltip, a modal pushed with the anchor outside its region, or the anchor
    /// being destroyed, hidden or moved to another window (then it hides). Disabling the anchor
    /// or an ancestor leaves it (showTooltip on a disabled anchor works too: "Sending..." on a
    /// disabled Submit). Changing the anchor's own tooltip rebuilds the first form's tooltip in
    /// place with the new one (clearing it hides it) and leaves the second's. A content factory
    /// runs inside the call.
    ///@{
    void showTooltip(Widget& anchor);
    void showTooltip(Widget& anchor, std::string text);
    ///@}
    /// A programmatic tooltip at a spot inside its anchor (a chart's data point): shows the
    /// anchor's own tooltip (content, else rich, else plain, as showTooltip(anchor)) at `spot`,
    /// a rect in the anchor's own frame, as a TooltipSpot's anchor rect (window layout units
    /// when nothing is transformed; mapped through the render transforms at the call). It opens
    /// on `side` of the spot, centred on it (Popup::openNear), and flips to the other side when
    /// that one has more room. Every rule of showTooltip(anchor) applies: what refuses it, what
    /// hides it, a modal's region, a disabled anchor keeping it. Calling it again for the same
    /// anchor while that anchor's own tooltip shows from showTooltip moves the tooltip to the new
    /// spot and side without rebuilding it: no flicker, and a content factory does not run again
    /// (update the content widget it made to change what it shows); the same spot and side
    /// change nothing at all, so calling it every frame costs no layout and leaves a pending
    /// hover or focus tooltip waiting; a move cancels a pending one, as every showTooltip does.
    /// Anything else showing (a hover tooltip, another anchor's, a given text) is replaced, as by
    /// showTooltip(anchor).
    void showTooltip(Widget& anchor, Rect spot, TooltipSide side = TooltipSide::Below);
    /// The anchor of the tooltip shown now (hover, focus or programmatic), or null when none
    /// shows (a pending one does not count). A content tooltip's widget is a child of the shown
    /// popup, so its parent() gives the popup's bounds while it shows.
    Widget* tooltipAnchor() const;
    /// Rebuilds the shown tooltip in place, for content that went out of date while its factory
    /// stayed the same (an inventory slot whose item changed): the same anchor and cause (hover,
    /// focus, or programmatic with its given text, spot and side), its content made again by the
    /// anchor's factory, with the same placement and hide rules, and no timer touched. A text,
    /// rich text or new factory set on the anchor already rebuilds the shown tooltip by itself
    /// (Widget::setTooltip), so for a text tooltip this shows the same text again; a hover
    /// tooltipAt spot keeps its text, which tooltipSpotsChanged asks again. The old content
    /// widget is retired as by a hide. Nothing happens when no tooltip shows. When the anchor no
    /// longer has a tooltip, or the factory returns null, throws or removes the anchor, the
    /// tooltip hides. A content factory runs inside the call.
    void refreshTooltip();
    /// Tooltips on keyboard and gamepad focus. When on, a focus move that leaves focusVisible()
    /// true (Tab, the arrows, the D-pad; a key that turns the ring on, such as Enter or Space,
    /// counts for the widget already focused) starts a kTooltipDelay timer for the window's
    /// newly focused widget; when it fires, that widget's tooltip shows below it, centred, by
    /// the hover tooltip's precedence (content, else rich, else plain, of the widget or its
    /// nearest ancestor with one; no tooltipAt spot, as there is no pointer). It never shows for
    /// pointer focus (a press turns focusVisible() off), nor for a player's focus, nor while a drag
    /// runs. When a sticky drag ends (an item carried with a gamepad), by a drop or a cancel, the
    /// focused widget's starts as if the focus had just arrived, unless the app shows one; after
    /// another drag only one that the drag hid or held back does. If the mouse rests on a widget with
    /// a tooltip too, one of them shows: the focused widget's when a key, a gamepad or the app ended
    /// the drag (the mouse's then waits until it moves), the mouse's when its press or release did.
    /// It hides, and
    /// a pending one is cancelled, on a focus change, a pointer press, focusVisible() turning
    /// false, a pointer move that starts a hover tooltip, hideTooltip(), showTooltip, and
    /// setTooltipOnFocus(false); other keys, time and pointer movement that starts no hover
    /// tooltip leave it. One tooltip shows per window, and the latest cause wins: a focus
    /// tooltip cancels a pending hover tooltip when its timer starts and replaces a shown one,
    /// and a hover tooltip started by the pointer replaces it. Default false. Turning it on
    /// starts nothing for the widget already focused (the next focus move does).
    ///@{
    Window& setTooltipOnFocus(bool on);
    bool tooltipOnFocus() const { return tooltipOnFocus_; }
    ///@}
    /// Hides the tooltip, programmatic, hover or focus (setTooltipOnFocus), without emitting
    /// Popup::closed, and cancels a pending hover or focus tooltip (a hover one shows again from
    /// the next hover change, a focus one from the next focus move). A content widget is
    /// not touched here: it goes with the hidden popup and is destroyed at the next update (or
    /// the end of the outermost dispatch). Runs no user code, so it is safe from any handler, a
    /// destructor included. A no-op when nothing shows or waits.
    void hideTooltip();
    /// Click counting for pointers the platform does not count: the slop (layout units) between
    /// two Downs, for mouse and pen and for touch.
    ///@{
    static constexpr float kDoubleClickSlop = 4;
    static constexpr float kDoubleClickTouchSlop = 16;
    ///@}

    /// The modal stack (Dialog uses it). While a modal is set, input is limited to the modal
    /// region: the topmost modal's subtree plus the overlay children stacked after the overlay
    /// child that holds it (popups opened from inside it). A modal outside the overlay (in the
    /// root) leaves the whole overlay in its region. The toast stack (wb::notify) is in the region
    /// for pointer input only (hit-testing, hover, captures): nothing in it is a focus, Tab,
    /// key-binding or context-menu target while a modal is set.
    /// - Pointer and wheel events hit only widgets of the region; elsewhere they reach nothing
    ///   (and hover nothing).
    /// - Tab order, spatial navigation and Widget::focus() are limited to the region; a focus()
    ///   outside it is a no-op.
    /// - Key bindings: application- and window-scoped bindings do not fire (so neither do a
    ///   MenuBar's F10 and Alt mnemonics); widget-scoped ones fire only for scope widgets inside
    ///   the region. Context menus can only open from inside it (the router finds nothing else).
    /// - A key event with nothing focused goes to the modal (and bubbles from it) before built-in
    ///   handling and bindings.
    /// pushModal(w) puts w on top (moving it there if it is already on the stack), closes every
    /// open popup not anchored (in turn) inside w (their `closed` handlers run), hides the
    /// tooltip, then drops focus, hover and pointer captures outside the new region (blurred
    /// fires; the dropped captures ignore the rest of their gesture). Throws std::logic_error
    /// unless w is in this window. popModal(w) takes w off the stack (a no-op when it is not on
    /// it) and moves no focus. Hiding or removing a modal, or moving it to another window, also
    /// takes it off the stack (no user code runs for that). modal() is the topmost, or null.
    ///@{
    void pushModal(Widget& w);
    void popModal(Widget& w);
    Widget* modal() const { return modals_.empty() ? nullptr : modals_.back(); }
    ///@}

    /// Keys: on an Escape key-down (not a repeat), before focus routing, each widget holding a
    /// pointer of this window is asked Widget::cancelPointerGesture() (a table header's column
    /// drag or resize, a grid's marquee); true consumes the Escape. No key event goes to a widget
    /// without focus. An active drag sees keys before that (drag_drop.hpp).
    ///
    /// Emitted for a Back key-down (not a repeat) that no widget handled: none is focused, or the
    /// focused widget and its ancestors all returned false. Runs inside the event's dispatch
    /// scope, so removals requested by a handler are deferred.
    Signal<> backRequested;

private:
    friend class Context;
    friend class Widget;
    friend class Popup;
    friend class Dialog;
    friend class MenuBar;  // returnFocusTo
    friend class Menu;  // press-drag-release: hit-tests and takes the press's capture
    friend class DockSpace;  // whether a layout is due (renewDropPlaces)
    friend class TextField;  // ReturnAction::Next moves focus on as Tab does (navigateTab)
    /// @cond WB_INTERNAL
    friend struct detail::DockHitTest;  // a moving DockFrame finds the dock area under it
    friend struct detail::TouchHook;    // a held touch control stays silent in teardown
    friend class detail::PopupWait;     // popupReanchored_
    friend struct detail::ContextMenuHook;  // the edit bar's More resolves and opens the context menu
    friend struct detail::HoldHook;     // a continuous drag control's Down arms no touch hold
    friend struct detail::InputBlockHook;  // a system dialog over the window blocks its input
    friend class ScreenStack;  // closes the popups of a screen shown under a translucent one
    /// @endcond
    friend class WorldScreen;           // enterFocus shows the focus ring
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;  // the muted Cancel, hit targets and the modal region
    friend class detail::AccessTreeBuilder;  // the modal region, accessibilityChanged_
    /// @endcond
    friend struct TestAccess;
    Window(Context& ctx, WindowId id, const WindowDesc& desc);

    /// Three steps: the overlay's children (every popup), the root, then the overlay itself.
    void teardown() noexcept;
    /// A fresh layoutEpoch() from the Context's counter; marks layout and hover dirty and
    /// requests a redraw.
    void bumpLayoutEpoch();

    // Popups (popup.cpp).
    /// Puts p last among the overlay's children and on top of the popup stack.
    void raisePopup(Popup& p);
    /// Queues p for an auto-close, decided after the update's last layout round
    /// (Context::layoutWindows): it closes then if its anchor is gone, hidden, in another window
    /// or still out of view, and always when `always` (an owner hidden: the anchor does not
    /// matter). Marking a queued popup again keeps it queued, `always` if either mark was.
    void markAutoClose(Popup& p, bool always = false);
    /// Whether a popup anchored on `a` counts as out of view: an empty visibleBounds(), or `a`
    /// or an ancestor input-excluded (a screen under a translucent top or exiting, a faded
    /// WorldAnchorLayer slot).
    static bool anchorOutOfView(const Widget& a);
    /// The topmost open dismissible popup on the stack, or null.
    Popup* topDismissiblePopup() const;
    /// What a pointer Down at pos light-dismisses. `root` is the root of the topmost open
    /// dismissible popup's chain (see Popup), unless pos is inside an open popup of that chain,
    /// inside a hit-test visible open popup stacked above the topmost dismissible one, or the
    /// topmost widget there (hitTest(pos, type)) is inside a chain member's pass-through widget;
    /// null otherwise.
    /// `route`: whether the Down is still routed as usual after closing `root` (else it and the
    /// rest of its gesture are dropped).
    struct Dismiss {
        Popup* root = nullptr;
        bool route = false;
    };
    Dismiss popupDismissedAt(Vec2 pos, PointerType type) const;
    /// Shows the context menu (Widget::setContextMenu) of `target` or its nearest ancestor whose
    /// menu is in this window and can be anchored at `target`: with its top-left at `point` (a
    /// context click, Widget::showContextMenuAt), or below `target` (no point, the Menu key).
    /// fromKeyboard focuses the first item and shows the mnemonics. Returns whether one was shown.
    bool openContextMenu(Widget& target, std::optional<Vec2> point, bool fromKeyboard);
    /// Whether openContextMenu would show m for target: a menu of this window's overlay, not
    /// dying, that target is not inside (nor inside a popup anchored in it). No user code.
    bool showsContextMenu(const Widget& target, const Menu& m) const;
    /// openContextMenu's showing step for a menu its walk (or a touch hold's) picked: closes every
    /// other open Menu chain of this window, then shows m at point or below target. Returns true.
    bool showContextMenu(Widget& target, Menu& m, std::optional<Vec2> point, bool fromKeyboard);
    /// Whether open() must be a no-op: the window is tearing down, or w or an ancestor is dying.
    bool refusesPopup(const Widget& w) const;
    /// Whether w is in the topmost modal's region (true when there is no modal). With `pointer`
    /// (hit-testing, hover and captures), the toast stack counts as inside it; for focus, Tab,
    /// key-binding scopes and context menus it is outside, so nothing in it is a target there.
    bool inModalRegion(const Widget& w, bool pointer = false) const;
    bool onModalStack(const Widget& w) const;
    /// Focuses the first focusable descendant of w (not w itself) that Tab would stop at (skipsTab
    /// false) and that takes focus. False when none does.
    bool focusFirstIn(Widget& w);
    /// Closes (Popup::close) every open popup whose theme chain does not reach `keep`, topmost
    /// first; or, with `inside`, every one whose chain does reach it. Handlers run.
    void closePopupsFor(const Widget& keep, bool inside);
    /// Whether theme() starting at `from` would pass through `target`.
    static bool themeChainReaches(const Widget& from, const Widget& target);
    /// Lays out again every popup, open or not, and every floating dock frame or window that belongs
    /// to w's subtree (its directionSource() chain passes through w).
    void invalidatePopupsOf(const Widget& w);
    /// p belongs to another widget now: it lays out again once anything is right to left, as the new
    /// one may be laid out the other way.
    void popupAnchorChanged(Popup& p);
    /// An open popup was opened at another widget (detail::PopupWait): an entry that waited for the
    /// focus in it waits no more. Its slots run no user code.
    Signal<> popupReanchored_;

    // Input routing (input.cpp). Runs inside a DispatchGuard, so widgets stay alive throughout.
    /// Pointer ids are only unique within a type: touch id 0 and the mouse (id 0) are distinct.
    struct PointerKey {
        PointerType type;
        std::uint64_t id;
        friend bool operator==(PointerKey, PointerKey) = default;
    };
    struct PointerCapture {
        PointerKey pointer;
        Widget* widget;  ///< null: dropped; this pointer's events are ignored until its next Down
        std::uint32_t buttons;  ///< bit set of the buttons held down; the capture ends when it empties
        bool primary;           ///< button 0 was part of the press: the release may be a click
        bool primaryInside = false;  ///< button 0 was released inside the capturer
    };
    /// padWindow: the window the event was addressed to. The gamepad state records it as the
    /// pad's window, so an input redirect only overlays routing: when it ends, a held direction
    /// repeats where the host sends the pad's input.
    void routeEvent(const Event& e, WindowId padWindow);
    /// Switches the context's input family for e, before it is dispatched (toLayout: platform
    /// units to layout units).
    void noteInputFamily(const Event& e, float toLayout);
    void routePointer(const PointerEvent& e);
    /// The Down's click count: the platform's, else this window's (continuing the last Down of the
    /// same pointer and button inside the interval and slop).
    int countClick(const PointerEvent& e);

    // Tooltips (popup.cpp).
    /// Hides a hover tooltip (without emitting closed) and cancels the pending timer; a shown
    /// programmatic tooltip stays. Runs no user code, so the destruction path may call it.
    void hideHoverTooltip();
    /// The one place that decides what the hover tooltip is for: `w`, the widget under the mouse or
    /// pen k, disabled or not (null: none, and always none while a drag runs). A change hides the
    /// tooltip and starts that of `w` (hoverChangedForTooltip).
    void setTooltipTarget(Widget* w, PointerKey k);
    /// A drag began, in any window: no hover or focus tooltip waits or shows. Runs no user code.
    void dragStartedForTooltip();
    /// A drag ended, in any window: the next update looks the hover up again and then starts the
    /// focus tooltip that is owed (always asked for after a sticky drag, `carried`). `byPointer`: the
    /// mouse, a pen or a finger ended it, so a hover tooltip wins over the focused widget's. No user code.
    void dragEndedForTooltip(bool carried, bool byPointer);
    /// Context::update, after refreshHover: starts the focused widget's tooltip when focusTipOwed_ is
    /// set, by focusMovedForTooltip's rules, unless a programmatic one shows or, after a drag the
    /// pointer ended, a hover one waits or shows. With focusTipFirst_ it holds the hover one back.
    void startOwedFocusTooltip();
    /// When the hover tooltip, waiting or shown, has a tooltipAt answer's text: hides it, and the
    /// next Move asks again (tooltipSpotStale_). Runs no user code.
    void dropTooltipSpot();
    /// Hides a shown programmatic tooltip (nothing else). Runs no user code.
    void dropProgrammaticTooltip();
    /// Hides a shown focus tooltip (setTooltipOnFocus) and cancels a pending one. Runs no user
    /// code, so the destruction path may call it.
    void hideFocusTooltip();
    /// Called when the window's focus moves, and when focusVisible() turns on: hides the focus
    /// tooltip, then starts its timer for the focused widget when tooltipOnFocus_, focusVisible_
    /// and the widget (or an ancestor) has a tooltip; starting it cancels a pending hover
    /// tooltip. Runs no user code.
    void focusMovedForTooltip();
    /// The focus timer's callback: shows the focus tooltip when the focus and the ring are
    /// still focusTipSource_'s.
    void showFocusTooltip();
    /// Why a tooltip is presented (presentTooltip's checks after a content factory ran).
    enum class TipCause : std::uint8_t { Hover, Programmatic, Focus };
    /// Hides the popup and retires its content widget (hidden now, removed at the next flush).
    /// Animated plays the theme's on-disappear for "Tooltip" as a ghost, if it has one.
    /// Runs no user code.
    void hideTooltipPopup(Transition mode = Transition::Animated);
    /// Removes a content widget kept for the tooltip's exit ghost (tooltipRetired_), at the next
    /// flush. Runs no user code.
    void dropRetiredTooltipContent();
    /// Context::update, after the animation step: once the tooltip's ghost has ended, its retired
    /// content goes. Runs no user code.
    void settleTooltipGhost();
    /// Shows the popup for `anchor` (placed on `side` of spot, a window rect, when set, else
    /// below the anchor) with
    /// `text` when set, else with `owner`'s own tooltip (content, rich, plain). Builds a content
    /// widget in a dispatch scope; false when nothing was shown (no tooltip, a null or throwing
    /// factory, or a factory that removed the anchor or destroyed the window). After a content
    /// factory ran, the caller must not touch anything (the window may be gone) unless it is
    /// still inside its own dispatch scope.
    /// `cause`: Hover for the pending hover source (after a factory it must still be the
    /// pending, hovered source), Focus for the pending focus source (still focused, the ring
    /// still showing), else Programmatic (the anchor must still be in the modal region).
    bool presentTooltip(Widget& anchor, const Widget* owner, const std::string* text,
                        const std::optional<Rect>& spot, TipCause cause, TooltipSide side = TooltipSide::Below);
    /// presentTooltip's last step (no user code): fills the popup with `content` (named by
    /// owner's tooltip()), else `text`, else owner's rich or plain text, and opens it. False
    /// when there was nothing to show or the popup could not open.
    bool openTooltipPopup(Widget& anchor, std::unique_ptr<Widget> content, const Widget* owner,
                          const std::string* text, const std::optional<Rect>& spot, TooltipSide side);
    /// Whether showTooltip may anchor a tooltip at `anchor`: in this window, effectively visible,
    /// not being removed, not inside the tooltip, and the window not tearing down.
    bool mayAnchorTooltip(const Widget& anchor) const;
    /// Called on every change of tooltipTarget_: hides, records the answer for `hovered` at the pointer
    /// (tooltipSpot_, from hoverPos_ when it is k's, else the centre of `hovered`), then starts
    /// the timer when `hovered` is set, the pointer k is a mouse or pen, and that answer is a
    /// non-empty spot, or there is none and `hovered` or an ancestor has a tooltip().
    void hoverChangedForTooltip(Widget* hovered, PointerKey k);
    /// Called on a mouse or pen Move that left tooltipTarget_ on `hovered`, and when it was enabled
    /// or disabled under a resting pointer: asks again at `p`; an
    /// answer that differs from tooltipSpot_ (or any answer while tooltipSpotStale_) hides and
    /// starts again as above, the same one changes nothing.
    void hoverMovedForTooltip(Widget* hovered, PointerKey k, Vec2 p);
    /// The answer for `hovered` at p: the first tooltipAt answer of it and its ancestors
    /// (innermost first; an empty text becomes TooltipSpot{} and ends the walk), else nullopt.
    static std::optional<TooltipSpot> tooltipSpotFor(const Widget& hovered, Vec2 p);
    /// tooltipSpotFor inside a Context::DispatchGuard (a removal a tooltipAt requests is
    /// deferred). The outer nullopt: the widget is no longer tooltipTarget_, is being removed, or the
    /// window is tearing down, so the answer must not be used.
    std::optional<std::optional<TooltipSpot>> askTooltipSpot(Widget& hovered, Vec2 p);
    /// Starts the timer for `hovered` when tooltipSpot_ (or the tooltip() chain) has a text.
    void startTooltip(Widget& hovered);
    /// The timer's callback: shows the tooltip when tooltipTarget_ is still tooltipSource_.
    void showPendingTooltip();
    /// `type` is the pointer's (Mouse for a wheel): Widget::claimsPointerAt may depend on it.
    /// `skip`: a subtree treated as absent (a moving DockFrame looking under itself).
    Widget* hitTest(Vec2 p, PointerType type, const Widget* skip = nullptr) const;
    static Widget* hitTest(Widget& w, Vec2 p, PointerType type, const Widget* skip = nullptr);
    /// hitTest's slop pass at w (Widget::setHitSlop), p in w's own frame: among w's children
    /// with a slop that are visible, not input-excluded, not `skip`, hit-test visible and
    /// enabled, the one whose grown bounds contain p and whose bounds are nearest, the topmost
    /// on a tie. Null when none. No user code.
    static Widget* slopChild(Widget& w, Vec2 p, const Widget* skip);
    /// Offers e to target, then to each ancestor until one returns true.
    /// Returns whether one handled it.
    static bool dispatch(Widget* target, const Event& e);
    /// As dispatch, returning the widget that handled it (null: none).
    static Widget* dispatchConsumer(Widget* target, const Event& e);
    std::vector<PointerCapture>::iterator findCapture(PointerKey k);
    /// Sets hover_ to w; k becomes the owner, or there is no owner when w is null. A change made
    /// by a mouse or pen (or a clear) sets the platform cursor to w's cursor(), or Arrow for none,
    /// unless a mouse or pen holds a live capture (the capturer owns the cursor: applyCursor);
    /// a throwing setCursor is swallowed (the destruction path and hover refresh call this).
    /// Calls Widget::hoverWithinChanged on the chains that lose and gain the hover, except on the
    /// old chain's widgets inside `dying` (the silent destruction path). The hover tooltip goes by w
    /// too (setTooltipTarget).
    void setHover(Widget* w, PointerKey k, const Widget* dying = nullptr);
    /// setHover for a hit test's result: a disabled `hit` is not hovered (null), but it is what the
    /// hover tooltip is for.
    void hoverHit(Widget* hit, PointerKey k);
    /// setHover without the tooltip.
    void changeHover(Widget* w, PointerKey k, const Widget* dying);
    /// The pointer k left the window, or its finger was lifted: what it hovered is not any more, nor
    /// is a disabled widget under it the tooltip's.
    void pointerLeft(PointerKey k);
    /// k may change hover: nobody owns it, k owns it, or the owner holds no live capture.
    bool mayHover(PointerKey k) const;
    /// The widget holding the newest live mouse or pen capture (it owns the cursor), else null.
    /// Context-wide (one mouse): this window's first, else any other window's.
    Widget* cursorCapturer() const;
    /// Sets the platform cursor to the owner's cursor(): cursorCapturer(), else the mouse or pen
    /// hover's (Arrow with none, or when a touch owns the hover). Nothing while a drag session
    /// shows its own cursor, without a platform or while tearing down. Called when
    /// a capture starts, ends or is dropped, and by Widget::refreshCursor. Runs no user code; a
    /// throwing setCursor is swallowed.
    void applyCursor();
    /// Re-hit-tests hover at hoverPos_ after layout (Context::update), when hoverDirty_. Skipped
    /// while layout is still pending, with no stored position, while a touch owns hover (a
    /// finger's hover lasts only while it is down, and touch positions are never stored, so the
    /// refresh must not move it to the mouse's last point), while the stored pointer has any
    /// capture entry (live or dropped), or when it may not hover. Runs no user code.
    void refreshHover();
    /// Emits the owed hoverChanged signals (hoverQueue_), in order, skipping widgets that are
    /// dying, awaiting removal or no longer in this window. The caller holds a DispatchGuard.
    /// Signals owed meanwhile wait for the next call; after a throw the rest stay owed.
    void emitHoverSignals();
    /// Widget::capturePointer: moves e's capture from a descendant of `to` (or `to`) to `to`.
    bool transferCapture(Widget& to, const PointerEvent& e);
    /// Moves e's live capture to `to`, whichever widget holds it (transferCapture without the
    /// descendant rule): the old capturer gets PointerAction::Cancel, the release is no click.
    /// False, changing nothing, when e's pointer has no live capture.
    bool moveCapture(Widget& to, const PointerEvent& e);
    /// Press-drag-release (Decisions): after a Down, when a Menu opened during it and the press
    /// is still captured outside that menu's chain, the capture moves to the chain's root Menu.
    /// `top` and `generation` are the topmost open popup and its open count before the Down.
    void handPressToMenu(const PointerEvent& e, const Popup* top, std::uint64_t generation);
    /// Whether e's pointer is currently captured by w itself (not dropped, not moved elsewhere).
    bool capturedBy(const Widget& w, const PointerEvent& e) const;
    void refreshPressed(Widget& w);
    /// Widget::dropPointerCapture: drops k's capture when w holds it. No user code.
    void dropCapture(Widget& w, PointerKey k);
    /// The single place that forgets per-window pointer state for w's subtree, called when w is
    /// hidden, disabled or destroyed.
    /// `silent` (destruction safety net) clears focus without emitting blurred.
    /// Also erases popup-stack and auto-close entries inside the subtree that are hidden or being
    /// destroyed (a disabled popup stays on the stack, so it can still be dismissed), and, when
    /// silent, the subtree's afterLayout entries.
    void onSubtreeUnavailable(Widget& w, bool silent = false);
    /// Drops every pointer capture held inside w's subtree (the rest of each gesture is ignored
    /// until its next Down; the widget gets captureDropped unless silent). Runs no user code.
    /// (onSubtreeUnavailable, and Widget::setInputExcluded(true).)
    void dropCapturesIn(Widget& w, bool silent = false);
    /// The presses held inside w's subtree, which leaves `from` (removed, or moved under another
    /// parent): from and its ancestors, up to but not including `stop`, forget them. No user code.
    void pressesLeave(const Widget& w, Widget& from, const Widget* stop = nullptr);
    /// The Down: every enabled ScrollArea around target tracks the finger, as one whose Down
    /// bubbled there, and a scroll animation stops. No user code.
    void armTouchScroll(const PointerEvent& e, Widget& target);
    /// A Move of a finger in the list: whether a ScrollArea took it (its pan started). User code.
    bool startTouchScroll(const PointerEvent& e);
    /// The finger's Up, Cancel or new Down: the ScrollAreas forget it. No user code.
    void endTouchScroll(PointerKey k);
    /// Forgets the fingers that came down in w's subtree (not when it is only disabled), or outside
    /// the modal region, or all: they scroll nothing any more, and stay dead (Context::deadPress).
    /// `silent` (as onSubtreeUnavailable's): the ScrollAreas around it are not told, and track the
    /// finger until its next Down there; without a capture that starts nothing. No user code.
    void dropTouchScrollsIn(const Widget& w, bool silent = false);
    void dropTouchScrollsOutsideModal();
    void dropTouchScrolls();
    /// The wheel over a disabled widget: the enabled ScrollAreas around it, innermost first, until
    /// one scrolls.
    void scrollAround(const Widget& disabled, const ScrollEvent& e);

    // Focus and navigation (focus.cpp).
    void routeKeyboard(const Event& e);
    /// A GamepadAxisEvent (value already clamped): the focused widget, bubbling; with nothing
    /// focused, the modal. Returns whether a widget consumed it. The stick and trigger synthesis
    /// is fed from the unconsumed case.
    bool routeGamepadAxis(const GamepadAxisEvent& e);
    /// Offers a key-down that nothing consumed to Context::commands() (see CommandRegistry for the
    /// order). Returns whether a binding consumed it.
    bool routeShortcut(const KeyEvent& k);
    /// Offers a gamepad button-down that nothing consumed to the button bindings (the same
    /// scopes as routeShortcut). Returns whether a binding consumed it.
    bool routeButton(const GamepadEvent& g);
    /// The widgets whose scoped bindings apply, innermost first (empty with nothing focused and no
    /// modal). False while focus is inside an open Menu: no binding fires then.
    bool bindingChain(std::vector<const Widget*>& chain) const;
    /// Built-in key-down handling: Tab, arrows, Enter/Space activation and Back. Returns whether
    /// it used the key (see CommandRegistry for when plain keys come here before bindings).
    bool builtInKey(const KeyEvent& k);
    void setFocus(Widget* w);  ///< w is null or focusable, visible and enabled
    /// Calls Widget::focusWithinChanged on the ancestor-or-self chains below the nearest common
    /// ancestor of old and now: false on old's (except the widgets inside `dying`, the silent
    /// destruction path), then true on now's, innermost first. When focusWithinGone_ is set the
    /// old chain was already told (Widget::removeNow) and is skipped. No user code, no throw.
    void focusWithinMoved(Widget* old, Widget* now, const Widget* dying = nullptr) noexcept;
    /// Both return false when there was nothing to move focus to.
    bool navigateTab(bool backwards);
    /// Whether Widget::focus() on w would give it the focus now. No user code.
    bool takesFocus(const Widget& w) const;
    /// w.focus(), from a menu, the menu bar or another popup that had the focus: the user is back where
    /// they were, so a text field keeps its selection (TextField::focusChanged).
    void returnFocusTo(Widget& w);
    /// Set while returnFocusTo gives the focus, until the widget's focusChanged hook has run.
    bool focusReturns_ = false;
    /// The widget performEdit(a) would ask, which can do it now; null when there is none.
    Widget* editTarget(EditAction a) const;
    /// setFocus(w), then w->scrollIntoView() if w still has focus (keyboard and gamepad moves).
    void focusAndReveal(Widget* w);
    /// Arrows, the D-pad and the stick (direction is a unit axis vector): the focused widget's
    /// neighbour, then its focus groups' searches and edge rules, innermost first (focus_nav.cpp
    /// has the helpers). Returns false when nothing used the move.
    bool navigateSpatial(Vec2 direction);
    // Focus neighbours, groups and memory (focus_nav.cpp).
    /// Whether w could take focus from navigation now: in this window, drawn, focusable, enabled,
    /// visible, not dying or awaiting removal, and in the modal region.
    bool navEligible(const Widget& w) const;
    /// from's neighbour (or block) for d: true when it consumed the move (blocked, or focus went to
    /// the target or into it), false when there is none or it was ignored.
    bool followNeighbor(Widget& from, NavDirection d);
    /// Focuses `to`, a navigation winner found while searching `group` (null: the window), or,
    /// when `to` lies in a remembering group strictly inside `group` that focus is not in and that
    /// holds an eligible remembered widget, that widget (the outermost such group's). Reveals it.
    void focusNavWinner(Widget& to, const Widget* group);
    /// Records w in each remembering focus group among its ancestors (setFocus).
    void rememberFocus(Widget& w);
    void collectFocusable(Widget& w, std::vector<Widget*>& out) const;
    /// The root's focusable widgets, then the overlay's.
    std::vector<Widget*> focusOrder() const;
    /// focusOrder() into `out` (cleared first; its capacity is kept).
    void focusOrderInto(std::vector<Widget*>& out) const;
    /// Starts, changes or stops the platform's text input when the focused widget's
    /// acceptsTextInput() differs from textInputActive_, or its textInputOptions() differ from
    /// textInputOptions_ while active. `silent` (destruction path) swallows a throwing platform.
    void syncTextInput(bool silent);
    /// While text input is active, sends setTextInput(textInputOptions_) again (a pointer Down on
    /// the focused text-input widget: the user may have hidden the on-screen keyboard meanwhile).
    void reassertTextInput();
    /// After layout (Context::update): while text input is active, asks the focused widget (only
    /// that one) for its textInputArea() and sends it, scaled to platform logical units, through
    /// PlatformBackend::setTextInputArea when nothing was sent since text input started or the
    /// rect or the caret moved by more than 0.5 logical units since the last send.
    void sendTextInputArea();
    /// Keyboard avoidance (keyboard_avoidance.cpp), after layout in Context::update, inside a
    /// DispatchGuard. Returns whether the window needs the one extra layout pass (a new lift, a
    /// reveal's scroll or a restored offset).
    bool avoidKeyboard();
    /// The lift back to 0 and the saved offsets restored; returns whether layout is needed.
    bool releaseKeyboardAvoidance();
    /// Sets keyboardLift_; a change marks layout and hover dirty and requests a redraw.
    bool setKeyboardLift(float lift);
    /// Drops the avoidance's pointers into w's subtree (onSubtreeUnavailable). No allocation.
    void forgetAvoidanceIn(const Widget& w) noexcept;

    Context* ctx_;
    WindowId id_;
    Size size_;
    float dpi_;
    bool layoutDirty_ = true;
    std::uint64_t layoutEpoch_ = 0;
    std::uint64_t paintCount_ = 0;  ///< Context::paintWindow
    mutable std::uint64_t hashedPaint_ = 0;  ///< the paintCount_ contentHash_ was computed at
    mutable std::uint64_t contentHash_ = 0;
    bool clearBackground_ = false;
    bool fallbackFloating_ = false;
    bool detached_ = false;
    std::string title_;
    bool platformWindow_ = false;  ///< created through PlatformBackend::createWindow
    WindowKind kind_ = WindowKind::Normal;
    WindowState state_ = WindowState::Normal;
    bool emittingState_ = false;  ///< applyState is emitting: a nested one leaves its change to it
    /// The platform, when it offers `capability` and this window can use it; else null.
    PlatformBackend* platformWith(bool PlatformCapabilities::*capability) const noexcept;
    bool requestState(WindowState s);
    /// s within limits() (a zero side of a limit is none).
    Size limitedSize(Size s) const;
    /// What was asked for (cleaned); limits() has the maximum raised to the minimum.
    WindowLimits limits_{};
    WindowLimits limits() const;
    void changeLimits(const WindowLimits& next);
    /// Gives limits() to the platform, if it takes them.
    void sendLimits();
    std::function<void()> closeHandler_;
    bool tearingDown_ = false;
    DrawList drawList_;
    /// The Painter stacks and tessellation scratch Context::paintWindow reuses frame to frame.
    std::unique_ptr<detail::PainterScratch, detail::PainterScratchDeleter> painterScratch_;
    /// Created before the root. Both raw pointers stay valid while destroyed handlers run during
    /// teardown (the overlay's until its own step ends).
    Widget* overlayPtr_;
    std::unique_ptr<Widget> overlay_;
    Widget* rootPtr_;
    std::unique_ptr<Widget> root_;
    /// Open popups, bottom to top (raw: onSubtreeUnavailable erases an entry when its popup is
    /// hidden or destroyed, so a popup removed without close() never dangles).
    std::vector<Popup*> popups_;
    /// A popup queued for an auto-close: the overlay's arrange found it anchorless or with an
    /// empty anchor (checked again after the last layout round), or its owner was hidden
    /// (`always`: closes whatever its anchor).
    struct AutoClose {
        Popup* popup;
        bool always;
    };
    /// Queued auto-closes, decided by Context::layoutWindows after the update's last layout
    /// round. Purged like popups_; an open() of the popup drops its entry.
    std::vector<AutoClose> autoClose_;
    /// Spare buffers for onSubtreeUnavailable's purged popups and dropCapturesIn's dropped
    /// captures (taken and given back, so hiding a popup allocates nothing in steady state).
    std::vector<Popup*> purgedSpare_;
    std::vector<std::pair<Widget*, PointerKey>> droppedSpare_;
    std::vector<Widget*> modals_;  ///< the modal stack, topmost last
    /// detail::InputBlockHook: while it holds any owner, the window takes no input.
    struct InputBlock {
        std::shared_ptr<void> owner;
        std::function<void()> onEscape;  ///< the user's way out (an Escape key-down), or none
    };
    std::vector<InputBlock> inputBlocks_;
    /// An Escape key-down in a blocked window: runs the newest block's onEscape. False when no
    /// block has one.
    bool escapeInputBlock();
    /// What of e a blocked window still gets: releases, an axis as centred, the pointer leaving.
    std::optional<Event> letGoOf(const Event& e);
    /// Widgets whose afterLayout() runs after the next layout pass (Widget::requestAfterLayout).
    /// A destroyed widget's entry is erased by onSubtreeUnavailable's silent (destructor) path.
    std::vector<Widget*> afterLayout_;
    /// The requests Context::layoutWindows is running (it swaps them with afterLayout_, so both
    /// keep their capacity).
    std::vector<Widget*> afterLayoutDue_;
    /// From w's afterLayout(): whether another widget's is still to run, in this round or the next.
    bool afterLayoutWaits(const Widget& w) const;
    /// Widgets whose size changed in an arrange and whose `resized` has connections
    /// (Widget::sizeChanged), emitted by Context::layoutWindows' after-layout step. Purged like
    /// afterLayout_. resizedDue_ is the list being emitted (the two swap).
    std::vector<Widget*> resizedQueue_;
    std::vector<Widget*> resizedDue_;
    /// hoverChanged emissions owed (widget, inside), in hoverWithinChanged order
    /// (Widget::hoverWithinNotify), emitted by emitHoverSignals after each routed event and after
    /// the update's hover refresh. Purged like afterLayout_; hoverDue_ is the list being emitted.
    std::vector<std::pair<Widget*, bool>> hoverQueue_;
    std::vector<std::pair<Widget*, bool>> hoverDue_;
    /// Hover feedback owed (UiFeedback::Hover), queued by setHover, emitted by emitHoverSignals.
    /// Purged like hoverQueue_ (dropped, not moved, when a subtree changes window).
    std::vector<Widget*> hoverFeedback_;
    std::vector<Widget*> hoverFeedbackDue_;  ///< the list being emitted (the two swap)
    /// Emits Context::feedback Hover for hoverFeedback_, skipping widgets that are dying,
    /// disabled, awaiting removal or in another window. The caller holds a DispatchGuard.
    void emitHoverFeedback();
    /// One hovered widget per window, set by mouse/pen moves and by touch while down. The
    /// pointer that set it owns it; while the owner holds a live capture, no other pointer
    /// may change it.
    Widget* hover_ = nullptr;
    std::optional<PointerKey> hoverOwner_;
    /// The last position (layout units) of the mouse or pen, with its key. Touch is never stored.
    /// Only that pointer's Leave clears it; hiding or removing widgets does not. setUserScale
    /// rescales it, so it stays on the same platform point.
    struct HoverPos {
        PointerKey key;
        Vec2 pos;
    };
    std::optional<HoverPos> hoverPos_;
    /// Set by layout invalidation, visibility, enabled and hit-test visibility changes, and removal.
    bool hoverDirty_ = false;
    /// The tooltip popup (an internal Popup subclass, typeName "Tooltip"), created in the overlay
    /// on first use (raw: onSubtreeUnavailable clears it when it is destroyed); the widget
    /// the pending timer or the shown tooltip is for (cleared by every hide, and when it becomes
    /// unavailable); and the pending timer (cancelled by every hide and by teardown).
    Popup* tooltip_ = nullptr;
    Widget* tooltipSource_ = nullptr;
    /// The widget the hover tooltip goes by, and the pointer on it: hover_, or the disabled widget
    /// under a mouse or pen that hovers nothing; null while a drag runs. Kept when the tooltip hides,
    /// so it does not show again before the pointer leaves it; cleared when it becomes unavailable
    /// other than by being disabled.
    Widget* tooltipTarget_ = nullptr;
    PointerKey tooltipKey_{};
    /// tooltipTarget_ was disabled since the last refreshHover, which then asks tooltipAt again.
    bool tooltipTargetDisabled_ = false;
    /// The tooltipAt answer for tooltipTarget_ at the pointer (nullopt: none, so the
    /// tooltip() chain applies; an empty text: no tooltip there). Kept when the tooltip hides
    /// (a key-down), so the same spot does not show it again; replaced on every hover change.
    std::optional<TooltipSpot> tooltipSpot_;
    /// Set when the widget that answered tooltipSpot_ says its answers changed
    /// (Widget::tooltipSpotsChanged), or the strings or the region changed: the next Move asks
    /// again and starts afresh even when the answer is the same.
    bool tooltipSpotStale_ = false;
    TimerId tooltipTimer_ = TimerId::Invalid;
    /// The anchor of the shown programmatic tooltip (null: none, or the popup shows a hover
    /// tooltip), and its given text (nullopt: the anchor's own tooltip). Cleared by
    /// dropProgrammaticTooltip, by a hover tooltip replacing it, and when the anchor becomes
    /// unavailable (onSubtreeUnavailable).
    Widget* tooltipProgAnchor_ = nullptr;
    std::optional<std::string> tooltipProgText_;
    /// setTooltipOnFocus; the focused widget the pending focus timer or the shown focus tooltip
    /// is for (cleared by every focus-tooltip hide, and when it becomes unavailable); the
    /// pending timer; and the anchor of the shown focus tooltip (null: none, or the popup shows
    /// another kind; cleared with the programmatic anchor by hideTooltipPopup).
    bool tooltipOnFocus_ = false;
    Widget* focusTipSource_ = nullptr;
    TimerId focusTipTimer_ = TimerId::Invalid;
    /// The focus tooltip starts once the drag is over: it waited or showed when the drag began, the
    /// focus moved meanwhile, or a sticky drag ended. Cleared by every focus-tooltip hide.
    bool focusTipOwed_ = false;
    /// The drag that just ended was not ended by a pointer: the focus tooltip wins over a hover one.
    bool focusTipFirst_ = false;
    /// Where the mouse or pen rests while its tooltip is held back for the focused widget's (after such
    /// a drag): no hover tooltip starts until a Move to another place, or a press.
    std::optional<Vec2> hoverTipHeldAt_;
    /// Where the mouse or pen was when the last drag ended (null: not here, or it has left since): a
    /// Move to another place before the next update ends focusTipFirst_.
    std::optional<Vec2> dragRestAt_;
    Widget* tooltipFocusAnchor_ = nullptr;
    /// Set while a pointer Move is routed: a hover tooltip that starts then hides a focus
    /// tooltip (a hover change from a layout under a resting pointer does not).
    bool hoverByMove_ = false;
    /// Set while refreshHover re-hit-tests a resting pointer (a layout, scroll or animation moved
    /// what is under it): the hover follows, but no UiFeedback::Hover is queued.
    bool hoverRefreshing_ = false;
    /// The content widget (Widget::setTooltipContent) the popup shows, a child of tooltip_ (null:
    /// none). Raw: cleared when it is retired and when it is destroyed.
    Widget* tooltipContent_ = nullptr;
    /// A content widget retired by an animated hide: it stays a child of the tooltip, painted in
    /// its exit ghost, until the ghost ends (settleTooltipGhost), the tooltip shows or hides at
    /// once again, or it is destroyed (null: none).
    Widget* tooltipRetired_ = nullptr;
    /// Set by Widget::setEnabled(false) (and a move under a disabled, not hidden, parent) just
    /// before onSubtreeUnavailable, which takes and clears it first: only disabled, so a
    /// programmatic tooltip anchored inside stays, and so does a mouse or pen's hover tooltip.
    bool unavailableByDisable_ = false;
    std::vector<PointerCapture> captures_;
    /// A touch that came down on a disabled widget in an enabled ScrollArea: nothing holds it, and
    /// only its drag counts, which scrolls. The ScrollAreas around `target` track it; the one that
    /// starts to pan takes its capture, and the press leaves the list. The list keeps its capacity.
    struct TouchScroll {
        PointerKey pointer;
        Widget* target;  ///< the disabled widget
        int button;
    };
    std::vector<TouchScroll> touchScrolls_;
    /// A mouse or pen whose drag was cancelled (Escape) while its button was held, or whose live
    /// capture was dropped (onSubtreeUnavailable, pushModal): the release that ends its dropped
    /// capture re-hovers, so the hover and the cursor follow where it ended.
    std::optional<PointerKey> rehoverOnRelease_;
    struct LastDown {
        PointerKey key;
        double time;
        Vec2 pos;
        int button;
        int count;
        bool released = false;  ///< touch: the finger has been released (Up or Cancel)
    };
    std::vector<LastDown> lastDowns_;
    /// Nesting depth of routePointer (Widget::capturePointer works only inside it).
    int pointerRouting_ = 0;
    /// The gesture arena (gesture.hpp), created at the first Down whose path holds a recogniser.
    std::unique_ptr<detail::GestureArena> gestureArena_;
    /// While the arena's own Cancel of a won pointer runs (cancelForGesture): the arena hooks in
    /// routePointer, moveCapture and beginDrag stay out of it.
    bool gestureMuted_ = false;
    /// Runs routePointer's Cancel branch for k at pos (window layout units) with the arena muted:
    /// the capturer and its ancestors get PointerAction::Cancel, the drag press is forgotten. A
    /// recogniser that won k calls it (gesture arbitration rule 2). Nothing without a capture.
    void cancelForGesture(PointerKey k, Vec2 pos);
    /// After a button-0 Down's dispatch (routePointer): the arena joins the recognisers from
    /// target up to consumer (the root when null), when any of them has one or the arena is busy.
    void gestureDown(const PointerEvent& e, Widget& target, Widget* consumer);
    /// The built-in touch hold: one per touch finger whose Down's path wants it (a
    /// widget's acceptsTouchHold, or a context menu), with one Context timer at
    /// GestureSettings::longPressSeconds. The vector keeps its capacity.
    struct TouchHold {
        std::uint64_t id;      ///< the touch pointer
        Widget* target;        ///< the Down's hit target
        Widget* handler;       ///< a handler hold's widget (acceptsTouchHold); null: a menu hold
        Vec2 down;             ///< the Down's position, window layout units
        PointerEvent last;     ///< the finger's last event (its Down or last Move), window units
        TimerId timer = TimerId::Invalid;  ///< Invalid once fired (an at-Up hold)
        bool atUp = false;     ///< a menu hold past its deadline over a pending drag press
        bool secondary = false;  ///< handler's hold emits Widget::secondaryClicked, not touchHeld
    };
    std::vector<TouchHold> touchHolds_;
    /// The widget that marked the Down being dispatched as a continuous drag (detail::HoldHook),
    /// or null. Reset at every Down; compared, never dereferenced.
    const Widget* continuousDown_ = nullptr;
    bool touchHoldWalk_ = false;  ///< inside touchHoldOwner (detail::HoldHook::touchHoldAsks)
    /// After a touch button-0 Down's dispatch: arms a hold when the path wants one.
    void armTouchHold(const PointerEvent& e, Widget& target);
    /// The hold's deadline (its timer).
    void touchHoldDeadline(std::uint64_t id);
    /// Forgets the finger's hold (cancels its timer). No user code.
    void disarmTouchHold(std::uint64_t id);
    /// Forgets every hold whose target or handler is inside w (onSubtreeUnavailable), or outside
    /// the modal region (pushModal). No user code.
    void disarmTouchHoldsIn(const Widget& w);
    void disarmTouchHoldsOutsideModal();
    /// Every hold (suspend, a Down of another pointer, teardown). No user code.
    void disarmTouchHolds();
    /// The widget a hold at point (window units) on target goes to: the innermost one whose
    /// acceptsTouchHold is true (with `handlers`; menu stays null), or the one whose contextMenuFor
    /// answers a menu openContextMenu would show (menu set). Null when none, or when a widget on
    /// the way opens nothing. Mirrors openContextMenu's walk; calls only those two virtuals and,
    /// with `secondary` (and `handlers`), focusable(): then a widget with no context menu that
    /// takes activation and has a secondaryClicked connection also owns the hold, and *secondary
    /// is set true for it.
    Widget* touchHoldOwner(Widget& target, Vec2 point, bool handlers, Menu*& menu, bool* secondary = nullptr);
    /// A menu hold firing (at the deadline, or at the Up of an at-Up hold, `released`): claims the
    /// finger, cancels its capture (kept dropped until its Up unless released), a Medium haptic,
    /// touchContextPress from target up to the menu's owner, then the hold's walk again
    /// (touchHoldOwner, not openContextMenu's): the menu it answers opens at e.pos only when the
    /// same owner answers (nothing opens when a handler opened a modal or changed the owner).
    /// False, changing nothing, when no menu would open. User code.
    bool openHeldMenu(Widget& target, const PointerEvent& e, bool released);
    /// The finger's recognisers fail and every ScrollArea from target to the root forgets it.
    void claimHeldTouch(Widget& target, std::uint64_t id);
    Widget* focused_ = nullptr;
    bool focusAnnounced_ = false;  ///< focused_'s `focused` signal has been emitted
    /// The focused widget was destroyed (the silent path): focusChanged is owed.
    bool focusChangedOwed_ = false;
    /// Emits the owed focusChanged (nullptr, nullptr), if any.
    void emitOwedFocusChanged();
    /// Set while a keyboard or gamepad navigation runs (NavMove): setFocus takes it, and the
    /// first change it makes emits UiFeedback::FocusMove.
    bool navMove_ = false;
    /// Sets navMove_ for its lifetime (navigateTab, navigateSpatial, Menu's own navigation).
    struct NavMove {
        Window& w;
        explicit NavMove(Window& win) : w(win) { w.navMove_ = true; }
        ~NavMove() { w.navMove_ = false; }
        NavMove(const NavMove&) = delete;
        NavMove& operator=(const NavMove&) = delete;
    };
    /// The player whose focus routes the event being dispatched (Widget::hasInputFocus); -1:
    /// the window focus.
    int routingPlayer_ = -1;
    /// Sets routingPlayer_ for a scope, restoring the old value.
    struct RoutingPlayer {
        int& slot;
        int prev;
        RoutingPlayer(int& s, int p) : slot(s), prev(std::exchange(s, p)) {}
        ~RoutingPlayer() { slot = prev; }
        RoutingPlayer(const RoutingPlayer&) = delete;
        RoutingPlayer& operator=(const RoutingPlayer&) = delete;
    };
    /// Each player's focused widget (playerFocus), at most one entry per player, never null.
    std::vector<std::pair<int, Widget*>> playerFocus_;
    /// The player's scope (see playerFocus), or null. From scopeCache_, rebuilt when dirty.
    Widget* playerScopeOf(int player) const;
    /// Each player's first eligible scope in tree order (eligible: shown, enabled, not
    /// input-excluded, not dying or awaiting removal; the modal region is checked on use).
    /// Rebuilt lazily when scopesDirty_, which is set when a scope is set or cleared and when a
    /// subtree is attached (added or moved), shown, hidden, enabled, disabled, input-excluded or
    /// made unavailable (onSubtreeUnavailable, which also covers destruction), so it never holds
    /// a destroyed widget. A window with no scopes in any window skips it entirely.
    mutable std::vector<std::pair<int, Widget*>> scopeCache_;
    mutable bool scopesDirty_ = true;
    void rebuildScopeCache() const;
    /// sub was attached, shown, enabled or let back into input: the cache is dirty, and when sub
    /// holds a scope while some player has focus, each player's focus outside its (possibly
    /// new) scope is dropped at once. No user code.
    void scopesMayGain(const Widget& sub);
    /// The scope the pad's player routes in now (its player has a scope, no dismissible popup is
    /// open), or null; `player` receives the player.
    Widget* padScope(int gamepadId, int& player) const;
    /// Whether a player's focus holds w.
    bool playerHolds(const Widget* w) const;
    /// Sets the player's focus to w (null: clears it), keeping the Focused states right. No
    /// checks, no user code.
    void putPlayerFocus(int player, Widget* w);
    /// Drops playerFocus_[i], clearing the widget's Focused state unless it is still held. No
    /// user code.
    void dropPlayerFocusAt(std::size_t i);
    /// Drops the player focus inside w (w included), or on w alone. No user code.
    void dropPlayerFocusIn(const Widget& w);
    void dropPlayerFocusOf(const Widget& w);
    /// Drops each player's focus that is no longer a descendant of the player's scope.
    void prunePlayerFocus();
    /// A player's pad button (padScope found scope).
    void routePlayerButton(const GamepadEvent& g, int player, Widget& scope);
    /// A player's D-pad move from its focused widget, inside scope; false when nothing used it.
    bool navigatePlayer(int player, Widget& scope, Widget& from, Vec2 dir);
    /// Focuses the scope's first Tab stop for the player; false when there is none.
    bool focusFirstForPlayer(int player, Widget& scope);
    /// Like dispatch, bubbling from target but stopping after `last`.
    bool dispatchUpTo(Widget* target, const Event& e, const Widget* last);
    /// Appends start and its binding ancestors to chain (see bindingChain).
    void appendBindingChain(const Widget* start, std::vector<const Widget*>& chain) const;
    /// The candidate list navigation reuses (navigateSpatial, navigateTab, focusFirstIn), so a held
    /// D-pad's moves allocate nothing once it has grown (detail::NavScratch leases it; a nested
    /// navigation from a focus handler finds it leased and uses a list of its own).
    std::vector<Widget*> navScratch_;
    /// The binding chain routeShortcut and routeButton reuse (leased the same way), so a held
    /// D-pad at the end of a list, whose repeats fall through to the bindings, allocates nothing.
    std::vector<const Widget*> bindingScratch_;
    /// focused_'s ancestors already got focusWithinChanged(false) (a removal detaching the
    /// subtree that holds focus); the next focusWithinMoved skips the old chain.
    bool focusWithinGone_ = false;
    bool focusVisible_ = false;
    /// Whether text input is on for this window: the focused widget accepted text input at the
    /// last sync. Kept with or without a platform; setPlatform sends it to a new one.
    bool textInputActive_ = false;
    /// The options sent with the last start (meaningful while textInputActive_).
    TextInputOptions textInputOptions_{};
    /// The last area sent by sendTextInputArea, in platform logical units. Reset when text input
    /// stops and by Context::setPlatform, so the next active frame sends again.
    std::optional<TextInputArea> sentArea_;
    Insets safeInsets_{};
    bool respectSafeArea_ = true;
    /// Keyboard avoidance. keyboardRect_ is empty while the keyboard is hidden.
    std::optional<Rect> keyboardRect_;
    bool keyboardAvoidance_ = true;
    float keyboardLift_ = 0;
    /// What the last avoidance run saw; an equal key skips the run. `target` is only compared,
    /// never dereferenced, and is cleared with the key when its subtree becomes unavailable.
    struct AvoidKey {
        Rect keyboard;       ///< layout units
        const Widget* target = nullptr;
        Rect area;           ///< textInputArea().rect relative to the target's bounds() origin
        float cursorX = 0;
        Rect content;        ///< contentRect()
        std::uint64_t epoch = 0;
        friend bool operator==(const AvoidKey&, const AvoidKey&) = default;
    };
    std::optional<AvoidKey> avoidKey_;
    /// The ScrollAreas avoidance scrolled in this keyboard session: the offset before the first
    /// reveal and the one avoidance set last. Raw: forgetAvoidanceIn erases an entry whose area
    /// becomes unavailable (hidden, moved or destroyed), before it can dangle.
    struct AvoidedScroll {
        ScrollArea* area;
        Vec2 prior;
        Vec2 set;
    };
    std::vector<AvoidedScroll> avoidedScrolls_;
    /// A WorldScreen's window (set by WorldScreen): a surface in the world, not a display, so
    /// safeRect() and contentRect() are {0, 0, layoutSize()} whatever the safe insets and the
    /// scale preset's overscan and safeMargin.
    bool worldSurface_ = false;
    /// The WorldScreen that owns this window (set by WorldScreen, cleared when it goes): the
    /// accessibility tree reads its projection.
    WorldScreen* worldScreen_ = nullptr;
    /// A WorldScreen's content root: while the window holds the input redirect and nothing in it
    /// is focused, key and gamepad events are dispatched here (after a modal), so back still
    /// reaches the screen. Set and cleared by WorldScreen.
    Widget* unfocusedKeyTarget_ = nullptr;
    /// Set by Widget::notifyAccessibilityChanged on a widget of this window: the accessibility
    /// flush describes the window again even when it does not redraw, then clears it.
    bool accessibilityChanged_ = false;
    void setFocusVisible(bool v);
};

/// The toolkit's root object: owns the windows and what they share (theme, fonts, textures,
/// commands). update() routes the queued input and runs posted jobs, timers, animations and
/// layout; render() paints the windows and hands the frame to the renderer. It is used from one
/// thread; post() is the way in from others.
class Context {
public:
    Context();
    /// Destroys the windows (destroyed handlers fire), then the font provider. It never calls the
    /// platform or the renderer: detached OS windows and renderer textures belong to the
    /// backends, which free them in their own destructors. Destroy the Context first, then the
    /// backends, then SDL_Quit. The order between the backends is the backend's to define: a
    /// platform callback that captures the renderer must be cleared before the renderer goes (see
    /// the teardown notes on wb::sdl3::Platform).
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    /// Creates a window owned by the Context and requests a redraw. A `desc.detached` window gets
    /// an OS window from the platform when it supports several, and floats otherwise
    /// (Window::isFallbackFloating). If the platform's createWindow throws, no window is created
    /// and the exception propagates.
    Window& createWindow(WindowDesc desc);
    /// Deferred while dispatching. If the platform's destroyWindow throws, the window is still
    /// removed and torn down (its destroyed handlers run), then the exception propagates. A
    /// DockSpace's OS float window destroyed this way keeps its panels: the DockSpace parks them
    /// as closed first (dock.hpp, FloatClose); its close button goes through Window::requestClose.
    void destroyWindow(Window& w);
    /// Every window, in creation order.
    std::span<Window* const> windows() const { return windowPtrs_; }

    /// Thread-safe. Jobs run on the next update(), never during the drain that queued them.
    /// After queuing a non-empty job and releasing the post lock, post() calls the wake hook
    /// (see setWakeHook).
    void post(std::function<void()> job);
    /// UI thread only. The hook runs on the posting thread with no Context lock held; it may call
    /// post(); it must be cheap and thread-safe and call no other Context method. A null hook
    /// means no calls. An exception thrown by the hook propagates to the poster, and the job
    /// stays queued. A post() already running on another thread may still call the PREVIOUS hook
    /// after setWakeHook returns: the callable itself is kept alive, but nothing it captures by
    /// reference is. Whatever a hook uses must outlive any concurrent post(), so own it through
    /// the callable (for example by capturing a shared_ptr, as sdl3::Platform::wakeHook() does).
    void setWakeHook(std::function<void()> hook);
    /// Order inside update(): route events, posted jobs, timers, the pending texture names and
    /// windowScalesChanged (see "Texture names"), the touch controls' poll (touch_controls.hpp:
    /// only while one is held; then the events it queued are routed), the gamepad poll (stick and
    /// trigger synthesis, D-pad repeat; then the events its handlers queued are routed), animations (Animator: widget
    /// ticks, then animation instances, then due onFinish callbacks; time there is dt *
    /// animator().timeScale(); exits that ended let their ghosts go and their removals happen),
    /// styles (state transitions; then, inside a DispatchGuard, the enter and leave triggers the
    /// state changes queued and the restarts of theme-started animations whose widgets
    /// re-resolved their style), the theme-change notification (Widget::themeChanged, then
    /// themeChanged; see themeChanged), the same for the strings and the region (see
    /// stringsChanged), layout, the appear triggers of what became visible (so the first
    /// paint shows their first values; a host setter that throws there propagates and drops that
    /// update's remaining appear starts, while queued enter, leave and restart starts stay queued
    /// after a throw), the hover refresh, a stored deferred-flush error is
    /// rethrown, then each window's caret rectangle
    /// (PlatformBackend::setTextInputArea, while text input is active; a throw from it
    /// propagates), then, inside a DispatchGuard, the accessibility flush (only while a bridge
    /// is installed and a screen reader is active; see "Accessibility"). A re-entrant
    /// update() (called from a job or timer) does nothing, and so does an update() during
    /// ~Context. If a job throws, the exception propagates and the jobs not yet run go back to
    /// the front of the queue. Timers run inside a DispatchGuard; if one throws, the exception
    /// propagates and the other due timers stay queued for the next update().
    /// Layout runs in two rounds. Round 1, every window: layout if dirty, then
    /// the afterLayout() hooks (Widget::requestAfterLayout). Then, with no time passing, the
    /// styles of every window a hook ran in or that runs round 2 (a state a hook set resolves
    /// now, before the paint). Round 2, only the windows (those the hooks created included) that
    /// are layout-dirty or have pending afterLayout() requests after those hooks: layout if dirty
    /// (only the invalidated paths, through the layout caches), then the requests made by
    /// round-1 hooks or round-2 arranges. Requests made by round-2 hooks wait for the next
    /// update. So what an afterLayout() hook invalidates (rows a view binds) shows in the same
    /// update. After the last round, popups whose anchor a layout found out of view auto-close
    /// if it still is (see Popup), so a hook that brings the anchor back keeps its popup open.
    /// A throwing hook (or resized handler) propagates and round 2 does not run; the hooks and
    /// resized signals after it run in the next update.
    /// An animation that begins in an update (from an event, a job, a timer or a tick) gets at most one
    /// frame, 1/60 s, of that update's dt: a host may sleep and pass the whole wait, and what the
    /// next event starts still plays from its beginning. What was running gets all of it. So does what
    /// was started between two updates, since nothing says when in that time it began.
    /// Discards a prepared frame (see prepareFrame).
    void update(double dtSeconds);

    /// The sum of the finite, positive dt values passed to update().
    double time() const { return time_; }

    /// The gap two Downs must stay under to count as a double click (default 0.5 s). 0 turns the
    /// window's counting off (every Down without a platform count counts 1). A NaN or negative
    /// value is ignored.
    ///@{
    double doubleClickInterval() const { return doubleClickInterval_; }
    void setDoubleClickInterval(double seconds) {
        if (seconds >= 0) doubleClickInterval_ = seconds;  // false for NaN
    }
    ///@}
    /// Gesture tuning (gesture_settings.hpp). setPlatform
    /// copies PlatformBackend::gestureDefaults() in while setGestureSettings has never been called:
    /// code always wins. Sanitised: a non-finite or non-positive longPressSeconds, and a non-finite
    /// or negative doubleTapSeconds, touchSlop or doubleTapSlop, take the default value.
    ///@{
    const GestureSettings& gestureSettings() const { return gestureSettings_; }
    void setGestureSettings(GestureSettings s);
    ///@}
    /// Haptic feedback. Not owned; null clears. haptic does nothing without a backend or with
    /// GestureSettings::haptics off, and swallows a throw from the backend.
    ///@{
    void setHaptics(HapticsBackend* h) { haptics_ = h; }
    HapticsBackend* haptics() const { return haptics_; }
    void haptic(HapticFeedback f);
    ///@}
    /// UI feedback (see UiFeedback for the moments): the toolkit emits each moment once, with the
    /// widget concerned (the button, the popup, the screen; null when there is none), so an app
    /// plays its own sounds with no backend. Emitted on the UI thread, outside layout and paint
    /// (an auto-close's Close comes with its `closed`, after the layout pass), inside a dispatch
    /// scope: a handler may run any code, remove the widget (the removal waits for the scope)
    /// or open and close things, whose own moments it then hears.
    Signal<UiFeedback, Widget*> feedback;
    /// Emits `feedback` (f, w). The toolkit's widgets call it; a custom widget may too, for its
    /// own moments. Does nothing without a connected handler.
    void emitFeedback(UiFeedback f, Widget* w);

    /// Accessibility (accessibility.hpp). Host thread only.
    /// - The bridge is not owned; null clears. Detach it before the native Platform goes.
    /// - screenReaderActive is the platform's report (the native poll sets it; tests call it).
    /// - accessibilityTree() is null unless a bridge is installed and a reader is active. The tree
    ///   is built (every window described) when both become true, and freed when either becomes
    ///   false. With no tree there is no per-frame work and no allocation.
    /// - The flush, the last step of update(), inside a DispatchGuard: every window is described
    ///   again when a redraw was requested since the last flush, when one of its widgets called
    ///   notifyAccessibilityChanged(), or when its modal or focused widget changed; the new
    ///   descriptions and rects are compared with the stored ones, and the bridge gets the batch
    ///   of events (none: no call). A frame that changes no description allocates nothing.
    ///   - NodeChanged, or ValueChanged when only value or range changed. A node's ValueChanged
    ///     is sent at most once every 0.5 s of time(): a change inside that window is held and
    ///     sent when it ends; while one is held a one-shot timer wakes the host to send it.
    ///   - TreeChanged for a node whose child list changed (and a window's root when it is new, or
    ///     after setStrings);
    ///     FocusChanged when a window's focused node changed; ScreenChanged when its modal state
    ///     changed.
    ///   - A live node (info.live != Off) also produces an Announcement, its name and value
    ///     joined by ". ", or by a space after a name that ends in a punctuation mark, when it
    ///     appears in a window already described or its name or value changes.
    /// - requestAccessibilityAction returns false when the node is not in the tree (described on
    ///   demand counts) or does not list the action, and for a part whose number may name another
    ///   one since the last flush described it: a row or cell of an item view whose rows or columns
    ///   changed, a tab, a table header's section, a calendar's day, a splitter's handle. Otherwise the action is
    ///   posted (post(): the wake hook runs) and runs in the next update() among the posted jobs,
    ///   inside their DispatchGuard, through Widget::performAccessibilityAction or
    ///   performAccessibilityPartAction. A widget gone or awaiting removal by then is a no-op, as
    ///   is any action once the tree is freed. An action on such a part follows its row, cell, tab,
    ///   column, date or pair of panes until then, and is a no-op when it is gone or hidden.
    /// - The overload with partsChange is for a caller that read the node earlier (a copy of the
    ///   tree, an element kept from an older one): it gives the AccessNode::partsChange it read, and
    ///   an action on a part is also refused when the parts changed since, even if they were
    ///   described again. partsChange does not matter for a widget itself (part 0).
    /// - announce queues an Announcement for the next flush; with no tree it is dropped.
    /// - dumpAccessibilityTree describes the window into a temporary tree when none is active
    ///   (debugging); empty for an unknown window or one without a shown root.
    ///@{
    void setAccessibilityBridge(AccessibilityBridge* b);
    AccessibilityBridge* accessibilityBridge() const { return accessBridge_; }
    void setScreenReaderActive(bool on);
    bool screenReaderActive() const { return screenReaderActive_; }
    AccessTree* accessibilityTree() { return accessTree_.get(); }
    bool requestAccessibilityAction(AccessNodeId id, AccessAction action, AccessArgs args = {});
    bool requestAccessibilityAction(AccessNodeId id, AccessAction action, AccessArgs args, std::uint64_t partsChange);
    void announce(std::string text, AccessLive live = AccessLive::Polite);
    std::string dumpAccessibilityTree(WindowId w) const;
    ///@}
    /// Timers run on the app clock, time(): real elapsed time, never scaled by
    /// Animator::setTimeScale. addTimer's timers are one-shot (addRepeatingTimer repeats; the
    /// wb::Timer object in widgetbox/timer.hpp wraps both and cancels itself when destroyed).
    /// A timer that re-adds itself skips the periods missed after a large
    /// dt instead of catching up: the next due time is time() + delay at the moment it re-adds.
    /// Runs fn once, in the first update() whose time() is >= time() now plus delaySeconds.
    /// A NaN or negative delay counts as 0. An empty fn, or a delay for which time() + delay is not finite,
    /// returns Invalid.
    /// Due timers fire in due order, ties by creation order. A timer added by a timer callback
    /// fires no earlier than the next update(). UI thread only. ~Context drops pending timers.
    TimerId addTimer(double delaySeconds, std::function<void()> fn);
    /// Runs fn every intervalSeconds of time(), first at time() now plus the interval. Drift-free:
    /// each due time is the last due time plus the interval, not the fire time plus the interval.
    /// After a large dt it fires once and skips the periods it missed (the next due time is the
    /// first one past time()), so it fires at most once per update(). Ordered with the one-shot
    /// timers by due time, then creation. fn may cancel the timer (cancelTimer, also from inside
    /// fn) and may add timers. Returns Invalid for an interval that is not positive and finite,
    /// or one for which time() + interval is not finite, and for an empty fn. UI thread only.
    /// Both, in wb::App's handlers that run ahead of update() (App::setUpdateHandler, the event
    /// filter): "now" is the moment of the call, though time() moves on only in the update that
    /// follows. A timer started there after a long rest does not lose the rest.
    TimerId addRepeatingTimer(double intervalSeconds, std::function<void()> fn);
    /// Ignores unknown or already-fired ids. Stops a repeating timer, also from inside its own fn.
    void cancelTimer(TimerId id);
    /// Seconds until the earliest due time, clamped to >= 0, or nullopt when there are no timers
    /// and no animation work. Animations count too: a delayed instance's start (its remaining
    /// delay / timeScale, the Animator's times its subtree's (Widget::effectiveTimeScale); none
    /// while that is 0, so a frozen subtree's ticks and instances keep nothing awake; timers stay
    /// unscaled), and 0 while an instance runs past its
    /// delay, a widget ticks (Widget::startTicking) or an onFinish callback is due; a sleeping
    /// widget (Widget::sleepTicking) counts with its wake. An instance that shows on no drawn widget
    /// counts only with its end, and a widget that is not drawn and whose ticksWhenHidden() is false
    /// not at all, asleep or not. Animated skins count on the frame clock, whatever
    /// the time scale: the time to the earliest next frame change of a painted sprite sheet. So
    /// a host may sleep until then.
    std::optional<double> timeUntilNextTimer() const;
    /// Firing a timer does not by itself request a redraw; a timer that changes what is shown
    /// must call requestRedraw() (or change widget state, which does).
    void requestRedraw() {
        needsRedraw_ = true;
        ++redrawGeneration_;
    }

    /// Not thread-safe (use post() from other threads). Events are routed in queue order at the
    /// start of the next update(), before posted jobs; events queued while routing are routed in
    /// the same update, in up to 8 passes, and anything left waits for the next one. After the
    /// gamepad poll the queue is routed again, so what the synthesised events' handlers, posted
    /// jobs and timers of that update queued is routed in it too. Events for an unknown or
    /// destroyed window are dropped. A gamepad D-pad down for a direction already held (without
    /// repeat) is ignored until its up; host repeats must set GamepadEvent::repeat. A D-pad
    /// direction or A that the built-in navigation or activation did not use goes on to the
    /// button bindings.
    void queueEvent(WindowId window, Event e);
    /// For input that the host keeps for itself: in the same queue, and routed to nothing. It only
    /// sets the input family and activeGamepad(), by the rules and in the cases that queueEvent
    /// would (see inputFamily), so prompts show what the user holds. For presses, motion and text
    /// only: a release still goes to queueEvent, or what the UI saw pressed would stay so.
    void queueKeptInput(WindowId window, Event e);
    /// For hosts: a window of this Context lost the keyboard focus. In the same queue, before the
    /// key-ups at its end, so call it after queueing the releases the platform makes up for the keys
    /// still held (SDL sends them just before its focus-lost event). It only tells a running input
    /// capture that a modifier it waits for (InputCaptureOptions::modifierKeys) was let go by that,
    /// not by the user: the modifier is not taken and the capture goes on, so Alt+Tab binds no Alt.
    /// Nothing else changes, and keys still need their ups. sdl3::Platform::processEvent calls it.
    void keyboardFocusLost();
    /// For hosts: a window of this Context got the keyboard focus. In the same queue, so call it
    /// before queueing the key-downs the platform makes up for the modifiers already held (SDL on
    /// X11 and Wayland sends them just after its focus-gained event). Each modifier's first
    /// key-down after it, in the same update() and before any other press, is that of a key held
    /// since before the focus came: it routes and is in the modifiers held, but no input capture
    /// takes it, neither then nor at its release. Its next press is a new one. Nothing else
    /// changes. sdl3::Platform::processEvent calls it.
    void keyboardFocusGained();
    /// A pad connecting or leaving, in the same queue (so a pad's "added" is routed before its
    /// first button). UI-thread only, like queueEvent. An "added" for a known id updates its type
    /// and name silently; a "removed" for an unknown id is ignored.
    void queueGamepadDevice(GamepadDeviceEvent e);
    /// Input redirection (a focused WorldScreen). While a window is set, every KeyEvent,
    /// TextInputEvent, TextEditingEvent, GamepadEvent and GamepadAxisEvent routed for any window
    /// goes to that window instead, and so do the gamepad state's synthesised events and repeats
    /// (the stick's D-pad, the triggers, held-direction repeats, a disconnecting pad's releases).
    /// Pointer, scroll and OS-drop events are unchanged. The input family logic runs as usual.
    /// Null clears it; a window not of this Context is ignored. A change emits
    /// inputRedirectChanged with the new value (the same value again is a no-op). Destroying the
    /// window clears it before the window's teardown (its destroyed handlers see null). The
    /// platform's text input (IME, soft keyboard) is not redirected: it follows each window's own
    /// focused widget. The redirect is a routing overlay: each event goes where the redirect is
    /// when it is routed, so a release whose press was routed before a redirect change goes to
    /// the newly addressed window (the built-in navigation and activation act on downs only),
    /// and the gamepad state keeps each pad's held directions with the window its events were
    /// addressed to, so once the redirect ends their repeats and releases go there.
    /// The redirect is unconditional: a modal opened in another window (the main window) while
    /// it is set gets none of the keyboard, text or gamepad input until it is cleared (for a
    /// WorldScreen, leaveFocus() before opening the modal). A slot of inputRedirectChanged that
    /// throws does not undo the change: the error is stored and rethrown before redirectInput
    /// returns, or, inside a dispatch, by the next update() (like a deferred-flush error).
    ///@{
    void redirectInput(Window* w);
    Window* inputRedirect() const { return inputRedirect_; }
    Signal<Window*> inputRedirectChanged;
    ///@}

    using GamepadInfo = wb::GamepadInfo;
    /// The connected pads in connection order (kVirtualGamepadId is never listed). The span is
    /// valid until the next update().
    std::span<const GamepadInfo> gamepads() const { return gamepads_; }
    /// Emitted while routing: gamepadConnected for a new id only, gamepadDisconnected after the
    /// pad is forgotten.
    ///@{
    Signal<const GamepadInfo&> gamepadConnected;
    Signal<int> gamepadDisconnected;
    ///@}
    /// The pad used last: the one whose button down (not a repeat) or stick or trigger at 0.5 or
    /// more (the input family's thresholds) was routed last, any id but kVirtualGamepadId, also
    /// one not in gamepads(); nullopt before any. A change emits activeGamepadChanged with the
    /// new id while routing, before the event is dispatched. When the active pad disconnects,
    /// activeGamepad() becomes nullopt with no emission (gamepadDisconnected tells of it). A "press
    /// A to join" screen assigns players from it (setGamepadPlayer).
    ///@{
    std::optional<int> activeGamepad() const { return activeGamepad_; }
    Signal<int> activeGamepadChanged;
    ///@}
    /// Rumbles a pad in gamepads(): low and high (the low- and high-frequency motors) clamp to
    /// [0, 1] and seconds to [0, 10] (NaN counts as 0, so 0 strength or 0 seconds stops it), and
    /// the platform's PlatformBackend::rumbleGamepad gets the time in whole milliseconds. Returns
    /// the platform's answer; false without a platform, for kVirtualGamepadId or an id not in
    /// gamepads().
    bool rumble(int gamepadId, float low, float high, double seconds);
    /// Players: a game numbers its players (0, 1, ...) and gives each a pad; nothing is
    /// automatic (a "press A to join" screen does it from activeGamepadChanged).
    /// setGamepadPlayer gives the pad id (one in gamepads()) the player, shown in its
    /// GamepadInfo::player; a negative player clears it. A player already on another pad moves
    /// to this one and that pad gets -1. Each pad whose player changes is told through
    /// PlatformBackend::setGamepadPlayer (the old one first). The same assignment again,
    /// kVirtualGamepadId and an id not in gamepads() are no-ops. A disconnect forgets the pad
    /// and so its player. gamepadForPlayer: the pad the player is on, nullopt when none (or for
    /// a negative player).
    ///@{
    void setGamepadPlayer(int gamepadId, int player);
    std::optional<int> gamepadForPlayer(int player) const;
    ///@}
    /// Remapping: captureNextInput takes the next input of the kinds `options` allows before any
    /// routing (before the input redirect, a modal, a drag, widgets and bindings, in any window)
    /// and calls `done` once with it: a pad button down (not a repeat, any pad but
    /// kVirtualGamepadId), a trigger past 0.5 (options.triggers; a host's digital LeftTrigger or
    /// RightTrigger button counts as a button then), a stick axis past 0.5 as the direction it
    /// points along that axis (options.sticks), a key down (options.keys; a key without a Key, such
    /// as an accented letter's, as Key::Unknown with its CapturedInput::position, and never when
    /// the platform does not tell that; a modifier, Caps Lock or Num Lock only with
    /// options.modifierKeys), a press of one of a mouse's five buttons (options.mouse; never touch
    /// or a pen), a turn of the wheel by its larger axis (options.wheel). Only a new press is
    /// taken: one from before the capture, such as the click that started it, goes on and its
    /// release routes. A mouse press that would be click 2 or more (PointerEvent::clicks) after a
    /// click from before the capture is not taken either: it is swallowed with its release and the
    /// capture goes on, so a double click on the button that starts a capture binds nothing.
    /// The taken event never routes, and neither does what follows of it: the button's or key's up, its
    /// repeats and its text, the axis until it falls below 0.35 (that event routes), and the wheel
    /// for 0.25 s of time(). So a taken mouse press focuses nothing, closes no popup, starts no
    /// drag or gesture and clicks nothing where it is released, in any window, and it does not
    /// count towards a later double click; the pointer's moves still hover. When a release is
    /// lost, the next press of that key or mouse button is a new one. The input family and
    /// activeGamepad still follow a taken event. Everything else routes as usual meanwhile.
    /// Modifiers (options.modifierKeys, with options.keys): with options.combinations a modifier's
    /// press waits, seen by nothing. Released with no other key, button or wheel used since (input
    /// the host keeps counts, queueKeptInput), it is the key taken; a key, mouse button or wheel
    /// taken first has it in CapturedInput::mods. Without combinations it is taken on its press.
    /// Caps Lock and Num Lock always are. A modifier held since before the capture is never taken,
    /// but it is in mods. One let go because the window lost the keyboard focus (Alt+Tab;
    /// keyboardFocusLost) is not taken either, nor is one already held when the window gets the
    /// focus back (keyboardFocusGained).
    /// However the capture ends, the release of a press it took or held back stays swallowed.
    /// Cancels (done gets CapturedInput::cancelled()): the pad's Back and Key::Back while
    /// options.backCancels (otherwise Back is taken), Escape while options.keys is off or with
    /// options.escapeCancels (otherwise Escape is taken; both
    /// swallowed with their ups), options.timeoutSeconds of time() passing (> 0; checked in
    /// update() after the events), cancelInputCapture(), and a newer captureNextInput, which
    /// replaces this one before its done runs. One capture at a time; the capture ends before
    /// done runs, so done may start another. done runs inside a dispatch scope (removals it
    /// requests wait for it), and an exception from it propagates like a handler's. Destroying
    /// the Context drops the capture without calling done. An empty done is allowed.
    /// The owner-less form belongs to no widget or window: it outlives any window it was started
    /// from (a done that refers to that window's widgets must not outlive them). The form with
    /// an owner is the same, with two more ends; the binding buttons use it. The owner must be in a
    /// window of this Context, else done gets a cancelled result at once and a running capture is
    /// left alone.
    /// - Destroying the owner (removing it, destroying its window) drops the capture silently,
    ///   without calling done.
    /// - Once the owner can't be reached the capture is cancelled: it or an ancestor is hidden or
    ///   disabled (another tab, a screen pushed over it, a closed popup), or a modal of its window
    ///   that it is not inside is open. That is looked at before each event, which then goes where it
    ///   belongs, and in update(). done may start another capture; one for an owner that is still out of
    ///   reach takes nothing and is cancelled at the next look.
    /// An owner that is only scrolled out of view, drawn see-through, without the focus or in a
    /// minimised window keeps its capture, and so does one moved to another window.
    ///@{
    void captureNextInput(InputCaptureOptions options, std::function<void(const CapturedInput&)> done);
    void captureNextInput(Widget& owner, InputCaptureOptions options,
                          std::function<void(const CapturedInput&)> done);
    void cancelInputCapture();
    bool capturingInput() const { return capture_.has_value(); }
    ///@}
    /// The left stick navigates like the D-pad (a direction presses at 0.5 and releases below
    /// 0.35; the dominant axis wins) and the triggers become LeftTrigger and RightTrigger buttons
    /// (same levels), for axis events no widget consumed. A held D-pad direction, real or from the
    /// stick, repeats as GamepadEvent{..., repeat = true} to the pad's window after delaySeconds
    /// (default 0.4) and then every intervalSeconds (default 0.1), at most once per update. A
    /// delay that is <= 0 or not finite disables repeat; the interval is at least 1/240 s, and a
    /// non-finite one (NaN or infinite) counts as 1/240 s (as TouchButton::setRepeat). Both
    /// follow time(), so they stop with it.
    void setNavRepeat(double delaySeconds, double intervalSeconds);

    /// The last-used input family (default KeyboardMouse). Each event, as it is routed and before
    /// dispatch, may switch it: a pad button down (not a repeat) or a stick or trigger axis at 0.5
    /// or more, to the pad's family (Gamepad when its id is not in gamepads()); a touch or pen
    /// Down, to Touch; a mouse button Down, a wheel, 8 layout units of mouse travel since the
    /// family last left KeyboardMouse, or a key down (not a repeat), to KeyboardMouse. Key::Back,
    /// Key::Unknown (headset, media and OEM keys), a modifier, Caps Lock or Num Lock alone, text and composition
    /// events and the virtual pad never switch; while the family is Touch and a text-input widget is focused, keys are
    /// the soft keyboard's and do not switch. A pad disconnecting does not switch. A real change
    /// releases every held touch control when the new family is not Touch (touch_controls.hpp),
    /// then emits inputFamilyChanged and requests a redraw (of every window); the same family
    /// again is silent. wb::App starts mobile apps in Touch; embedded hosts set the family
    /// themselves.
    ///@{
    InputFamily inputFamily() const { return inputFamily_; }
    void setInputFamily(InputFamily f);
    Signal<InputFamily> inputFamilyChanged;
    ///@}

    /// Default themes::dark(). A null theme restores the default. Re-resolves every widget
    /// without animating and invalidates layout and paint. Stops following the system appearance
    /// (both overloads).
    void setTheme(std::shared_ptr<const Theme> t);
    /// As setTheme(t), but with transitionSeconds > 0 (and not reducedMotion()) every widget's
    /// style and part styles blend from their current resolved values to the new theme's over
    /// that time, Ease::OutCubic, whatever the styles' own transitionSeconds. The layout values
    /// (padding, fontSize, fontFamily, borderWidth) take the new theme's at once, so layout runs
    /// once, at the start; only paint values blend. A setTheme during the blend starts from the
    /// blended values; a state change during it starts the state's own transition from them.
    /// A non-finite or <= 0 time is setTheme(t). The window background clear
    /// (setClearBackground) and widgets resolved for the first time use the new theme at once.
    void setTheme(std::shared_ptr<const Theme> t, float transitionSeconds);
    /// The theme every widget resolves against unless a subtree has its own (Widget::setTheme).
    const Theme& theme() const { return *theme_; }
    /// Emitted by update() after setTheme (either overload, or the system appearance the Context
    /// follows), setFontProvider, a change of the provider's fontsGeneration() (a face added), a
    /// subtree's Widget::setTheme, a successful ThemeFile reload, or any other in-place edit of a
    /// theme in use (Theme::rule, setTokens: widgets re-resolve against it in the next update).
    /// Once per update at most, however many of these came before it. Before it, still in that
    /// update, Widget::themeChanged() runs on the widgets the change reaches: every widget in every
    /// window for a Context-wide change (setTheme, fonts), the subtree for Widget::setTheme, and
    /// the widgets that re-resolved for an in-place edit; each widget once, parents first. Both run
    /// after the styles step, so style() is already the new theme's, and before layout, so what
    /// they invalidate is laid out in the same update. Both run inside a DispatchGuard. A change
    /// made by a handler (a setTheme, a font added) is heard in the next update, never
    /// recursively. A throwing Widget::themeChanged() propagates from update(); the widgets not
    /// yet called, then this signal, follow in the next update. needsRedraw() stays true until
    /// that update, so a handler that sets a theme every time keeps the app from ever sleeping.
    Signal<> themeChanged;

    /// The library's own texts, English by default (see Strings). Puts a new table in place:
    /// strings() gives it at once, every window lays out again and is redrawn, and the next
    /// update() tells every widget (see stringsChanged), also when the texts are the same.
    void setStrings(Strings s);
    /// The texts the built-in widgets show and speak. The reference is good until the next
    /// setStrings. UI thread only.
    const Strings& strings() const { return *strings_; }
    /// The same table, never changed again: a holder keeps the old one when setStrings puts
    /// another in place. Call it on the UI thread; what it returned can be read on any thread.
    std::shared_ptr<const Strings> sharedStrings() const { return strings_; }
    /// How the built-in widgets write numbers and dates. A field that can't be used keeps its
    /// default (see Region). region() gives the result at once; the rest is as for setStrings,
    /// except that setting the same region again does nothing.
    ///@{
    void setRegion(Region r);
    const Region& region() const { return region_; }
    ///@}
    /// The side every window's layout starts from, unless a widget has a direction of its own
    /// (Widget::setLayoutDirection). LeftToRight by default. RightToLeft is for languages such as
    /// Arabic and Hebrew. setStrings does not set it: the app does, for example with
    /// languageDirection(). A change lays out and redraws every window; the same value again does
    /// nothing. It can change at any time, with menus and dialogs open.
    ///@{
    void setLayoutDirection(LayoutDirection d);
    LayoutDirection layoutDirection() const { return layoutDirection_; }
    ///@}
    /// Emitted by update() after setStrings or setRegion, once however many of them came before
    /// it. Before it, still in that update, Widget::stringsChanged() runs once on every widget in
    /// every window, parents first. Both run right after the theme-change step (see
    /// themeChanged) and before layout, so what they invalidate is laid out in the same update.
    /// Both run inside a DispatchGuard. A change made by a handler is heard in the next update,
    /// never recursively. A throwing Widget::stringsChanged() propagates from update(); the
    /// widgets not yet called, then this signal, follow in the next update. needsRedraw() stays
    /// true until that update, so a handler that calls setStrings every time, or throws every
    /// time, keeps the app from ever sleeping. A tooltipAt tooltip, waiting or shown, is hidden
    /// and asked again at the next pointer Move.
    Signal<> stringsChanged;

    /// Defaults to MonoTestFont. A null provider restores the default. Invalidates every window's
    /// layout and requests a redraw. The provider may call back into this Context (textures) from
    /// its destructor.
    ///@{
    void setFontProvider(std::unique_ptr<FontProvider> f);
    FontProvider& fonts() { return *fonts_; }
    ///@}
    /// Gives the app's word breaker to every text that wraps. Thai, Lao, Khmer and Burmese are written
    /// without spaces, so where their lines may break takes a dictionary, which the library does not
    /// have; without a word breaker their lines break between any two characters. An empty function
    /// removes it. It lays out every window again and requests a redraw, and it stays through
    /// setFontProvider. The font provider holds the function: one of your own that hands its work to
    /// another provider must pass it on (see FontProvider::wordBreaker), and a Context that never set one
    /// leaves its provider's alone. It runs during layout and must not change the Context or its widgets,
    /// except that it may set another word breaker, which counts from the next run of text on. When it
    /// throws, the text is laid out as without it, and the exception leaves the update() whose layout
    /// asked, else the next call that rethrows a deferred error (see "Deferred-flush errors" below).
    void setWordBreaker(WordBreaker words);
    /// Keeps Korean words whole in every text that wraps, editors included. Off by default: lines break
    /// between any two Korean letters, as Unicode's rules say. On, a line breaks only where a space or a
    /// sign allows it, never between two Korean letters or between one and a Latin letter or a digit,
    /// so a particle stays with its word. A word longer than the line is still cut, and Chinese and
    /// Japanese don't change. A change lays out every window again and requests a redraw; the same value
    /// again does nothing. It stays through setFontProvider. Text that an app lays out with the font
    /// provider itself has TextOptions::keepKoreanWords for it.
    ///@{
    void setKeepKoreanWords(bool on);
    bool keepKoreanWords() const { return keepKoreanWords_; }
    ///@}
    /// The shaped-text cache built-in widgets measure and shape through (with fonts()). It clears
    /// itself when the provider or its atlasGeneration(), fontsGeneration() or word breaker changes, and
    /// setFontProvider clears it. A custom widget may use it the same way.
    TextCache& textCache() { return textCache_; }
    /// The commands and key bindings shortcut routing matches (see CommandRegistry). It outlives
    /// every window, so destroyed handlers may still use it.
    CommandRegistry& commands() { return commands_; }
    /// The window that a command is used from, for its updater and its handler. An app with several
    /// windows has each command once, and its Copy is for the text of the window it was asked in:
    /// @code
    /// copy.onTriggered([&ctx] {
    ///     if (wb::Window* w = ctx.commandWindow()) w->performEdit(wb::EditAction::Copy);
    /// });
    /// @endcode
    /// - Set while Command::update and Command::trigger run for a shortcut, a pad's button, a menu, a
    ///   context menu, a menu bar or a toolbar (also when an open menu asks its commands again), and
    ///   while a handler of CommandRegistry::bindKey and bindButton or an action of Menu::addAction
    ///   does: the window of the key, of the menu or of the toolbar.
    /// - Null at every other time: in code that calls trigger() or update() itself, from a timer or a
    ///   plain button. A command triggered by the handler of another has that one's window.
    /// - A handler may destroy the window: it goes when the handlers have returned.
    Window* commandWindow() const { return commandWindow_; }

    /// Paints the tree depth-first into the window's own DrawList (cleared first). The reference
    /// stays valid until the next paintWindow of that window or its destruction. Does not lay out.
    /// Rethrows a stored deferred-flush error (see "Deferred-flush errors" below).
    const DrawList& paintWindow(Window& w);

    /// Whether a redraw was requested (requestRedraw(), or a change that shows) since render()
    /// last cleared it. A host that sleeps between frames renders only when it is true.
    bool needsRedraw() const { return needsRedraw_; }
    /// Sets the host's scale. userScale() is this value times scalePreset().scale (clamped to the
    /// valid range), so the preset's scale survives later calls.
    void setUserScale(float s);
    /// The effective scale: the host value from setUserScale times scalePreset().scale.
    float userScale() const;
    /// The scaling preset (default presets::desktop(), the identity). The value is sanitised
    /// (see sanitizedPreset() in scale_preset.hpp). A preset equal to the current one is a no-op;
    /// otherwise every window's layoutEpoch() changes, styles re-resolve without animating
    /// (fontScale), layout runs once in the next update, and scalePresetChanged fires once.
    ///@{
    void setScalePreset(ScalePreset p);
    const ScalePreset& scalePreset() const { return preset_; }
    Signal<> scalePresetChanged;
    ///@}
    /// The system text size factor (Android font scale, Dynamic Type), set by whoever knows it.
    /// NaN or <= 0 becomes 1. A change re-resolves styles without animating, relayouts once (the
    /// next update) when textScale() changed, and fires systemSettingsChanged once; an equal
    /// value is a no-op.
    ///@{
    void setSystemTextScale(float factor);
    float systemTextScale() const { return systemTextScale_; }
    ///@}
    /// The app's choice (default: off, or the platform's textScaleDefaults()). maxScale is
    /// sanitised: +inf becomes 8, NaN or < 1 becomes 1. Setting it marks it as the app's, so a
    /// later platform keeps it.
    ///@{
    void setTextScaleSettings(TextScaleSettings s);
    const TextScaleSettings& textScaleSettings() const { return textScaleSettings_; }
    ///@}
    /// followSystem ? clamp(systemTextScale(), 0.5, maxScale) : 1.
    float textScale() const;
    /// clamp(scalePreset().fontScale * textScale(), 0.5, 4): the one factor every font size is
    /// scaled by, except inside a Widget::setFixedTextSize subtree (see Widget::fontFactor).
    float fontFactor() const;
    /// Emitted by update() when fontFactor() differs from its value at the last emission (its
    /// value when the Context was made, before the first): after setScalePreset,
    /// setSystemTextScale or setTextScaleSettings, once per update however many changes came
    /// before it, and not at all when the factor ends where it started. In the same update's
    /// theme-change step (see themeChanged), Widget::themeChanged() runs first on every widget in
    /// every window, then this signal, inside the same DispatchGuard and after
    /// Context::themeChanged when both are owed. A font factor change alone does not emit
    /// Context::themeChanged. A change made by a handler is heard in the next update.
    Signal<> fontFactorChanged;
    /// Reduced motion. The platform's value (setSystemReducedMotion, by whoever knows it; default
    /// false) and the app's override (nullopt, the default, follows the system). Under
    /// reducedMotion():
    /// - a non-essential animation (Animator::StartOptions::essential false) that ends applies its
    ///   final values in the next update and completes in that update's callback phase; one that
    ///   repeats forever applies its first values and stays there (running, no redraws) until
    ///   stopped. Theme triggers and ScreenStack transitions follow the same rule;
    /// - style state transitions snap;
    /// - ScrollArea::overscrollStyle() is Off (a fling still runs; a showing overscroll settles in
    ///   the fling's next step).
    /// Turning it on finishes or freezes the running non-essential animations in the next update;
    /// turning it off affects only animations started afterwards. A change of the system value
    /// fires systemSettingsChanged once; any change of reducedMotion() requests a redraw.
    ///@{
    void setSystemReducedMotion(bool on);
    bool systemReducedMotion() const { return systemReducedMotion_; }
    void setReducedMotionOverride(std::optional<bool> v);
    std::optional<bool> reducedMotionOverride() const { return reducedMotionOverride_; }
    ///@}
    /// reducedMotionOverride().value_or(systemReducedMotion()).
    bool reducedMotion() const { return reducedMotionOverride_.value_or(systemReducedMotion_); }
    /// The system's dark or light appearance, set by whoever knows it (wb::sdl3::App; default
    /// Unknown). A change fires systemSettingsChanged once (an equal value is a no-op) and, while
    /// following, switches the theme.
    ///@{
    void setSystemAppearance(Appearance a);
    Appearance systemAppearance() const { return systemAppearance_; }
    ///@}
    /// Follows the system appearance with `t` (null themes: themes::dark() and themes::light()).
    /// Applies the matching theme at once, without a transition; on every later change of
    /// systemAppearance() calls setTheme(theme, t.transitionSeconds). With Unknown, the current
    /// theme stays. A theme object keeps being followed across in-place changes (Theme::assign,
    /// a ThemeFile reload). An explicit setTheme (either overload) stops following.
    void followSystemAppearance(AppearanceThemes t = {});
    /// Stops following; the current theme stays.
    void stopFollowingSystemAppearance();
    /// Whether the theme follows the system appearance (followSystemAppearance).
    bool followsSystemAppearance() const { return appearanceThemes_.has_value(); }
    /// Whether following uses `t` as its dark or light theme (a null one counts as the built-in).
    bool followsTheme(const Theme* t) const;
    /// Any of the system values (text size, appearance, reduced motion) changed.
    Signal<> systemSettingsChanged;
    /// The largest dpiScale() * userScale() over the windows, or 1 without windows.
    float largestWindowScale() const;
    /// Emitted in update() (after timers, before styles) when largestWindowScale() differs from
    /// its value at the last emission (1 before the first). A ThemeFile that rasterised SVG or
    /// chose from an image-set parses again on it.
    Signal<> windowScalesChanged;

    /// Whether Shortcut's Primary modifier is Cmd (Modifiers::super) rather than Ctrl. Defaults to
    /// the build platform (true when __APPLE__); a test or a host that knows better may set it.
    ///@{
    bool appleModifiers() const { return appleModifiers_; }
    void setAppleModifiers(bool apple) { appleModifiers_ = apple; }
    ///@}

    /// Both are non-owning and may be null (headless). A renderer attached late is given every
    /// registered texture; destroying a detached window calls platform->destroyWindow, except
    /// during ~Context, which never calls either backend.
    /// setPlatform with a different platform re-homes every detached window as createWindow
    /// would under the new one: its OS window is destroyed on the old platform, then re-created on
    /// the new one (with the window's current title, size and kind, and no desktopPos: the new
    /// platform places it) if it supports multiple windows (and, for a Preview window,
    /// PlatformCapabilities::previewWindows), and otherwise the window floats (isFallbackFloating;
    /// a running drag destroys its Preview window then). Exceptions from either backend are
    /// swallowed: a throwing destroyWindow on the old platform is ignored and the window is
    /// re-homed anyway, and a throwing createWindow on the new one leaves that window floating.
    /// WindowDesc::clearBackground is not re-resolved. Active text input (a focused widget that
    /// accepts it) moves too: setTextInput(id, nullopt) on the old platform, then (id, its
    /// options) on the new one, with exceptions swallowed; the next update() sends the new platform the caret
    /// rectangle. Then each window's focused text-input widget is sent an empty
    /// TextEditingEvent (bubbling as usual, inside a dispatch scope): a composition in progress
    /// ended with the old platform's input method. If a handler throws, the remaining windows are
    /// still sent theirs, then the first exception is rethrown (the platform is already switched).
    /// The same platform is a no-op.
    /// The old platform must still be alive when setPlatform is called: it is called for each
    /// detached window (destroyWindow) and for active text input (setTextInput(id, nullopt)).
    /// Throws std::logic_error when called from a handler that runs while a window is being
    /// destroyed (its blurred, popup-closed or drag hooks): that window's OS window belongs to the
    /// platform it was created on.
    ///@{
    void setRenderer(RendererBackend* r);
    void setPlatform(PlatformBackend* p);
    ///@}
    /// The attached platform, or null (headless). Widgets reach the clipboard through it.
    PlatformBackend* platform() const { return platform_; }

    /// Textures live in a CPU-side registry and are forwarded to the renderer. TextureId{1} is a
    /// built-in 1x1 white RGBA8 texture (the default font atlas); user ids start at 2.
    /// createTexture returns TextureId::Invalid (registering nothing) for a non-positive size or a
    /// pixel span that is not width*height*bytesPerPixel. updateTexture ignores an out-of-bounds
    /// region or a wrong-size span; destroyTexture ignores unknown ids and id 1.
    ///@{
    TextureId createTexture(TextureDesc desc, std::span<const std::byte> pixels);
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels);
    void destroyTexture(TextureId id);
    ///@}
    /// Registers a texture the renderer gets from elsewhere (a host-owned GPU texture bound with
    /// the backend's own call, such as wb::sdl3::Renderer::registerExternal). The registry keeps
    /// only `desc`, no pixels, and makes no renderer call for it, also while suspended:
    /// updateTexture ignores it, and it is never uploaded by setRenderer or resume(), nor
    /// replayed. destroyTexture works as for any texture: it erases the entry, requests a redraw
    /// and calls renderer->destroyTexture. While no renderer is usable (suspended, device-lost or
    /// none attached) the call is kept and sent to the first usable renderer: by resume(), or by
    /// setRenderer when it attaches a renderer outside a suspension (also the same renderer
    /// re-attached). Returns TextureId::Invalid (registering nothing) for a non-positive size.
    TextureId createExternalTexture(TextureDesc desc);

    /// Memory trimming (wb::App calls trimMemory on Lifecycle::LowMemory).
    /// - setTextureReloader lets trimMemory drop the texture's CPU copy: `reload` gives the pixels
    ///   back whenever something needs them (resume() after deviceLost(), resume() replaying a
    ///   texture changed while suspended, setRenderer, and an updateTexture that does not cover
    ///   the whole texture). Unknown ids, external textures and TextureId{1} are ignored. An empty
    ///   function removes the reloader, reloading a dropped copy first. The reloader goes with its
    ///   texture (destroyTexture). It runs on the host thread inside those calls and must not
    ///   create, update or destroy textures.
    /// - A reload that returns nullopt, the wrong number of bytes or throws gives a fully
    ///   transparent texture (all bytes 0) of the same size; textureReloadFailed is emitted for it
    ///   once per texture (the first failure only), in the next update(), inside its dispatch
    ///   scope; a failure while the host is idle waits for that update, and is emitted even if the
    ///   texture was destroyed by then. A later trim may drop that copy again, and a later reload
    ///   tries again.
    /// - trimMemory (host thread, between frames) clears textCache(), calls the font provider's
    ///   trimMemory with every texture id the windows' last painted draw lists use, drops the CPU
    ///   copy of every texture with a reloader, and, while the renderer is usable, calls
    ///   RendererBackend::trimMemory; it returns what each freed. It never renders and never
    ///   reloads. It discards a prepared frame and, unless suspended, requests a redraw. The next
    ///   frame draws the same as the last one. A second trim with nothing in between frees 0.
    ///@{
    void setTextureReloader(TextureId id, TextureReloader reload);
    MemoryTrimReport trimMemory();
    Signal<TextureId> textureReloadFailed;
    ///@}

    /// Custom shader names: a theme file's `shader:` property names a shader, resolved
    /// through shaderByName. registerShaderName binds `name` to `id`, replacing an earlier binding;
    /// ShaderId::Invalid removes it, and an empty name is ignored. The id is one the renderers'
    /// registerShader returned (the Context never checks it: an id no renderer knows composites
    /// plainly). shaderByName returns ShaderId::Invalid for a name never bound.
    ///@{
    void registerShaderName(std::string name, ShaderId id);
    ShaderId shaderByName(std::string_view name) const;
    ///@}

    /// Texture names (UI thread only). A skin may name its image
    /// (NineSlice::name) instead of holding a TextureId; the host's resolver maps the name to a
    /// TextureRef.
    /// - textureName interns `name` without resolving it (the same text gives the same id; empty
    ///   gives Invalid). A new name is pending.
    /// - Pending names are resolved in update(), after posted jobs and timers and before styles,
    ///   one resolver call each. resolveTextureName interns and calls the resolver now, returning
    ///   whether the name resolved (ThemeFile calls it once per name per parse, so a reload asks
    ///   again). The resolver is never called anywhere else: not during paint, layout, render()
    ///   or prepareFrame(), and never on another thread. Until a pending name resolves, its
    ///   lookup keeps the previous binding.
    /// - setTextureResolver marks every name pending; refreshTextureNames does too, and
    ///   refreshTextureName marks one (an unknown name is ignored). destroyTexture(id) marks every
    ///   name bound to id pending, and resume() after deviceLost() marks every name pending
    ///   (hosts re-register externals under new ids).
    /// - The result is sanitised: an invalid id or a non-positive or non-finite size counts as
    ///   unresolved, the region is clamped to the texture (empty after clamping, or not finite,
    ///   means the whole texture) and a density that is not a positive finite number becomes 1.
    /// - A changed binding requests a redraw. Skins never change layout. An Image that shows the
    ///   name also relayouts, when its displayed size (the region, or the whole texture, over the
    ///   density) changes.
    /// - textureNameUnresolved is emitted once per failed resolution inside update() (a
    ///   resolveTextureName reports through its result instead). Without a resolver, update()
    ///   unbinds the pending names, asking nothing and emitting nothing.
    /// - The Context keeps the resolver until it is replaced or the Context is destroyed: its
    ///   captures must outlive that, or the host calls setTextureResolver({}) first. The textures
    ///   it returns are the host's; the Context never destroys them.
    /// - The resolver may create or destroy textures and register externals. It must not call
    ///   update() or destroy the Context. A setTextureResolver, resolveTextureName or refresh call
    ///   made from inside it does nothing (resolveTextureName then returns {Invalid, false}).
    /// - A throw propagates (from update() or resolveTextureName). The name it was resolving is
    ///   left unbound until a refresh; in update(), the other pending names resolve in the next
    ///   update.
    ///@{
    void setTextureResolver(TextureResolver r);
    TextureName textureName(std::string_view name);
    std::pair<TextureName, bool> resolveTextureName(std::string_view name);
    void refreshTextureNames();
    void refreshTextureName(std::string_view name);
    ///@}
    /// Null unless the name is resolved (O(1)). The pointer stays valid until the name's next
    /// resolution.
    const TextureRef* lookupTexture(TextureName name) const;
    /// The interned text, or empty for Invalid or an unknown id.
    std::string_view textureNameText(TextureName name) const;
    /// Emitted with the name for each failed resolution inside update() (see
    /// setTextureResolver).
    Signal<std::string_view> textureNameUnresolved;

    /// Paints every window (in windows() order, empty ones included) and calls
    /// renderer->render once; the FrameOutput draw lists are valid during that call. Runs inside
    /// a DispatchGuard, so removals requested by the renderer are deferred. Clears needsRedraw,
    /// except when
    /// - a redraw was requested after the prepared frame it renders was painted (see prepareFrame);
    /// - the next update() has a themeChanged, fontFactorChanged or stringsChanged to tell;
    /// - an exception left the last update(), which may not have laid out: it stays set until an
    ///   update() comes to its end, so an exception in every update keeps the app from sleeping.
    ///
    /// While suspended (or after deviceLost) it makes no renderer calls and always clears it
    /// (resume() sets it again).
    /// With a prepared frame (see prepareFrame) it skips the font provider's beginFrame and all
    /// painting and renders the prepared outputs instead, consuming them.
    void render();

    /// Paints the next frame now, so that render() does not paint: calls fonts().beginFrame()
    /// once, then paintWindow for every window in windows() order, and stores one FrameOutput per
    /// window for the next render(). Borrowing hosts call it before acquiring their command
    /// buffer: every texture painting needs (new atlas pages included) is created here, and the
    /// next render() paints nothing. Runs inside a DispatchGuard and does not clear needsRedraw.
    /// A change made between prepareFrame() and render() (one that does not discard the frame,
    /// such as Label::setText) is not in the prepared frame: render() leaves needsRedraw set,
    /// so the change shows on the next frame.
    /// While suspended or device-lost it does nothing.
    /// The prepared frame is discarded (render() then paints itself) by update(), createWindow,
    /// destroying a window, Window::resize and Window::setDpiScale, setUserScale (each when the
    /// value changes), setTheme, setFontProvider, setStrings, setRegion and setLayoutDirection (when
    /// the value changes), Widget::setLayoutDirection (the same), suspend() and deviceLost().
    void prepareFrame();
    /// Whether a prepared frame is waiting for render().
    bool framePrepared() const { return framePrepared_; }

    /// suspend(): no renderer calls; texture changes update the registry only. Every window's
    /// tracked gestures stop (gesture.hpp rule 8: a begun recogniser's Cancelled runs, inside a
    /// dispatch scope) and their deadlines go, also when already suspended.
    /// deviceLost(): the renderer's textures are gone (no renderer calls until resume()).
    /// resume(): requests a redraw and brings the renderer up to date. After deviceLost() (or
    /// when the renderer was attached while suspended) it re-creates every registry texture;
    /// otherwise it replays only the changes made while suspended: destroyTexture for ids
    /// destroyed, createTexture (replacing) for ids created or updated. Untouched textures get
    /// no calls. External textures (createExternalTexture) destroyed meanwhile always get their
    /// destroyTexture, also before a full re-upload; they are never re-created. Without a
    /// renderer, resume() keeps those destroys for the next setRenderer.
    ///@{
    void suspend();
    void deviceLost();
    void resume();
    ///@}
    /// Between suspend() and resume().
    bool suspended() const { return suspended_; }

    /// Whether a dispatch scope (DispatchGuard) is open, so removals requested now are deferred.
    bool dispatching() const { return dispatchDepth_ > 0; }

    /// The animation runtime (animation.hpp), advanced by update().
    ///@{
    Animator& animator() { return animator_; }
    const Animator& animator() const { return animator_; }
    ///@}

    /// Drag and drop (drag_drop.hpp has the session's rules). Whether a drag runs: from its start
    /// until it has ended (false again inside `finished`).
    bool dragActive() const { return drag_ != nullptr; }
    /// Cancels the drag: the target gets dragLeave(), the source's finished gets Ignore. A no-op
    /// without a drag, and while one is ending (inside a drop hook). ~Context drops a drag
    /// without either call (its source and target die with the windows).
    void cancelDrag();
    /// Starts a sticky (click-to-drop) drag of `data` from `source` with no pointer held: the
    /// drop happens at the next primary press or touch tap (drag_drop.hpp, "Sticky drags").
    /// False, starting nothing, while a drag runs, while tearing down, or when the source is in
    /// no window (or is being destroyed or removed). No target is asked before the first Move or
    /// the dropping press.
    bool startStickyDrag(Widget& source, DragData data, DragOptions options);
    /// Whether the running drag is a sticky one.
    bool dragSticky() const;

    // Deferred-flush errors: when the outermost DispatchGuard closes, deferred window
    // destructions run, and an exception from one (a throwing PlatformBackend::destroyWindow)
    // does not stop the others. The first such exception is stored and rethrown by the next
    // update(), render(), prepareFrame(), paintWindow() or destroyWindow() called outside any
    // dispatch, once its own guard has closed. That may be a later, unrelated call when the
    // flush ran elsewhere (for example from Widget::remove or focus changes). ~Context drops a
    // stored error.

    /// RAII dispatch scope. Deferred removals run when the outermost scope ends.
    class DispatchGuard {
    public:
        explicit DispatchGuard(Context& c) : ctx_(c) { ++ctx_.dispatchDepth_; }
        ~DispatchGuard();
        DispatchGuard(const DispatchGuard&) = delete;
        DispatchGuard& operator=(const DispatchGuard&) = delete;
    private:
        Context& ctx_;
    };

private:
    friend class Widget;
    friend class Window;
    friend struct TestAccess;
    /// @cond WB_INTERNAL
    friend struct detail::DragEndHook;
    friend struct detail::PlatformChangeHook;
    friend struct detail::WindowGoingHook;
    friend struct detail::AnimatorCore;
    friend struct detail::TouchHook;
    friend struct detail::PressHook;
    friend struct detail::InputBlockHook;
    friend struct detail::ScrollMotionHook;
    friend struct detail::FollowedThemeHook;  // wb::App::unloadTheme keeps the following
    friend struct detail::ThemeReloadHook;    // a ThemeFile reload notifies themeChanged
    friend struct detail::UpdateHook;         // wb::App announces the time of the coming update
    friend class detail::BindingCapture;  // captureFor
    friend class detail::CommandWindowScope;  // commandWindow_
    friend class detail::GestureArena;  // the drag press's turn and its pending source (rule 7)
    friend class detail::AccessTreeBuilder;  // removalPending, the redraw generation, timers
    friend class Timer;  // timerDue and comingTime
    friend class Toast;       // comingTime
    friend class ScrollArea;  // comingTime
    friend class WorldScreen;  // queueOwnPointer
    friend class ItemView;  // layoutStep_, askRestingDrag, deferError and swallowRepeats
    friend class DockSpace;  // askDragAgain
    friend class DockArea;   // layoutTurns_
    friend class Image;      // textureSizeChanged_ and imageNamePending_
    /// @endcond

    struct Texture {
        TextureDesc desc;
        std::vector<std::byte> pixels;
        bool external = false;  ///< see createExternalTexture: no pixels, never uploaded
        TextureReloader reload;  ///< set: trimMemory may empty `pixels` (see setTextureReloader)
        bool reloadFailed = false;  ///< textureReloadFailed was queued for it already
    };
    /// Gives a texture whose CPU copy trimMemory dropped its pixels back (the reloader's, or
    /// transparent on failure). A no-op when the copy is there.
    void ensurePixels(TextureId id, Texture& t);
    void registerBuiltinTextures();
    void uploadAllTextures();
    bool rendererUsable() const { return renderer_ && !suspended_ && !deviceLost_; }
    void layoutWindows();
    void updateStyles(float dt);
    /// detail::UpdateHook: `dt` seconds have passed that the next update brings; nullopt: it is over.
    void announceUpdate(std::optional<double> dt);
    /// time() as it will be after the update that wb::App has announced (detail::UpdateHook), else
    /// time(). What counts from now starts here: a clock started at time() ahead of that update would
    /// lose the update's whole dt, which has passed already.
    double comingTime() const { return time_ + announced_; }
    /// Queues w and sets its pendingRemoval_ flag; flushDeferred clears the flag as it takes w.
    void deferRemove(Widget& w);
    void forget(Widget& w);  ///< widget is being destroyed
    void flushDeferred();
    void rethrowDeferred();
    /// Stores e for rethrowDeferred() unless an error is already stored (the flushDeferred rule).
    void deferError(std::exception_ptr e);
    void discardPreparedFrame();
    /// Texture names (texture_names.cpp). One entry per interned name, at index id - 1.
    struct TextureNameEntry {
        std::string text;
        std::optional<TextureRef> ref;
        bool pending = true;
    };
    /// Calls the resolver for entry i (resolvingTextureNames_ is up meanwhile), sanitises and
    /// stores the result, requesting a redraw when the binding changes. Returns whether it
    /// resolved. A throw leaves the entry unbound and propagates.
    bool resolveTextureEntry(std::size_t i);
    /// Stores entry i's binding. A change requests a redraw, and emits textureSizeChanged_ when the
    /// displayed size changes.
    void bindTextureName(std::size_t i, const std::optional<TextureRef>& next);
    void markTextureNamesPending();
    /// update()'s step: resolves the pending names, then emits windowScalesChanged when due.
    void resolvePendingTextureNames();
    void checkWindowScales();
    /// Clears `outputs` (keeping its capacity), then fonts().beginFrame() and paintWindow for every
    /// window, appending one FrameOutput each (render() and prepareFrame()).
    void paintFrame(std::vector<FrameOutput>& outputs);
    void destroyWindowNow(Window& w);
    void routeEvents();
    /// True if w or an ancestor is waiting for a deferred removal or for the exit that precedes
    /// its removal (O(depth): reads the flags).
    bool removalPending(const Widget& w) const;

    // The drag session (drag_drop.cpp). Input routing calls these.
    struct DragSession;
    struct DragPress;
    /// Calls ask with the event a drop on `target` would get now, when the drag at rest has it as
    /// its target.
    void askRestingDrag(const Widget& target, const std::function<void(const DragEvent&)>& ask) const;
    /// Asks the targets under a drag at rest that carries `format` once more, as a Move to where it is
    /// would: what lies under the pointer moved. User code.
    void askDragAgain(std::string_view format);
    /// A button-0 press captured by `capturer` (routePointer's Down) and handled by `consumer`
    /// (null: nobody): remembers it when the capturer or an ancestor is a drag source and the
    /// consumer, if any, is that source or one of its ancestors. One slot per Context.
    void dragPressed(Window& w, Widget& capturer, const Widget* consumer, const PointerEvent& e);
    /// A Move of a captured pointer: starts the remembered press's drag when it qualifies.
    /// Returns whether the session took the Move.
    bool dragPressMoved(Window& w, const PointerEvent& e);
    /// Up or Cancel of a pointer: forgets its press.
    void dragPressEnded(const Window& w, const PointerEvent& e);
    /// What a Move does to the remembered press: not its pointer (Ignore), not yet past its
    /// threshold (Wait), forgets it (Drop: a quick touch swipe, or a session already running), or
    /// starts its drag (Start). No side effect.
    enum class DragPressStep : std::uint8_t { Ignore, Wait, Drop, Start };
    DragPressStep dragPressStep(const Window& w, const PointerEvent& e) const;
    /// Whether the press's source may still start its drag for e. No side effect.
    bool dragPressReady(const Window& w, const Widget* source, const PointerEvent& e) const;
    /// Whether this Move starts the remembered press's drag (dragPressMoved's test, no side
    /// effect): the gesture arena's turn for the drag source (gesture.hpp, rule 7).
    bool dragPressWouldStart(const Window& w, const PointerEvent& e) const;
    /// The source of a press of window w's pointer that may still start a drag, or null.
    const Widget* dragPressSource(const Window& w, PointerType type, std::uint64_t id) const;
    /// Where the session's pointer is: a window and a position in it (layout units).
    struct DragSpot {
        Window* window;
        Vec2 pos;
    };
    /// Whether the session owns this pointer event of window w: the origin window's, with window
    /// positions (PlatformBackend::windowOrigin) any window's, and without them still the Up and
    /// Cancel another window of this Context reports (they end the drag).
    bool dragOwns(const Window& w, const PointerEvent& e) const;
    /// Whether a drag session shows its own cursor (Arrow or NotAllowed): a mouse or pen drag of
    /// ours, not an OS drag. No user code.
    bool dragShowsCursor() const;
    /// A position of window w (layout units) in the platform's global desktop space, or nullopt
    /// when the platform reports no position for w. No user code.
    std::optional<Vec2> dragDesktop(const Window& w, Vec2 pos) const;
    /// A pointer event of the session's pointer, routed by window `from`.
    void dragPointer(Window& from, const PointerEvent& e);
    /// An OsDropEvent of window w (pos in layout units): starts, moves, fills or ends an OS drag.
    void dragOs(Window& w, const OsDropEvent& e);
    /// A key or gamepad event of any window: Escape, Back (key-down, no repeat) and gamepad B
    /// cancel (returns true: consumed); a modifier change asks the target again.
    bool dragKey(const Event& e);
    /// Starts the session (Widget::startDrag, or a drag source's press). `caller` gets no Cancel.
    bool beginDrag(Window& w, Widget& source, const Widget* caller, const PointerEvent& e, DragData data,
                   DragOptions options);
    /// The window and position under pos of window `from`: another window of this Context when
    /// the platform reports window positions and that window is under it, else `from` itself.
    /// No user code (a throwing platform query reads as nullopt).
    DragSpot dragLocate(Window& from, Vec2 pos) const;
    /// The mouse or pen is at pos in window `in` (null: in none), and in no other: the others forget
    /// its position and lose its hover, unless they hold its press. Every drag's end goes through it,
    /// so that one window hovers. It does not hover in `in`. No user code.
    void pointerNowIn(Window* in, std::uint64_t id, PointerType type, Vec2 pos);
    /// A drag ended at spot: pointerNowIn with what it tells of the mouse or pen, else with the window
    /// that one was last seen in (pointerSeen_).
    void dragPlacePointer(const DragSession& s, DragSpot spot);
    /// Makes spot the session's position, moving the preview into its window. No user code.
    void dragMoveTo(DragSession& s, DragSpot spot);
    /// Adds the preview to the current window's overlay when the options have a label or icon.
    void dragShowPreview(DragSession& s);
    /// Moves to spot, hit-tests there and asks the targets; updates the preview and the cursor.
    /// User code.
    void dragRetarget(DragSpot spot, Modifiers mods);
    /// Ends the session: a drop at spot, or a cancel. pointerEnded (its Up or Cancel) erases the
    /// pointer's dropped capture; otherwise it stays, so the rest of the gesture is ignored. User
    /// code.
    void endDrag(bool dropIt, bool pointerEnded, DragSpot spot, Modifiers mods);
    /// Ends it with no user code (~Context).
    void dropDragSilently();
    void dragStartAutoScroll(DragSession& s);
    void dragAutoScrollStep();
    /// Whether x may be asked as a drop target: alive in window w, enabled, not awaiting removal
    /// and, with `shown`, not under a hidden ancestor.
    bool dragTargetable(const Widget& x, const Window* w, bool shown) const;
    /// Called when w is destroyed (forget): the session and the press forget it.
    void dragForget(const Widget& w);
    /// Called when window w is being destroyed: a drag that started in it is cancelled (user
    /// code; silently during ~Context); a drag only over it goes back to its own window with no
    /// target (a sticky drag: no target and no preview until its next Move); a press in it is
    /// forgotten; the drag's preview window is forgotten.
    void dragWindowGone(Window& w);
    /// Called when w's input is blocked (detail::InputBlockHook): a drag that started in it or is
    /// over it is cancelled (user code) and a press in it is forgotten.
    void dragWindowBlocked(Window& w);
    /// The sticky drag's share of a pointer event of window w (the session's Moves, its dropping
    /// or cancelling Down, the Leave of its window): see dragOwns. User code.
    void dragStickyPointer(Window& from, const PointerEvent& e);
    /// Whether this Up or Cancel ends a press a sticky drag consumed (its dropping or cancelling
    /// Down): it is swallowed, in any window. A Down of that pointer forgets the record. No user
    /// code.
    bool dragSwallows(const PointerEvent& e);
    /// Shows, moves or removes the preview window for the session's position (drag_drop.hpp,
    /// "Feedback"), and puts the overlay preview back when there is none. No user code.
    void dragPlaceGhost(DragSession& s);
    /// Destroys the preview window, if any (deferred inside a dispatch scope). No user code.
    void dragDropGhost(DragSession& s);
    /// setPlatform: the old platform's pointer capture is released there, and a preview window
    /// the new platform cannot show goes. No user code.
    void dragPlatformChanged(PlatformBackend* old);
    /// Releases the platform pointer capture the session took. No user code.
    void dragReleaseCapture(DragSession& s);

    /// Declared before windows_ so it outlives widget destructors.
    CommandRegistry commands_;
    Window* commandWindow_ = nullptr;  ///< see commandWindow(); set by detail::CommandWindowScope
    /// Before windows_ too: ~Widget tells it (Context::forget).
    Animator animator_{*this};
    /// The touch controls (touch_controls.hpp) held down or owing a release, in press order; and
    /// the copy pollTouch walks (a handler may press or release controls). Both keep their
    /// capacity. Before windows_: a control leaves the list in its destructor.
    std::vector<detail::TouchHeld*> touchHeld_;
    std::vector<detail::TouchHeld*> touchPolling_;
    /// Told of every pointer Down a window routes (press_hook.hpp), in registration order. Before
    /// windows_: an observer leaves the list in its destructor. It keeps its capacity.
    std::vector<detail::PressObserver*> pressObservers_;
    /// Told when a ScrollArea starts or stops moving (scroll_motion_hook.hpp). Before windows_,
    /// as pressObservers_. It keeps its capacity.
    std::vector<detail::ScrollMotionObserver*> scrollObservers_;
    /// Polls every listed control against time_ (moved, held, repeated, owed releases) inside a
    /// DispatchGuard. Returns whether any was listed. User code.
    bool pollTouch();
    /// Releases every listed control (a family switch away from Touch). User code.
    void releaseTouch();
    std::vector<Widget*> pendingWidgets_;
    /// Recognisers removed (Widget::removeGesture) inside a dispatch: destroyed by flushDeferred.
    /// ~Widget (forget) destroys its own ones first.
    std::vector<std::unique_ptr<GestureRecognizer>> retiredGestures_;
    std::vector<Window*> pendingWindows_;
    std::vector<std::unique_ptr<Window>> windows_;
    std::vector<Window*> windowPtrs_;
    /// layoutWindows' round-1 list (a copy of windowPtrs_, since a hook may create a window),
    /// reused so a steady-state update allocates nothing. update() is not re-entrant and runs
    /// layout once.
    std::vector<Window*> layoutRound_;
    /// Bumped by each update before its layout: the layout rounds of one update share it.
    std::uint64_t layoutStep_ = 0;
    /// layoutWindows' windows in which a round-1 hook ran, and its round-2 windows (reused too).
    std::vector<Window*> layoutHooked_, layoutAgain_;
    /// Internal (detail::DragEndHook): emitted when a drag session ends by any path except the
    /// Context's teardown, after its cleanup and before the source's finished. Its slots are
    /// internal and run no user code.
    Signal<> dragEnded_;
    /// Internal (detail::PlatformChangeHook): emitted by setPlatform before it changes anything
    /// (the old platform still current, its windows still there). Its slots are internal and run
    /// no user code.
    Signal<> platformChanged_;
    /// Internal (detail::WindowGoingHook): emitted by destroyWindowNow for a window it destroys,
    /// after the window left the Context's list and its drag ended, before the platform window and
    /// the window's widgets go; never during ~Context.
    Signal<Window&> windowGoing_;
    std::mutex postMutex_;
    std::vector<std::function<void()>> postQueue_;
    /// Guarded by postMutex_. post() copies the pointer under the lock and calls it after.
    std::shared_ptr<const std::function<void()>> wakeHook_;
    struct TimerEntry {
        TimerId id;
        double due;
        std::uint64_t seq;
        std::function<void()> fn;  ///< empty while a repeating timer's fn runs (update holds it)
        double interval = 0;       ///< > 0: repeating (addRepeatingTimer)
    };
    /// A pending timer's due time (wb::Timer::remaining), or nullopt for an unknown id.
    std::optional<double> timerDue(TimerId id) const;
    std::vector<TimerEntry> timers_;
    std::uint64_t nextTimerSeq_ = 1;
    double time_ = 0;
    double announced_ = 0;  ///< the dt of an announced update that has not started (comingTime)
    double doubleClickInterval_ = 0.5;
    GestureSettings gestureSettings_{};
    bool gestureSettingsSet_ = false;
    void textScaleChanged(float before);
    float systemTextScale_ = 1.0f;
    TextScaleSettings textScaleSettings_{};
    bool systemReducedMotion_ = false;
    std::optional<bool> reducedMotionOverride_{};
    Appearance systemAppearance_ = Appearance::Unknown;
    std::optional<AppearanceThemes> appearanceThemes_;
    /// setTheme without touching the following; seconds as setTheme's transitionSeconds.
    void applyTheme(std::shared_ptr<const Theme> t, float transitionSeconds);
    /// The theme-change step of update(): Widget::themeChanged() on every widget owed one (every
    /// widget after a Context-wide change), then themeChanged.
    void notifyThemeChanged();
    /// A Context-wide change (applyTheme, setFontProvider, a new fontsGeneration()): every widget
    /// in a window is owed a call at the next step.
    bool themeChangePending_ = false;
    /// Some widget has themeChangeDue_ set (Widget::setTheme, an in-place re-resolve, a call
    /// that threw before the rest).
    bool themeWidgetsPending_ = false;
    /// The signal is owed (every change above, and a ThemeFile reload).
    bool themeSignalPending_ = false;
    /// fontFactor() at the last fontFactorChanged (or when the Context was made).
    float notifiedFontFactor_ = 1.0f;
    /// fixedFontFactor() at the last theme-change step that compared it (or when the Context was made).
    float notifiedFixedFontFactor_ = 1.0f;
    /// clamp(scalePreset().fontScale, 0.5, 4): Widget::fontFactor() in a fixed text size subtree.
    float fixedFontFactor() const;
    /// fontFactorChanged is owed (a themeChanged() call before it threw).
    bool fontFactorSignalPending_ = false;
    /// The provider's fontsGeneration() notifyThemeChanged last saw (or setFontProvider set).
    std::uint64_t themeFontsGeneration_ = 0;
    /// notifyThemeChanged's widget list (kept for its capacity).
    std::vector<Widget*> themeWalk_;
    /// Never null; the table it points to is never changed.
    std::shared_ptr<const Strings> strings_ = std::make_shared<const Strings>();
    Region region_{};
    LayoutDirection layoutDirection_ = LayoutDirection::LeftToRight;
    /// Right to left was set on the Context, or on a widget that is or was in one of its windows.
    /// Until then Widget::layoutDirection() answers without a walk.
    bool layoutDirectionUsed_ = false;
    std::uint64_t layoutTurns_ = 0;  ///< changes of a direction, the Context's or a widget's
    /// setStrings and setRegion: lays out and redraws, and owes every widget a call.
    void stringsOrRegionChanged();
    /// Sets `due` on every widget in every window.
    void markEveryWidget(bool Widget::* due);
    /// Whether the next update() has a themeChanged, fontFactorChanged or stringsChanged to tell.
    bool noticeOwed() const;
    /// The strings step of update(): Widget::stringsChanged() on every widget owed one, then
    /// stringsChanged. As notifyThemeChanged.
    void notifyStringsChanged();
    /// The strings or the region changed: every widget in a window is owed a call at the next step.
    bool stringsChangePending_ = false;
    /// Some widget has stringsChangeDue_ set, and the signal is owed.
    bool stringsNoticePending_ = false;
    /// notifyStringsChanged's widget list (kept for its capacity).
    std::vector<Widget*> stringsWalk_;
    /// While following: the theme for systemAppearance() (applied at once, or with the
    /// following's transition), or nothing when it is Unknown.
    void applyAppearance(bool transition);
    /// While following: the theme for systemAppearance(), the dark one when it is Unknown, at
    /// once. Nothing when not following.
    void applyFollowedTheme();
    bool textScaleSettingsSet_ = false;
    HapticsBackend* haptics_ = nullptr;
    /// Accessibility (see there). The tree exists exactly while both are set, except that one
    /// freed during the flush's bridge call goes when the call returns.
    AccessibilityBridge* accessBridge_ = nullptr;
    bool screenReaderActive_ = false;
    bool accessFlushing_ = false;
    std::unique_ptr<AccessTree> accessTree_;
    /// Builds or frees the tree to match the bridge and the reader.
    void syncAccessibilityTree();
    /// keyboardFocusLost() or keyboardFocusGained(), at its place in the queue.
    struct KeyboardFocus { bool gained; };
    struct QueuedEvent {
        WindowId window;
        std::variant<Event, GamepadDeviceEvent, KeyboardFocus> event;
        bool kept = false;  ///< queueKeptInput
        bool own = false;   ///< queueOwnPointer
    };
    std::vector<QueuedEvent> eventQueue_;
    std::vector<QueuedEvent> routing_;  ///< the pass being routed; both keep their capacity
    std::unique_ptr<detail::GamepadState> gamepadState_;
    /// A pointer event the library makes itself (WorldScreen): it gets the modifiers held when it is
    /// routed, and says nothing about them.
    void queueOwnPointer(WindowId window, const PointerEvent& e);
    void pollGamepads();
    struct PadRouter;
    void routePadEvent(WindowId window, const GamepadEvent& e);
    Window* inputRedirect_ = nullptr;
    std::vector<GamepadInfo> gamepads_;
    std::optional<int> activeGamepad_;
    /// The running input capture (captureNextInput).
    struct InputCapture {
        InputCaptureOptions options;
        std::function<void(const CapturedInput&)> done;
        double deadline = 0;  ///< time() at which it times out; 0: never
        const Widget* owner = nullptr;  ///< destroying it drops the capture (forget)
        /// A modifier pressed during it with nothing pressed since: taken when it is released.
        std::optional<Key> modifier{};
        /// A pad's buttons and triggers are swallowed and the capture goes on as if nothing had come;
        /// Back still cancels (KeyBindingButton).
        bool ignoresPads = false;
    };
    std::optional<InputCapture> capture_;
    /// What a capture took, held back or cancelled that still swallows its rest: a pad button, key
    /// or mouse button until its up, a pad axis until it falls below the release level.
    struct CaptureSwallow {
        /// KeyRepeat: only the key's repeats, until its up or a new press (swallowRepeats).
        /// KeyPlace: a key without a Key, by its place.
        enum class Kind : std::uint8_t { Button, Key, Axis, KeyRepeat, Mouse, KeyPlace } kind;
        int pad = 0;
        int code = 0;  ///< the GamepadButton, Key (KeyPlace: its place), GamepadAxis or PointerEvent::button
        friend bool operator==(const CaptureSwallow&, const CaptureSwallow&) = default;
    };
    std::vector<CaptureSwallow> captureSwallow_;
    /// The repeats of `key`, whose press was used up, go nowhere until it is released: an item
    /// view's Escape that cancelled an edit does not go on to close what the view is in.
    void swallowRepeats(Key key);
    /// A key was taken (or its repeat swallowed): the TextInputEvent it produces is swallowed
    /// too. Cleared by that text, the key's up or another key's down.
    bool swallowText_ = false;
    double wheelSwallowUntil_ = 0;  ///< time() until which a taken wheel turn is swallowed
    /// The modifiers held by the host's last key or pointer event, without `primary`'s rule: read
    /// heldModifiers().
    Modifiers heldMods_;
    /// The modifiers held now, for what the library delivers by itself: ScrollEvent::mods and the
    /// pointer events that no host sent.
    Modifiers heldModifiers() const;
    /// Bits of the eight modifier keys (input_capture.cpp): those down by their events, and those
    /// whose down came with the focus (keyboardFocusGained), until their up.
    std::uint8_t modifiersDown_ = 0;
    std::uint8_t heldOnReturn_ = 0;
    bool focusReturning_ = false;  ///< a modifier's down now is one that came with the focus
    /// What the captures keep track of in every event, before it is routed, kept or dropped: the
    /// modifiers held, and whether the modifier a capture waits for was used.
    void noteForCapture(const Event& e);
    /// The platform's click count of the last taken press of each mouse button: what a later
    /// count includes of it (clicksWithoutTaken).
    std::array<int, 5> takenClicks_{};
    /// A Down's platform click count (> 0) without the presses a capture took.
    int clicksWithoutTaken(const PointerEvent& e);
    /// A mouse press about to be taken: a widget that still holds the button, its last release
    /// lost, gets a Cancel (user code), since this press's release will not reach it.
    void endHeldMousePress(const PointerEvent& e);
    /// A taken mouse press starts the click counts again.
    void forgetClicks(const PointerEvent& e);
    /// The capture's (and its swallows') look at an event about to be routed: true when it took
    /// or swallowed it, so it must not route. May run done (user code). `target` is the window it
    /// would route to; with null (its window is gone or blocked) only the swallows are kept up to
    /// date, nothing is taken.
    bool captureEvent(const Event& e, Window* target);
    /// Ends the capture and calls its done with r.
    void finishCapture(const CapturedInput& r);
    /// captureNextInput's common part: installs the capture, then cancels the one it replaces.
    void startCapture(const Widget* owner, const InputCaptureOptions& options,
                      std::function<void(const CapturedInput&)> done, bool ignoresPads = false);
    /// captureNextInput with an owner, for a button that binds no pad input (ignoresPads).
    void captureFor(Widget& owner, const InputCaptureOptions& options,
                    std::function<void(const CapturedInput&)> done, bool ignoresPads);
    /// Whether a capture's owner can still be used: in a window, shown and enabled with its
    /// ancestors, not under another screen, and within the topmost modal's reach.
    bool captureReaches(const Widget& owner) const;
    /// Before each event and twice in update(): ends a capture whose owner can't be reached, with a
    /// cancelled result (user code), or silently when the owner is being removed.
    void checkCaptureOwner();
    /// update(): cancels a capture whose deadline has passed.
    void checkCaptureTimeout();
    /// Makes id the active pad (activeGamepad), emitting on a change; the virtual pad never is.
    void noteActiveGamepad(int id);
    InputFamily inputFamily_ = InputFamily::KeyboardMouse;
    float mouseTravel_ = 0;  ///< layout units since the family left KeyboardMouse
    Vec2 lastMouse_;
    bool haveLastMouse_ = false;
    void routeGamepadDevice(GamepadDeviceEvent& e);
    int dispatchDepth_ = 0;
    bool flushing_ = false;
    bool tearingDown_ = false;
    int windowsGoing_ = 0;  ///< destroyWindowNow calls running their hooks (setPlatform refuses)
    std::exception_ptr deferredError_;  ///< the first error from a deferred flush, not yet rethrown
    /// The drag session (shared: user code holds it alive while a hook runs, even when the hook
    /// ends the drag) and the press that may start one.
    std::shared_ptr<DragSession> drag_;
    std::shared_ptr<DragPress> dragPress_;
    /// The pointer whose press a sticky drag consumed: its Up (or Cancel) is swallowed.
    struct DragSwallow {
        PointerType type;
        std::uint64_t id;
        int button;  ///< a mouse or pen's dropping button (0 for touch)
    };
    std::optional<DragSwallow> dragSwallow_;
    /// A finger or pen that went down on a disabled widget: dead until it lifts, whatever becomes of
    /// the widget or its window. No widget hears the rest of it, in any window, but the ScrollArea
    /// that takes its pan (Window::armTouchScroll). The list keeps its capacity.
    struct DeadPress {
        const Window* world;  ///< the WorldScreen's window whose pointer it is (compared only), else null
        Window::PointerKey key;
        std::uint32_t buttons;  ///< the buttons held, as PointerCapture::buttons
    };
    std::vector<DeadPress> deadPresses_;
    void pressDead(const Window& w, const PointerEvent& e);
    /// Whether e, which w got, belongs to a dead press. Another button joins it, the Up of the last
    /// one or a Cancel ends it, and a Down without the Up before it is a new press. No user code.
    bool deadPress(const Window& w, const PointerEvent& e);
    std::vector<DeadPress>::iterator findDead(const Window& w, Window::PointerKey k);
    /// The mouse or pen that moved or pressed last, and the window that heard it (null: none has it).
    /// Forgotten with the window.
    struct PointerSeen {
        Window* window;
        PointerType type;
        std::uint64_t id;
    };
    std::optional<PointerSeen> pointerSeen_;
    /// The window that last set the platform cursor (compared, never dereferenced): a mouse Move
    /// in another window applies that window's cursor even when its hover did not change.
    const Window* cursorWindow_ = nullptr;
    /// The frame prepareFrame() painted: outputs for preparedIds_, in that order.
    bool framePrepared_ = false;
    std::vector<FrameOutput> prepared_;
    std::vector<WindowId> preparedIds_;
    /// render()'s outputs and paintFrame()'s copy of the window list, reused frame to frame so a
    /// steady-state render() does not allocate. A render() or paintFrame() nested in another (a
    /// paint override or a renderer calling back) uses its own vectors instead.
    std::vector<FrameOutput> renderOutputs_;
    std::vector<Window*> paintWindows_;
    int renderDepth_ = 0;
    int paintFrameDepth_ = 0;
    /// Counts requestRedraw() calls; prepareFrame() snapshots it so render() keeps a request made
    /// after the frame was painted.
    std::uint64_t redrawGeneration_ = 0;
    std::uint64_t preparedGeneration_ = 0;
    bool draining_ = false;
    /// update() has not come to its end: it runs now (draining_), or an exception left it.
    bool updateUnfinished_ = false;
    bool needsRedraw_ = false;
    std::shared_ptr<const Theme> theme_ = themes::dark();
    float userScale_ = 1.0f;  ///< the host's value; userScale() multiplies in the preset
    ScalePreset preset_ = presets::desktop();
    static constexpr bool kBuildIsApple =
#ifdef __APPLE__
        true;
#else
        false;
#endif
    bool appleModifiers_ = kBuildIsApple;
    std::unique_ptr<FontProvider> fonts_ = std::make_unique<MonoTestFont>();
    TextCache textCache_;
    /// The provider and fontsGeneration() the windows were last laid out with (layoutWindows
    /// bumps every window's layout epoch when either changes).
    const FontProvider* layoutFonts_ = nullptr;
    std::uint64_t layoutFontsGeneration_ = 0;
    /// Its wordBreakerGeneration() then.
    std::uint64_t layoutWordsGeneration_ = 0;
    /// As given to setWordBreaker, for the next provider.
    WordBreaker wordBreaker_;
    bool keepKoreanWords_ = false;
    /// Window layout epochs are drawn from here, so no two windows ever share one.
    std::uint64_t nextLayoutEpoch_ = 1;
    std::uint32_t nextId_ = 1;
    RendererBackend* renderer_ = nullptr;
    PlatformBackend* platform_ = nullptr;
    std::map<TextureId, Texture> textures_;
    std::uint32_t nextTexture_ = 2;
    std::map<std::string, ShaderId, std::less<>> shaderNames_;  ///< registerShaderName
    /// A deque, so an entry's text (handed to the resolver and to textureNameText callers as a
    /// string_view, and keyed by textureNameIds_) never moves when a name is interned.
    std::deque<TextureNameEntry> textureNames_;
    std::map<std::string_view, TextureName> textureNameIds_;
    /// A name's displayed size changed: the Images that show it relayout. Its slots run no user code.
    Signal<TextureName> textureSizeChanged_;
    /// An Image follows a name not resolved yet: render() keeps asking for the update that will.
    bool imageNamePending_ = false;
    TextureResolver textureResolver_;
    bool resolvingTextureNames_ = false;  ///< a resolver call is running (re-entrant calls do nothing)
    bool textureNamesPending_ = false;    ///< some entry may be pending (update() scans only then)
    float emittedWindowScale_ = 1;        ///< largestWindowScale() at the last windowScalesChanged
    bool suspended_ = false;
    bool deviceLost_ = false;  ///< also set when the renderer is attached while suspended
    /// Changes to replay on resume() (see there). Ids from firstSuspendedTexture_ on were
    /// created while suspended, so the renderer has never seen them.
    std::uint32_t firstSuspendedTexture_ = 0;
    std::set<TextureId> staleTextures_;
    std::set<TextureId> orphanedTextures_;
    /// Textures whose reload failed, emitted (textureReloadFailed) by the next update().
    std::vector<TextureId> failedReloads_;
};

namespace detail {
// Internal (wb::App::unloadTheme): applies the followed theme for systemAppearance() (the dark
// one when it is Unknown) at once without stopping the following, when the current theme goes
// but the following does not. Does nothing when the Context does not follow the appearance.
struct FollowedThemeHook {
    static void apply(Context& c) { c.applyFollowedTheme(); }
};
// Internal (ThemeFile): a successful reload changed a theme in place. The widgets using it are
// called when they re-resolve; the signal is owed even when none does (Context::themeChanged).
struct ThemeReloadHook {
    static void reloaded(Context& c) { c.themeSignalPending_ = true; }
};
// Internal (wb::App): before handlers that run ahead of update(), says how much time has passed that
// the coming update(dt) will bring. An animation they start or change then counts as one of that update,
// and a timer counts from the time that the update brings (Context::comingTime).
// Said again, the later time holds. It lasts until done(), after that update.
struct UpdateHook {
    static void announce(Context& c, double dt) { c.announceUpdate(dt); }
    static void done(Context& c) { c.announceUpdate(std::nullopt); }
};
}  // namespace detail

/// @}

}  // namespace wb
