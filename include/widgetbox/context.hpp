#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

class Context;

class Window {
public:
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    WindowId id() const { return id_; }
    Widget& root() { return *rootPtr_; }
    Size size() const { return size_; }  // logical
    void resize(Size logical);
    float dpiScale() const { return dpi_; }
    void setDpiScale(float s);
    Context& context() { return *ctx_; }
    // The window's focused widget, or null. Focus is per window.
    Widget* focusedWidget() const { return focused_; }
    // When true, paintWindow fills the window with the theme background (default false).
    void setClearBackground(bool b) { clearBackground_ = b; }
    bool clearBackground() const { return clearBackground_; }

private:
    friend class Context;
    friend class Widget;
    Window(Context& ctx, WindowId id, const WindowDesc& desc);

    void teardown() noexcept;

    // Input routing (input.cpp). Runs inside a DispatchGuard, so widgets stay alive throughout.
    struct PointerCapture {
        std::uint64_t pointerId;
        Widget* widget;  // null: dropped; this pointer's events are ignored until its next Down
        std::uint32_t buttons;  // bit set of the buttons held down; the capture ends when it empties
        bool primary;           // button 0 was part of the press: the release may be a click
        bool primaryInside = false;  // button 0 was released inside the capturer
    };
    void routeEvent(const Event& e);
    void routePointer(const PointerEvent& e);
    Widget* hitTest(Vec2 p) const;
    static Widget* hitTest(Widget& w, Vec2 p);
    // Offers e to target, then to each ancestor until one returns true.
    // Returns whether one handled it.
    static bool dispatch(Widget* target, const Event& e);
    std::vector<PointerCapture>::iterator findCapture(std::uint64_t pointerId);
    void setHover(Widget* w, std::uint64_t pointerId);
    void refreshPressed(Widget& w);
    // The single place that forgets per-window pointer state for w's subtree, called when w is
    // hidden, disabled or destroyed.
    // `silent` (destruction safety net) clears focus without emitting blurred.
    void onSubtreeUnavailable(Widget& w, bool silent = false);

    // Focus and navigation (focus.cpp).
    void routeKeyboard(const Event& e);
    void setFocus(Widget* w);  // w is null or focusable, visible and enabled
    void navigateTab(bool backwards);
    void navigateSpatial(Vec2 direction);
    void collectFocusable(Widget& w, std::vector<Widget*>& out) const;

    Context* ctx_;
    WindowId id_;
    Size size_;
    float dpi_;
    bool layoutDirty_ = true;
    bool clearBackground_ = false;
    DrawList drawList_;
    Widget* rootPtr_;  // stays valid while destroyed handlers run during teardown
    std::unique_ptr<Widget> root_;
    // One hovered widget per window, set by mouse/pen moves and by touch while down.
    Widget* hover_ = nullptr;
    std::uint64_t hoverPointer_ = 0;
    std::vector<PointerCapture> captures_;
    Widget* focused_ = nullptr;
    bool focusAnnounced_ = false;  // focused_'s `focused` signal has been emitted
};

class Context {
public:
    Context();
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    Window& createWindow(WindowDesc desc);
    // Deferred while dispatching.
    void destroyWindow(Window& w);
    std::span<Window* const> windows() const { return windowPtrs_; }

    // Thread-safe. Jobs run on the next update(), never during the drain that queued them.
    void post(std::function<void()> job);
    // A re-entrant update() (called from a job) does nothing. If a job throws, the exception
    // propagates and the jobs not yet run go back to the front of the queue.
    void update(double dtSeconds);

    // Not thread-safe (use post() from other threads). Events are routed in queue order at the
    // start of the next update(), before posted jobs; events queued while routing wait for the
    // update after. Events for an unknown or destroyed window are dropped.
    void queueEvent(WindowId window, Event e);

    // Default themes::dark(). A null theme restores the default. Re-resolves every widget
    // without animating and invalidates layout and paint.
    void setTheme(std::shared_ptr<const Theme> t);
    const Theme& theme() const { return *theme_; }

    // Defaults to MonoTestFont. A null provider restores the default.
    void setFontProvider(std::unique_ptr<FontProvider> f);
    FontProvider& fonts() { return *fonts_; }

    // Paints the tree depth-first into the window's own DrawList (cleared first). The reference
    // stays valid until the next paintWindow of that window or its destruction. Does not lay out.
    const DrawList& paintWindow(Window& w);

    bool needsRedraw() const { return needsRedraw_; }
    void setUserScale(float s);
    float userScale() const { return userScale_; }

    bool dispatching() const { return dispatchDepth_ > 0; }

    // RAII dispatch scope. Deferred removals run when the outermost scope ends.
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

    void layoutWindows();
    void updateStyles(float dt);
    void requestRedraw() { needsRedraw_ = true; }
    void deferRemove(Widget& w);
    void forget(Widget& w);  // widget is being destroyed
    void flushDeferred();
    void destroyWindowNow(Window& w);
    void routeEvents();
    // True if w or an ancestor is waiting for a deferred removal.
    bool removalPending(const Widget& w) const;

    // Declared before windows_ so it outlives widget destructors.
    std::vector<Widget*> pendingWidgets_;
    std::vector<Window*> pendingWindows_;
    std::vector<std::unique_ptr<Window>> windows_;
    std::vector<Window*> windowPtrs_;
    std::mutex postMutex_;
    std::vector<std::function<void()>> postQueue_;
    std::vector<std::pair<WindowId, Event>> eventQueue_;
    int dispatchDepth_ = 0;
    bool flushing_ = false;
    bool draining_ = false;
    bool needsRedraw_ = false;
    std::shared_ptr<const Theme> theme_ = themes::dark();
    float userScale_ = 1.0f;
    std::unique_ptr<FontProvider> fonts_ = std::make_unique<MonoTestFont>();
    std::uint32_t nextId_ = 1;
};

}  // namespace wb
