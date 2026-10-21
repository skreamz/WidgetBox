#include "widgetbox/context.hpp"

#include <algorithm>

namespace wb {

namespace {
class RootWidget final : public Widget {
public:
    std::string_view typeName() const override { return "Window"; }
    Role role() const override { return Role::Window; }
};
}  // namespace

Window::Window(Context& ctx, WindowId id, const WindowDesc& desc)
    : ctx_(&ctx), id_(id), size_(desc.size), dpi_(desc.dpiScale), root_(std::make_unique<RootWidget>()) {
    root_->setWindow(this);
    root_->arrange({0, 0, size_.w, size_.h});
}

Window::~Window() = default;

void Window::resize(Size logical) {
    size_ = logical;
    root_->arrange({0, 0, logical.w, logical.h});
    root_->invalidateLayout();
}

void Window::setDpiScale(float s) {
    dpi_ = s;
    root_->invalidateLayout();
}

Context::Context() = default;

Context::~Context() {
    // Widgets consult the context while being destroyed; windows_ is destroyed
    // before the pending lists and mutex because it is declared after them.
}

Window& Context::createWindow(WindowDesc desc) {
    auto id = static_cast<WindowId>(nextId_++);
    windows_.push_back(std::unique_ptr<Window>(new Window(*this, id, desc)));
    Window* w = windows_.back().get();
    windowPtrs_.push_back(w);
    requestRedraw();
    return *w;
}

void Context::destroyWindow(Window& w) {
    if (dispatching()) {
        if (std::find(pendingWindows_.begin(), pendingWindows_.end(), &w) == pendingWindows_.end())
            pendingWindows_.push_back(&w);
        return;
    }
    destroyWindowNow(w);
}

void Context::destroyWindowNow(Window& w) {
    std::erase(windowPtrs_, &w);
    std::erase_if(windows_, [&](const auto& u) { return u.get() == &w; });
    requestRedraw();
}

void Context::post(std::function<void()> job) {
    if (!job) return;
    std::lock_guard lock(postMutex_);
    postQueue_.push_back(std::move(job));
}

void Context::update(double /*dtSeconds*/) {
    DispatchGuard guard(*this);
    std::vector<std::function<void()>> jobs;
    {
        std::lock_guard lock(postMutex_);
        jobs.swap(postQueue_);
    }
    for (auto& j : jobs) j();
}

void Context::setUserScale(float s) {
    userScale_ = s;
    requestRedraw();
}

void Context::deferRemove(Widget& w) {
    if (std::find(pendingWidgets_.begin(), pendingWidgets_.end(), &w) == pendingWidgets_.end())
        pendingWidgets_.push_back(&w);
}

// Called from ~Widget so the pending list never holds a dangling pointer.
void Context::forget(Widget& w) { std::erase(pendingWidgets_, &w); }

void Context::flushDeferred() {
    // Destroyed callbacks may remove more widgets (immediately, as depth is 0) or
    // destroy windows, so loop until both lists are empty.
    while (!pendingWidgets_.empty() || !pendingWindows_.empty()) {
        if (!pendingWidgets_.empty()) {
            Widget* w = pendingWidgets_.front();
            pendingWidgets_.erase(pendingWidgets_.begin());
            w->removeNow();
        } else {
            Window* w = pendingWindows_.front();
            pendingWindows_.erase(pendingWindows_.begin());
            destroyWindowNow(*w);
        }
    }
}

Context::DispatchGuard::~DispatchGuard() {
    if (--ctx_.dispatchDepth_ == 0) ctx_.flushDeferred();
}

}  // namespace wb
