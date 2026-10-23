// The per-window overlay layer and Popup: placement, the popup stack and closing.
#include "widgetbox/popup.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

#include "layout_detail.hpp"
#include "overlay.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace detail {

class Overlay final : public Widget {
public:
    Overlay() { setHitTestVisible(false); }
    std::string_view typeName() const override { return "Overlay"; }
    // Runs no user code (beyond measure/arrange overrides): popups that must close are marked.
    void arrange(Rect r) override {
        Widget::arrange(r);
        for (auto& c : children()) {
            if (!c->visible()) continue;
            auto* p = dynamic_cast<Popup*>(c.get());
            if (p && (p->open_ || p->anchor_)) p->place(bounds());
            else arrangeCanvasChild(*c, bounds());
        }
    }
};

std::unique_ptr<Widget> makeOverlay() { return std::make_unique<Overlay>(); }

}  // namespace detail

namespace {
float cleanGap(float g) { return std::isfinite(g) && g > 0.f ? g : 0.f; }
}  // namespace

Popup::Popup() { setVisible(false); }

Popup& Popup::setGap(float g) {
    gap_ = cleanGap(g);
    invalidateLayout();
    return *this;
}

Popup& Popup::setAlign(Align a) {
    align_ = a;
    invalidateLayout();
    return *this;
}

Popup& Popup::setMatchAnchorWidth(bool m) {
    matchAnchorWidth_ = m;
    invalidateLayout();
    return *this;
}

Popup& Popup::open(Widget& anchor, Placement p) {
    Window* win = window();
    // During teardown (destroyed handlers) the popup stays closed, and nothing here may throw.
    if (win && (win->refusesPopup(anchor) || win->refusesPopup(*this))) return *this;
    if (anchor.window() != win) throw std::logic_error("wb::Popup: the anchor must be in the popup's window");
    if (!win || parent() != &win->overlay())
        throw std::logic_error("wb::Popup: the popup must be a child of its window's overlay");
    if (Window::themeChainReaches(anchor, *this))
        throw std::logic_error("wb::Popup: the anchor must not be inside the popup");

    Context::DispatchGuard guard(*context());
    if (anchor_ != &anchor) {
        anchor_ = &anchor;
        anchorGone_ = anchor.destroyed.connect([this, gone = &anchor] {
            close();
            // A `closed` handler may have re-opened against another anchor: keep that one.
            if (anchor_ == gone) {
                anchor_ = nullptr;
                anchorGone_.disconnect();
            }
        });
    }
    placement_ = p;
    open_ = true;
    win->raisePopup(*this);
    setVisible(true);
    invalidateLayout();  // also when it was already visible: the anchor or placement changed
    return *this;
}

void Popup::close() {
    if (!isOpen()) return;
    Window* win = window();
    // The handlers below may remove this popup or its anchor: keep both alive until we return.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    bool focusInside = false;
    for (const Widget* f = win ? win->focusedWidget() : nullptr; f && !focusInside; f = f->parent())
        focusInside = f == this;
    open_ = false;
    setVisible(false);  // purges the popup stack and clears focus inside (blurred fires)
    if (open_) return;  // a blurred handler re-opened it: it never closed
    closed.emit();
    if (focusInside && anchor_ && !open_) anchor_->focus();
}

void Popup::place(Rect area) {
    if (open_ && (!anchor_ || anchor_->visibleBounds().empty())) {
        if (Window* win = window()) win->markAutoClose(*this);
        return;
    }
    if (!anchor_) return;
    const Rect a = anchor_->bounds();
    std::optional<float> fixedWidth;
    if (matchAnchorWidth_) fixedWidth = a.w;
    Size size = detail::preferredSize(*this, {area.w, area.h}, fixedWidth);

    // Main axis: the direction the popup opens in. Cross axis: along the anchor's edge.
    const bool vertical = placement_ == Placement::Below || placement_ == Placement::Above;
    bool forward = placement_ == Placement::Below || placement_ == Placement::Right;
    const float aMain = vertical ? a.y : a.x, aMainLen = vertical ? a.h : a.w;
    const float aCross = vertical ? a.x : a.y, aCrossLen = vertical ? a.w : a.h;
    const float areaMain = vertical ? area.y : area.x, areaMainLen = vertical ? area.h : area.w;
    const float areaCross = vertical ? area.x : area.y, areaCrossLen = vertical ? area.w : area.h;
    float mainLen = vertical ? size.h : size.w, crossLen = vertical ? size.w : size.h;

    const float after = areaMain + areaMainLen - (aMain + aMainLen + gap_);
    const float before = aMain - gap_ - areaMain;
    float room = forward ? after : before;
    const float other = forward ? before : after;
    if (mainLen > room && other > room) {
        forward = !forward;
        room = other;
    }
    mainLen = std::min(mainLen, std::max(room, 0.f));
    float mainPos = forward ? aMain + aMainLen + gap_ : aMain - gap_ - mainLen;
    mainPos = std::clamp(mainPos, areaMain, std::max(areaMain, areaMain + areaMainLen - mainLen));

    crossLen = std::min(crossLen, areaCrossLen);
    float crossPos = aCross;
    if (align_ == Align::Center) crossPos = aCross + (aCrossLen - crossLen) * 0.5f;
    else if (align_ == Align::End) crossPos = aCross + aCrossLen - crossLen;
    crossPos = std::clamp(crossPos, areaCross, std::max(areaCross, areaCross + areaCrossLen - crossLen));

    arrange(vertical ? Rect{crossPos, mainPos, crossLen, mainLen} : Rect{mainPos, crossPos, mainLen, crossLen});
}

// Window's popup bookkeeping.

void Window::raisePopup(Popup& p) {
    auto& kids = overlayPtr_->children_;
    auto it = std::find_if(kids.begin(), kids.end(), [&](const auto& u) { return u.get() == &p; });
    if (it != kids.end()) std::rotate(it, it + 1, kids.end());
    std::erase(popups_, &p);
    popups_.push_back(&p);
    ctx_->requestRedraw();
}

void Window::markAutoClose(Popup& p) {
    if (std::find(autoClose_.begin(), autoClose_.end(), &p) == autoClose_.end()) autoClose_.push_back(&p);
}

Popup* Window::topDismissiblePopup() const {
    for (auto it = popups_.rbegin(); it != popups_.rend(); ++it)
        if ((*it)->dismissible() && (*it)->isOpen()) return *it;
    return nullptr;
}

Popup* Window::popupDismissedAt(Vec2 pos) const {
    for (auto it = popups_.rbegin(); it != popups_.rend(); ++it) {
        Popup* p = *it;
        if (!p->isOpen()) continue;
        const bool inside = p->visibleBounds().contains(pos);
        if (p->dismissible()) return inside ? nullptr : p;
        if (inside && p->hitTestVisible()) return nullptr;  // a press on a popup above it
    }
    return nullptr;
}

bool Window::refusesPopup(const Widget& w) const {
    if (tearingDown_) return true;
    for (const Widget* x = &w; x; x = x->parent_)
        if (x->dying_) return true;
    return false;
}

// Ignores scoped themes (theme() would stop at one), so a loop is refused even while a scoped
// theme would hide it.
bool Window::themeChainReaches(const Widget& from, const Widget& target) {
    for (const Widget* w = &from; w;) {
        if (w == &target) return true;
        const Widget* source = w->themeSource();
        w = source ? source : w->parent_;
    }
    return false;
}

}  // namespace wb
