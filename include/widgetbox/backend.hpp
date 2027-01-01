#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/text_scale.hpp"

namespace wb {

/// @addtogroup app
/// @{

enum class WindowId : std::uint32_t {};

/// What a window is for. Normal: an ordinary window. Preview: a drag's ghost that follows the
/// pointer outside every window (drag_drop.hpp); the platform gives it no OS decoration, keeps it
/// above other windows and shows it at once, never focused. It never takes focus, keyboard or text
/// input (Widget::focus() in it is a no-op), and it is never a drop target: windowAt never answers
/// it, and the drag session skips it if a platform does. The drag session asks for one only on a
/// platform with PlatformCapabilities::previewWindows.
enum class WindowKind { Normal, Preview };

/// What the platform reports about an OS window (Window::state). Minimized wins over Fullscreen,
/// which wins over Maximized: a minimised fullscreen window is Minimized.
enum class WindowState : std::uint8_t {
    Normal,      ///< at its own size
    Maximized,   ///< filling the desktop's usable area, with its title bar
    Minimized,   ///< out of sight, in the task bar or dock
    Fullscreen,  ///< the whole display, at the desktop's size (on phones: no system bars)
};

/// The ways up a phone app may turn (App::setOrientation, native::Platform::setOrientation).
/// Portrait and Landscape allow both of theirs.
enum class ScreenOrientation : std::uint8_t {
    Any,        ///< every way the system allows
    Portrait,   ///< upright, and upside down where the system has it (not on iPhones)
    Landscape,  ///< turned to either side
};

/// What kind of text a text-input widget takes: a hint for the on-screen keyboard and the input
/// method. Platforms that have no such keyboard ignore it.
enum class TextInputKind : std::uint8_t {
    Text,      ///< ordinary text
    Number,    ///< a number: a numeric keypad with a decimal point (iOS's has no minus sign)
    Password,  ///< a secret: a password keyboard, with no input method, autocorrect or suggestions
    Email,     ///< an e-mail address: a keyboard with '@' and '.', no capitals by default
    Url,       ///< a web address: a keyboard with '/' and '.', no capitals by default
    Phone,     ///< a telephone number: a phone keypad
    Search,    ///< a search query
    Name,      ///< a person's name: capitalised words by default
};

/// How the keyboard capitalises (TextInputOptions::capitalization). Default lets the kind decide
/// (sentences for Text and Search, words for Name, none for the rest). Off, not None, to stay
/// clear of the X11 macro.
enum class Capitalization : std::uint8_t {
    Default,     ///< the kind's own
    Off,         ///< no automatic capitals
    Sentences,   ///< the first letter of each sentence
    Words,       ///< the first letter of each word
    Characters,  ///< every letter
};

/// The label a phone keyboard's Return key should show (TextInputOptions::returnKey): a hint a
/// backend may honour. The SDL3 backend ignores it (SDL3 cannot set the label on any platform).
enum class ReturnKey : std::uint8_t {
    Default,  ///< the platform's own
    Done,     ///< "Done": the input is finished
    Go,       ///< "Go": open what was typed
    Next,     ///< "Next": move to the next field
    Search,   ///< "Search": run the query
    Send,     ///< "Send": send the message
};

/// How the platform's text input should behave for the focused widget
/// (Widget::textInputOptions, PlatformBackend::setTextInput). An aggregate with every field
/// defaulted, so designated initializers work; fields may be added at the end. Two options are
/// equal when every field is.
struct TextInputOptions {
    /// The kind of text, which picks the keyboard.
    TextInputKind kind = TextInputKind::Text;
    /// Whether the keyboard may autocorrect and suggest words. A Password kind never does.
    bool autocorrect = true;
    /// How the keyboard capitalises (Default: as the kind does). A Password or Number kind
    /// ignores it.
    Capitalization capitalization = Capitalization::Default;
    /// The Return key's label, a hint (see ReturnKey: the SDL3 backend ignores it).
    ReturnKey returnKey = ReturnKey::Default;

