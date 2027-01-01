#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/backend.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup game
/// @{

class Context;
class Window;
class WorldScreen;

/// How a WorldScreen creates its window: its size, texture density, background clear and title.
struct WorldScreenDesc {
    Size size{512, 320};      ///< logical units
    float pixelsPerUnit = 2;  ///< the window's dpiScale: texture pixels per logical unit
    bool clearBackground = true;
    std::string title{};
};

namespace detail {
class AccessTreeBuilder;
// A WorldScreen's content root: a Canvas filling the window's root (children are placed by
// anchors and offsets). While its screen has focus it takes the back inputs that bubble to it.
class WorldScreenRoot final : public Canvas {
public:
    explicit WorldScreenRoot(WorldScreen* screen) : screen_(screen) {}
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "WorldScreen"; }

private:
    friend class wb::WorldScreen;
    WorldScreen* screen_;  ///< null once the screen is gone (its window may outlive it, deferred)
};
}  // namespace detail

/// A window the host renders into a texture and draws on a surface in its 3D world: an in-game
/// terminal, a cockpit display, a menu on a wall. The library knows nothing of the world: the
/// host casts its ray, turns a hit into uv on the screen, and feeds it here.
///
/// The window is an ordinary (non-detached) window of the Context, `size` logical units with
/// dpiScale pixelsPerUnit, so its texture is pixelSize() pixels. It fills itself with the theme
/// background when clearBackground is set.
///
/// A renderer with setWorldScreen (sdl3::Renderer in owning mode, so wb::App, or a
/// vulkan::Presenter) keeps the screen's texture and draws it by itself; the scene asks for it with
/// worldTexture. Then needsRender() and markRendered() are not needed. Any other host draws the
/// screen itself.
///
/// Host order, each frame, for a host that draws the screen itself:
///   1. ctx.update(dt).
///   2. ctx.prepareFrame() (which paints every window), or ctx.paintWindow(screen.window()).
///   3. For each screen whose needsRender() is true: render its window into the screen's texture
///      (SDL3: Renderer::setTarget(window.id(), RenderTarget{texture, ...}); Vulkan:
///      renderToImage), then call markRendered().
///   4. ctx.render().
///
/// Ray input. `uv` is in the convention of Projection::viewport over the screen: (0, 0) the
/// top-left, (1, 1) the bottom-right. Each call queues a PointerEvent (Context::queueEvent) at
/// uv * window().size(), routed at the next update() with the keyboard modifiers held then, as the
/// Context knows them from the host's key and pointer events (a Ctrl+click is one here too):
/// - A move with a uv inside [0, 1] sends a Move and remembers the position, per pointer, for up
///   to 4 pointers at once (a fifth pointer's input is ignored until one is forgotten). A uv
///   outside [0, 1], or not finite, counts as a miss, except while a button is held: then a
///   finite uv is passed through as it is, so a drag can run off the screen's edge.
/// - A miss (nullopt) while a button of that pointer is down sends nothing: the press keeps its
///   capture and gets its release later. Otherwise a miss sends one Leave and forgets the
///   position (another miss sends nothing).
/// - A pointer's type is the one given by the move that started tracking it (a later move
///   without a held button may change it); pointerDown and pointerUp take none.
/// - A button down with no known position is ignored. A button up goes, at the last position,
///   whenever its down was sent, whether or not the ray still hits.
/// - cancelPointers() sends a Cancel for every held button and a Leave for every pointer with a
///   position, then forgets them all (the ray source went away).
/// - scroll() goes at the mouse's (pointer id 0) last position, and is ignored without one.
/// Pointer input allocates nothing.
///
/// Focus. enterFocus() redirects the Context's keyboard, text and gamepad input here
/// (Context::redirectInput), shows the focus ring and focuses the content (Widget::enterFocus,
/// so a remembering focus group returns to its last widget). The previous holder of the
/// redirect (another screen) leaves. While focused, a back input that bubbles to the content
/// root (gamepad B down, Escape without modifiers, Key::Back, none a repeat) is consumed: an
/// open popup inside takes it first (it closes); otherwise backRequested fires, then, with
/// setBackLeaves(true) (the default), the screen leaves focus. Without focus back is not taken.
/// `left` fires on every leave: leaveFocus(), a back leave, another redirect taking over
/// (another screen's enterFocus(), or redirectInput by the host), and the window being
/// destroyed. A back input reaches the screen also when nothing in it is focused (a screen of
/// labels only). A held direction stays with the window its input is addressed to: once the
/// screen leaves, its repeats go there. Leaving clears the window's focus; the focus groups'
/// memory keeps the last widget for the next entry. Destroying the WorldScreen clears the
/// redirect first: the screen's `left` does not fire, but Context::inputRedirectChanged(nullptr)
/// does; an exception from one of its slots is stored and rethrown by the next update(), never
/// out of the destructor. A slot that throws while enterFocus() or leaveFocus() redirects
/// does so after the screen's state is consistent (enterFocus: held, focus ring on, content
/// focused; leaveFocus: window focus cleared, `left` fired), and then the exception propagates
/// (inside a dispatch, the next update() rethrows it). The redirect is unconditional:
/// a modal opened in the main window while a screen has focus gets no keys or pad input until
/// leaveFocus(), so leave focus before opening one.
///
/// Scale. The window is a surface in the world, not a display: its safeRect() and
/// contentRect() are the whole window, whatever its safe insets and the scale preset's
/// overscan and safeMargin (respectSafeArea() is false). The Context's userScale and the
/// preset's minTargetSize still apply (they are the player's accessibility settings): the
/// content lays out in size / userScale, and pixelSize() stays size * pixelsPerUnit, so a
/// larger userScale draws bigger content into the same texture.
///
/// Change detection: needsRender() is true while Window::contentHash() differs from its value
/// at the last markRendered(), before the first, and after invalidateRender(). Texture pixels
/// are not in the hash: an external image's new content, or a texture updated in place by
/// Context::updateTexture (same id and uv), leaves it unchanged, so call invalidateRender()
/// when one the screen draws changes. A time-driven effect (a shader, a deform, a moving shine,
/// a blinking caret) changes it on every frame it is drawn.
///
/// Lifetime: the screen owns its window, destroyed with it (Context::destroyWindow, deferred
/// while dispatching, so a handler inside the screen may destroy it). Destroy the screen before
/// its Context. If the window goes first (Context::destroyWindow, ~Context), the screen's calls
/// become no-ops; window() and content() must not be used then.
class WorldScreen {
public:
    /// Creates the screen's window in `ctx` (see WorldScreenDesc).
    explicit WorldScreen(Context& ctx, WorldScreenDesc d = {});
    ~WorldScreen();
    WorldScreen(const WorldScreen&) = delete;
    WorldScreen& operator=(const WorldScreen&) = delete;
    WorldScreen(WorldScreen&&) = delete;
    WorldScreen& operator=(WorldScreen&&) = delete;

