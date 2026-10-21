#include "widgetbox/context.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace wb {

namespace {
bool validScale(float s) { return std::isfinite(s) && s > 0.f; }

class RootWidget final : public Widget {
public:
    std::string_view typeName() const override { return "Window"; }
    Role role() const override { return Role::Window; }
};
}  // namespace

Window::Window(Context& ctx, WindowId id, const WindowDesc& desc)
    : ctx_(&ctx), id_(id), size_(desc.size), dpi_(validScale(desc.dpiScale) ? desc.dpiScale : 1.0f), root_(std::make_unique<RootWidget>()) {
    rootPtr_ = root_.get();
    root_->setWindow(this);
    root_->arrange({0, 0, size_.w, size_.h});
}

Window::~Window() = default;

void Window::resize(Size logical) {
    size_ = logical;
    rootPtr_->arrange({0, 0, logical.w, logical.h});
    rootPtr_->invalidateLayout();
}

void Window::teardown() noexcept { Widget::teardown(std::move(root_)); }

void Window::setDpiScale(float s) {
    if (!validScale(s)) return;
    dpi_ = s;
    rootPtr_->invalidateLayout();
}

Context::Context() = default;

Context::~Context() {
    // Tear everything down while all members are alive; queued jobs are dropped unrun.
    while (!windows_.empty()) {
        DispatchGuard guard(*this);
        destroyWindowNow(*windows_.back());
    }
    pendingWidgets_.clear();
    pendingWindows_.clear();
    std::vector<std::function<void()>> dropped;
    {
        std::lock_guard lock(postMutex_);
        dropped.swap(postQueue_);
    }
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
    if (std::find(windowPtrs_.begin(), windowPtrs_.end(), &w) == windowPtrs_.end()) return;
    if (dispatching()) {
        if (std::find(pendingWindows_.begin(), pendingWindows_.end(), &w) == pendingWindows_.end())
            pendingWindows_.push_back(&w);
        return;
    }
    destroyWindowNow(w);
}

void Context::destroyWindowNow(Window& w) {
    auto it = std::find_if(windows_.begin(), windows_.end(),
                           [&](const auto& u) { return u.get() == &w; });
    if (it == windows_.end()) return;
    auto owned = std::move(*it);
    windows_.erase(it);
    std::erase(windowPtrs_, &w);
    std::erase(pendingWindows_, &w);
    requestRedraw();
    DispatchGuard guard(*this);
    owned->teardown();
    owned.reset();
}

void Context::post(std::function<void()> job) {
    if (!job) return;
    std::lock_guard lock(postMutex_);
    postQueue_.push_back(std::move(job));
}

void Context::update(double /*dtSeconds*/) {
    DispatchGuard guard(*this);
    if (draining_) return;
    struct Reset { bool& f; ~Reset() { f = false; } } reset{draining_};
    draining_ = true;
    std::vector<std::function<void()>> jobs;
    {
        std::lock_guard lock(postMutex_);
        jobs.swap(postQueue_);
    }
    std::size_t i = 0;
    try {
        for (; i < jobs.size(); ++i) jobs[i]();
    } catch (...) {
        std::lock_guard lock(postMutex_);
        postQueue_.insert(postQueue_.begin(), std::make_move_iterator(jobs.begin() + static_cast<std::ptrdiff_t>(i) + 1),
                          std::make_move_iterator(jobs.end()));
        throw;
    }
}

void Context::setUserScale(float s) {
    if (!validScale(s)) return;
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
    if (flushing_) return;
    struct Reset { bool& f; ~Reset() { f = false; } } reset{flushing_};
    flushing_ = true;
    // Destroyed callbacks may remove more widgets (immediately, as depth is 0) or
    // destroy windows, so loop until both lists are empty.
    while (!pendingWidgets_.empty() || !pendingWindows_.empty()) {
        if (!pendingWidgets_.empty()) {
            Widget* w = pendingWidgets_.front();
            pendingWidgets_.erase(pendingWidgets_.begin());
            if (!w->dying_) w->removeNow();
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
