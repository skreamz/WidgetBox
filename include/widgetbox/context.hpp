#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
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
    // When true, paintWindow fills the window with the theme background (default false).
    void setClearBackground(bool b) { clearBackground_ = b; }
    bool clearBackground() const { return clearBackground_; }

private:
    friend class Context;
    friend class Widget;
    Window(Context& ctx, WindowId id, const WindowDesc& desc);

    void teardown() noexcept;

    Context* ctx_;
    WindowId id_;
    Size size_;
    float dpi_;
    bool layoutDirty_ = true;
    bool clearBackground_ = false;
    DrawList drawList_;
    Widget* rootPtr_;  // stays valid while destroyed handlers run during teardown
    std::unique_ptr<Widget> root_;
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
    friend struct TestAccess;

    void layoutWindows();
    void updateStyles(float dt);
    void requestRedraw() { needsRedraw_ = true; }
    void deferRemove(Widget& w);
    void forget(Widget& w);  // widget is being destroyed
    void flushDeferred();
    void destroyWindowNow(Window& w);

    // Declared before windows_ so it outlives widget destructors.
    std::vector<Widget*> pendingWidgets_;
    std::vector<Window*> pendingWindows_;
    std::vector<std::unique_ptr<Window>> windows_;
    std::vector<Window*> windowPtrs_;
    std::mutex postMutex_;
    std::vector<std::function<void()>> postQueue_;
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