    Window& window() { return *window_; }
    /// Add the screen's widgets here.
    Widget& content() { return *root_; }
    /// The texture size to render into: round(window().size() * window().dpiScale()) per axis,
    /// computed on each call, so it follows window().resize() and setDpiScale(). userScale does
    /// not change it. {0, 0} once the window is gone.
    Size pixelSize() const;

    void pointerMove(std::optional<Vec2> uv, std::uint64_t pointerId = 0, PointerType type = PointerType::Mouse);
    /// Presses and releases `button` (0 primary) of the pointer `pointerId` at its last position
    /// (see the class description).
    ///@{
    void pointerDown(int button = 0, std::uint64_t pointerId = 0);
    void pointerUp(int button = 0, std::uint64_t pointerId = 0);
    ///@}
    void scroll(Vec2 delta);
    void cancelPointers();

    void enterFocus();
    void leaveFocus();
    bool hasFocus() const;
    /// Whether a back input leaves focus after backRequested (default true; see Focus in the
    /// class description).
    ///@{
    WorldScreen& setBackLeaves(bool on) {
        backLeaves_ = on;
        return *this;
    }
    bool backLeaves() const { return backLeaves_; }
    ///@}
    Signal<> backRequested;
    Signal<> left;

    /// Accessibility (accessibility.hpp). A world screen has no root of its own in the
    /// accessibility tree: its window's tree hangs under an OS window's root, as a Group named by
    /// the window title, before that window's own content (it is drawn under the window's UI).
    /// - With a projection, under the root of `host` (an OS window: not a world screen, not a
    ///   Preview). `project` maps a rect in this screen's UI units (its window's layout units:
    ///   the units its widgets' rects are in, uv * window().layoutSize()) to a rect in the host
    ///   window's units, with the same projection the host uses to aim pointerMove's uv. Each
    ///   node's rect is projected when the tree is built. nullopt means "off screen": the node
    ///   stays, navigable, with an empty rect. project runs on the host thread while the tree is
    ///   built, inside a dispatch scope. It must not throw (an exception is caught, the node gets
    ///   an empty rect, and the error is rethrown by the next update()), must not create or
    ///   destroy windows or this screen, and must change no widget.
    /// - Without one (an empty function), or when `host` is not an OS window of the Context,
    ///   under the first OS window of Context::windows(), with empty rects: navigable by swipe,
    ///   not by touch.
    /// - With no OS window at all, the screen's window keeps a root of its own.
    /// The rects are projected again whenever the tree is built: when anything repaints, or after
    /// content().notifyAccessibilityChanged() (call it when only the camera moved).
    void setAccessibilityProjection(WindowId host, std::function<std::optional<Rect>(Rect uiRect)> project);