    /// Equal when every field is.
    bool operator==(const TextInputOptions&) const = default;
};

/// Where text input happens, for the platform's input method (the caret rectangle): `rect`, and
/// `cursorX`, the caret's x relative to rect.x in the same units. From
/// Widget::textInputArea the units are layout units in the widget's own frame (the window maps
/// it through render transforms before the platform sees it); in
/// PlatformBackend::setTextInputArea they are window-relative platform logical units.
struct TextInputArea {
    Rect rect;
    float cursorX;
};

/// The sizes an OS window may take, in platform logical units (PlatformBackend::setWindowLimits,
/// WindowDesc::limits). A zero width or height means no limit on that axis.
struct WindowLimits {
    Size min{};             ///< The smallest size.
    Size max{};             ///< The largest size.
    bool resizable = true;  ///< Whether the user can resize the window (code always can).

    /// Equal when every field is.
    bool operator==(const WindowLimits&) const = default;
};

/// How Context::createWindow makes a window.
struct WindowDesc {
    std::string title{};
    Size size{800, 600};  ///< Platform logical units.
    float dpiScale = 1.0f;
    /// Asks the platform for its own OS window. Without a platform that supports multiple
    /// windows, the window is still created logically and Window::isFallbackFloating() is true.
    bool detached = false;
    /// Whether paintWindow fills the window with the theme background first. Empty means true
    /// for a window that got an OS window from PlatformBackend::createWindow, and false for any
    /// other. Resolved once, when the window is created; a later setPlatform does not change it.
    /// A window whose renderer draws a scene under it (RendererBackend::hasScene) is not filled.
    std::optional<bool> clearBackground{};
    // Appended after clearBackground: designated initializers follow declaration order.
    WindowKind kind = WindowKind::Normal;
    /// The OS window's content top-left in the global desktop space of windowOrigin (see
    /// PlatformBackend). Empty: the platform places it. A platform without
    /// PlatformCapabilities::moveWindows ignores it.
    std::optional<Vec2> desktopPos{};
    /// The limits the window starts with, as Window::setMinSize, setMaxSize and setResizable
    /// would set them. A platform without PlatformCapabilities::windowLimits and a
    /// WindowKind::Preview window ignore them; with one, the Window's first size() is `size`
    /// within them.
    WindowLimits limits{};
};

/// The optional PlatformBackend services a platform offers (all false by default), from
/// PlatformBackend::capabilities(). Each flag names the calls it enables; callers do not rely on
/// a call whose flag is false (except windowPositions, below) and fall back instead: no OS
/// preview window, nothing raised, restored positions used as saved, and so on.
struct PlatformCapabilities {
    /// windowOrigin and windowAt answer. This documents the windowOrigin contract and is not a
    /// gate: positions are known for a window exactly when windowOrigin answers for it, so a
    /// backend that implements windowOrigin without capabilities() keeps its cross-window drags.
    bool windowPositions = false;
    /// moveWindow, and WindowDesc::desktopPos at creation.
    bool moveWindows = false;
    /// raiseWindow.
    bool raiseWindows = false;
    /// WindowKind::Preview windows (borderless, always on top, not focusable).
    bool previewWindows = false;
    /// globalPointerPos. Offered for hosts; the dock does not use it (SDL's mouse auto-capture
    /// delivers out-of-window positions to the origin window).
    bool globalPointer = false;
    /// setPointerCapture.
    bool pointerCapture = false;
    /// displays.
    bool displays = false;
    /// setWindowState and setWindowFullscreen (Window::setFullscreen, maximize, minimize,
    /// restore), and the platform reports the window's real state to Window::applyState. A phone
    /// that offers it has fullscreen only: the other states are refused there.
    bool windowStates = false;
    /// setWindowLimits, WindowDesc::limits and setWindowSize (Window::setMinSize, setMaxSize,
    /// setResizable, setWindowSize).
    bool windowLimits = false;
};

/// Alpha and colour contract for every RendererBackend:
/// - Vertex colours (Color::packABGR) and RGBA8 texture data are straight (non-premultiplied)
///   alpha and sRGB-encoded, as in CSS.
/// - A backend must produce source-over compositing in sRGB-encoded space, so 50% white over
///   black reads 128. A backend that premultiplies (on upload and in its shader) must do so
///   internally and keep this result.
/// - R8 textures are coverage masks (Effect::Textured) or distance fields (Effect::SdfText),
///   sampled as (1, 1, 1, r). The backend picks coverage or RGBA sampling from the texture's
///   registered format.
/// - A render target in an sRGB format blends in linear space, so only opaque colours are
///   guaranteed to match a non-sRGB target there; translucent pixels differ.
/// - Effect::Shadow is evaluated in the shadow's own frame, from each vertex's `uv` and
///   DrawCmd::shadowRect's size, never from vertex positions (see DrawCmd in draw.hpp).
/// - Layers (draw.hpp): a layer's content commands are contiguous and come before its
///   Effect::Layer command, which belongs to the parent layer (DrawCmd::layer is the DrawLayer's
///   parent); nested layers nest their ranges. Drawing every command except Effect::Layer and
///   Effect::Backdrop in order is the plain content, so a backend that knows no layers skips those
///   two kinds and draws the rest as before. A backend that composites layers renders each
///   layer's content into a texture of exactly DrawLayer::rect (window pixels). The GPU renderers
///   use R16G16B16A16 float layer textures holding premultiplied, sRGB-encoded colour, so a layer
///   composited 1:1 matches the plain drawing within 1 per channel (8-bit layers round stacked
///   translucent content twice). A backdrop's capture starts transparent, or opaque black under a
///   scene the renderer draws itself (hasScene).
///
/// R8 textures are coverage masks: the texel is coverage, sampled as (1, 1, 1, r). Glyph atlases
/// are R8, but RGBA8 for colour glyphs. RGBA8 pixel data is straight alpha.
enum class PixelFormat { RGBA8, R8 };

constexpr int bytesPerPixel(PixelFormat f) { return f == PixelFormat::RGBA8 ? 4 : 1; }

/// A texture's size in texels and its pixel format.
struct TextureDesc {
    int width;
    int height;
    PixelFormat format;
};

/// One window's frame. `drawList` is valid only for the duration of RendererBackend::render.
struct FrameOutput {
    WindowId window;
    Size pixelSize;  ///< window size * dpiScale (userScale does not apply)
    float scale;     ///< dpiScale * userScale: layout units to physical pixels
    const DrawList* drawList;
    /// World screens only (WorldScreen; 0 for every other window): differs from the last frame's
    /// when the screen must be drawn again, because its drawing changed (Window::contentHash) or
    /// WorldScreen::invalidateRender asked for it. A renderer that keeps the screen's texture skips
    /// a screen whose value is the one it drew last.
    std::uint64_t contentHash = 0;
};

/// Turns draw lists into pixels. Never owned by the Context; the backend decides whether it owns
/// or borrows the host's GPU submission.
class RendererBackend {
public:
    virtual ~RendererBackend() = default;
    /// Calling it for an id the renderer already holds replaces that texture (Context::resume
    /// relies on this to replay textures changed while suspended).
    virtual void createTexture(TextureId, const TextureDesc&, std::span<const std::byte> pixels) = 0;
    /// Replaces the pixels of a region of an existing texture: x, y, w and h are in texels, and
    /// `pixels` holds w * h tightly packed pixels in the texture's format.
    virtual void updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte> pixels) = 0;
    /// Frees the texture with this id.
    virtual void destroyTexture(TextureId) = 0;
    /// Context::prepareFrame() calls it after painting, with the frame render() will draw (the draw
    /// lists are valid only during the call): a renderer may create what the frame needs (offscreen
    /// layer textures) before the host acquires its command buffer. The default does nothing.
    virtual void prepareFrame(std::span<const FrameOutput>) {}
    /// Draws a frame: one FrameOutput per window (Context::render), each draw list valid only
    /// during the call.
    virtual void render(std::span<const FrameOutput>) = 0;
    /// Frees what the renderer can rebuild by itself (Context::trimMemory calls it on the host
    /// thread, between frames, while the renderer is usable) and returns the bytes freed. The
    /// next frame must render the same pixels. The default frees nothing.
    virtual std::size_t trimMemory() { return 0; }
    /// Whether the renderer draws a picture of the app's under this window's UI (a game's scene).
    /// Context::paintWindow asks, and then paints no window background (WindowDesc::clearBackground),
    /// which would hide it. Called on the thread that paints. The default is false.
    virtual bool hasScene(WindowId) const { return false; }
};

/// Haptic feedback, set with Context::setHaptics (a separate interface so a host that brings its own
/// PlatformBackend can still attach one). Devices without haptics do nothing. A throw from
/// perform is swallowed by Context::haptic.
class HapticsBackend {
public:
    virtual ~HapticsBackend() = default;
    virtual void perform(HapticFeedback f) = 0;
};

/// OS services. Never owned by the Context. setWindowRect and setWindowTitle may be called with
/// ids this platform did not create (for example a floating window, or one created before a
/// platform swap); ignore unknown ids.
class PlatformBackend {
public:
    /// NotAllowed: a drag over no target (drag_drop.hpp). ResizeNWSE and ResizeNESW: the diagonal
    /// resize cursors of a DockFrame's corners. Wait (busy), Progress (busy but usable),
    /// Crosshair, Grab (an open hand, over something draggable) and Grabbing (a closed hand,
    /// while dragging) are for apps (Widget::setCursor). A backend without one of these shows
    /// its nearest equivalent, else Arrow; the SDL3 backend shows Grab as its pointing hand and
    /// Grabbing as its move cursor, since SDL has no open or closed hand.
    /// A later 1.x release may add values at the end: a switch over them needs a default.
    enum class Cursor {
        Arrow, IBeam, Hand, ResizeH, ResizeV, Move, NotAllowed, ResizeNWSE, ResizeNESW,
        Wait, Progress, Crosshair, Grab, Grabbing
    };