    bool needsRender() const;
    void markRendered();
    /// Makes needsRender() true until the next markRendered(), and has a renderer that draws the
    /// screen itself (setWorldScreen) draw it in the next frame: for a change the hash cannot see
    /// (a texture it draws updated in place, an external image's new frame). It asks for no frame
    /// (Context::requestRedraw does).
    void invalidateRender();

private:
    /// @cond WB_INTERNAL
    friend class detail::WorldScreenRoot;
    friend class detail::AccessTreeBuilder;  // reads the projection
    friend class Context;                    // frameHash
    /// @endcond
    static constexpr int kMaxPointers = 4;
    struct Ray {
        bool used = false;
        bool hasPos = false;
        std::uint64_t id = 0;
        PointerType type = PointerType::Mouse;
        Vec2 pos{};               ///< platform logical units
        std::uint32_t buttons = 0;  ///< the buttons whose Down was sent
    };
    Ray* findRay(std::uint64_t id);
    Ray* claimRay(std::uint64_t id);
    void send(PointerAction a, const Ray& r, int button);
    /// FrameOutput::contentHash: the window's contentHash mixed with invalidations_, never 0.
    std::uint64_t frameHash() const;
    /// A leave: the window's focus clears, then `left` fires (when the screen had focus).
    void noteLeft();

    Context* ctx_;
    Window* window_;
    detail::WorldScreenRoot* root_;
    WindowId id_{};
    std::array<Ray, kMaxPointers> rays_{};
    bool backLeaves_ = true;
    bool focusHeld_ = false;  ///< this screen held the redirect (for `left`)
    bool rendered_ = false;
    std::uint64_t renderedHash_ = 0;
    std::uint64_t invalidations_ = 0;  ///< invalidateRender() calls
    ScopedConnection redirectWatch_;
    ScopedConnection rootWatch_;
    ScopedConnection windowWatch_;
    std::shared_ptr<bool> alive_;  ///< expires with the screen: calls that run user code check it
    WindowId accessHost_{};        ///< setAccessibilityProjection
    std::function<std::optional<Rect>(Rect)> accessProject_;
};

/// @}

}  // namespace wb