    virtual ~PlatformBackend() = default;
    /// Whether the platform can open an OS window per detached window (WindowDesc::detached).
    /// When false, detached windows float inside the host's window instead.
    virtual bool supportsMultipleWindows() const = 0;
    /// Opens the OS window for a detached window (Context::createWindow, setPlatform). A throw
    /// propagates out of Context::createWindow.
    virtual void createWindow(WindowId, const WindowDesc&) = 0;
    /// Closes the OS window createWindow opened for this id.
    virtual void destroyWindow(WindowId) = 0;
    /// Moves and resizes the OS window (Window::setScreenRect).
    virtual void setWindowRect(WindowId, Rect screenLogical) = 0;
    /// Sets the OS window's title (Window::setTitle).
    virtual void setWindowTitle(WindowId, std::string_view) = 0;
    /// The system clipboard's text, UTF-8; clipboardText() is empty when it holds none.
    ///@{
    virtual void setClipboardText(std::string_view) = 0;
    virtual std::string clipboardText() = 0;
    ///@}
    /// Whether the clipboard holds text, without reading it (no allocation: the edit bar asks at
    /// each show whether Paste applies). Non-const as clipboardText() is. The default reads
    /// clipboardText(), so custom backends still compile; override it with a cheap query.
    virtual bool hasClipboardText() { return !clipboardText().empty(); }
    /// Shows this pointer cursor: the cursor() of the widget that owns the cursor (see
    /// Widget::cursor), or a drag session's.
    virtual void setCursor(Cursor) = 0;
    /// Starts, changes or stops text input (the on-screen keyboard on phones) for a window:
    /// `options` set starts it with those hints (or changes the hints while it runs), nullopt
    /// stops it. Window calls it when focus moves between a widget that accepts text input and
    /// one that does not (see Widget::acceptsTextInput), when focus moves between text-input
    /// widgets whose Widget::textInputOptions differ, and again with the same options when a
    /// pointer Down lands on the focused text-input widget (the user may have closed the keyboard
    /// meanwhile): a repeated start must show the keyboard again if it is hidden, and a start with
    /// other options while text input runs must apply them (re-create the keyboard). An unknown
    /// window id must be ignored. A throw propagates out of the focus change, except on the
    /// destruction path (a focused widget being destroyed or its window going away), where Window
    /// swallows it. The default does nothing, so custom backends still compile.
    virtual void setTextInput(WindowId, const std::optional<TextInputOptions>& /*options*/) {}
    /// Where text input happens in the window (the caret rectangle), so the input method can
    /// place its candidate list and the phone can keep the field above the on-screen keyboard.
    /// `area.rect` is the focused field's content box, window-relative in platform logical
    /// units; `area.cursorX` is the caret's x relative to area.rect.x, in the same units. Window
    /// calls it after layout while text input is active, when text input has just started and
    /// whenever the rect or the caret moved by more than 0.5 logical units. An unknown window id
    /// must be ignored. A throw propagates out of Context::update. The default does nothing.
    virtual void setTextInputArea(WindowId, const TextInputArea& /*area*/) {}
    /// Drops the input method's composition in progress on a window (the user moved focus away
    /// or pressed elsewhere in the field), so the platform sends no more of it. TextField calls it
    /// when it abandons a non-empty preedit; a throw is swallowed. An unknown window id must be
    /// ignored. The default does nothing.
    virtual void clearComposition(WindowId) {}
    /// Optional window positions, which let a drag cross between windows of one Context
    /// (drag_drop.hpp). They share ONE global desktop space for every window: the platform's own
    /// global window coordinates (SDL: what SDL_GetWindowPosition returns, which are pixels on
    /// Windows and points on macOS), never per-window scaled units, so windows on displays of
    /// different scales line up. windowOrigin: the window's content top-left in that space.
    /// windowScale: that space's units per platform logical unit of the window (SDL: 1 / the
    /// window's logical factor), so a window-local point p in platform logical units (the units
    /// its pointer events carry) lies at origin + p * scale, and a desktop point d lies at
    /// (d - origin) / scale in it. windowAt: the window under a desktop point (the one the user
    /// sees on top: the topmost by the platform's stacking order where windows overlap; never a
    /// WindowKind::Preview window). windowOrigin and windowAt return nullopt for an unknown id or
    /// when the platform cannot tell; drags then stay in their window. A throw is treated as
    /// nullopt, and so is a windowScale that is not finite and positive. The defaults return
    /// nullopt, 1 and nullopt.
    ///@{
    virtual std::optional<Vec2> windowOrigin(WindowId) { return std::nullopt; }
    virtual float windowScale(WindowId) { return 1.0f; }
    virtual std::optional<WindowId> windowAt(Vec2 /*desktop*/) { return std::nullopt; }
    ///@}

    /// Optional capabilities (PlatformCapabilities). Every one has a default, so custom and
    /// embedded backends need not implement them. Callers treat a throwing call as
    /// unsupported (false or nullopt) and never propagate it out of a drag or the dock. Unknown
    /// window ids must be ignored (false, nothing done).
    virtual PlatformCapabilities capabilities() const { return {}; }
    /// Moves the window's content top-left to a point of the global desktop space (see
    /// windowOrigin). True when the platform moved it. The default returns false.
    virtual bool moveWindow(WindowId, Vec2 /*desktopTopLeft*/) { return false; }
    /// Puts the window above the others (without necessarily focusing it). The default does
    /// nothing.
    virtual void raiseWindow(WindowId) {}
    /// The pointer's position in the global desktop space, wherever it is. The default returns
    /// nullopt.
    virtual std::optional<Vec2> globalPointerPos() { return std::nullopt; }
    /// Keeps (on) or stops (off) reporting the pointer to the window while it is outside it. True
    /// when the platform did so. The default returns false.
    virtual bool setPointerCapture(WindowId, bool /*on*/) { return false; }
    /// Each display's usable bounds (without task bars and menu bars) in the global desktop
    /// space. The default returns none.
    virtual std::vector<Rect> displays() { return {}; }
    /// The platform's gesture defaults (long press, slop, double tap, overscroll). Context::setPlatform
    /// copies them into Context::gestureSettings unless code has set its own. The default answers
    /// nothing, so custom backends keep the Context's settings.
    virtual std::optional<GestureSettings> gestureDefaults() const { return std::nullopt; }
    /// The platform's text size defaults. Context::setPlatform copies them into
    /// Context::textScaleSettings unless code has set its own. The default answers nothing.
    virtual std::optional<TextScaleSettings> textScaleDefaults() const { return std::nullopt; }
    /// Asks for a window state (Window::maximize, minimize, restore: Normal). Normal brings a
    /// minimised or maximised window back; it does not leave fullscreen (setWindowFullscreen).
    /// The call only asks: what the window became is reported to Window::applyState, at once or
    /// later. A window not shown yet takes the state when it is shown. Every request is passed
    /// on, also one the window seems to satisfy already (an earlier one may still be on its way),
    /// and the last one wins. False when refused. The default returns false.
    virtual bool setWindowState(WindowId, WindowState) { return false; }
    /// Enters or leaves fullscreen at the desktop's size (Window::setFullscreen); leaving returns
    /// to the state before it, so a maximised window is maximised again. Otherwise as
    /// setWindowState. The default returns false.
    virtual bool setWindowFullscreen(WindowId, bool /*on*/) { return false; }
    /// Sets the window's size limits (Window::setMinSize, setMaxSize, setResizable), replacing the
    /// earlier ones. `limits` is clean: no negative or non-finite value, and a maximum is never
    /// below the minimum. They are platform logical units, so the platform converts them again
    /// when the window's scale changes, and it resizes a window whose size breaks them. The
    /// default does nothing.
    virtual void setWindowLimits(WindowId, const WindowLimits& /*limits*/) {}
    /// Resizes the OS window without moving it (Window::setWindowSize), also one the user cannot
    /// resize. The new size reaches the Window as every size change does (Window::resize). True
    /// when the platform took the request. The default returns false.
    virtual bool setWindowSize(WindowId, Size /*logical*/) { return false; }
    /// Rumbles a connected pad (Context::rumble): low and high are the low- and high-frequency
    /// motors' strengths in [0, 1], ms how long; 0 strengths stop it. Returns whether the pad
    /// rumbles (false for an unknown id or a pad without rumble). The default returns false.
    virtual bool rumbleGamepad(int /*id*/, float /*low*/, float /*high*/, std::uint32_t /*ms*/) { return false; }
    /// Tells a connected pad its player number (Context::setGamepadPlayer), for its player
    /// lights; -1 clears it. The default does nothing.
    virtual void setGamepadPlayer(int /*id*/, int /*player*/) {}
    /// The key printed, under the user's layout, at a place (KeyEvent::position), for showing a key
    /// bound by its place: asked for W it answers Z on a French keyboard. The default returns
    /// position. UI thread only.
    virtual Key keyAt(Key position) { return position; }
    /// The text printed, under the user's layout, on the key at a place, in upper case as keyboards
    /// show it: asked for Semicolon it answers an O with two dots on a German keyboard, a letter
    /// without a Key, which keyAt cannot name. Empty for a key with a name in place of a character
    /// (Enter, Space, the keypad), and when the platform does not know. The default returns empty. UI
    /// thread only.
    virtual std::string keyLabel(Key /*position*/) { return {}; }
};

/// @}

}  // namespace wb
