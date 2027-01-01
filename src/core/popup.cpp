// The per-window overlay layer and Popup: placement, the popup stack and closing.
#include "widgetbox/popup.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "access_tree_builder.hpp"
#include "animation_detail.hpp"
#include "layout_detail.hpp"
#include "mirror.hpp"
#include "overlay.hpp"
#include "popup_focus.hpp"
#include "source_walk.hpp"
#include "tree_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace detail {

namespace {
// gcc 15 at -O3 reports a bogus -Wmaybe-uninitialized in RichText's copy (the variant's
// InlineImage string, on the copy's unwind path) wherever the tooltip code copies one.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
RichText copyRichText(const RichText& r) {
    return r;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
}  // namespace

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
            else arrangeCanvasChild(*c, bounds(), false);
        }
    }
};

std::unique_ptr<Widget> makeOverlay() { return std::make_unique<Overlay>(); }

// The window's tooltip: a non-dismissible popup, never hit-test visible (and input-excluded, so
// its children take no input either). A plain text it draws itself, wrapped at
// Window::kTooltipMaxWidth (or the room the overlay gives); a rich text shows in a wrapped Label
// child (tagged "tooltip-text", hidden from screen readers), and a content widget as a child,
// both laid out as a Panel at most kTooltipMaxWidth (plus the padding) wide. Its label is the
// text (a rich text's plain text).
class TooltipPopup final : public Popup {
public:
    TooltipPopup() {
        setDismissible(false);
        setHitTestVisible(false);
        setAlign(Align::Center);
    }
    // Plain text: no child shows.
    void setText(const std::string& t) {
        showRich(false);
        if (!childMode_ && t == text_) return;
        childMode_ = false;
        text_ = t;
        setLabel(t);
        invalidateLayout();
    }
    void setRich(const RichText& r) {
        if (!rich_) {
            rich_ = &add<Label>("");
            rich_->setTag("tooltip-text");
            rich_->setWrap(true);
            rich_->setAccessibilityHidden(true);
        }
        showRich(true);
        rich_->setRichText(copyRichText(r));
        enterChildMode(rich_->text());
    }
    // A content widget the window just attached (it retired the one before): `name` is the
    // tooltip's label.
    void setContent(const std::string& name) {
        showRich(false);
        enterChildMode(name);
    }
    std::string_view typeName() const override { return "Tooltip"; }
    Role role() const override { return Role::Tooltip; }
    // measure() keeps no state (its result may come from Widget::measureCached): arrange()
    // records the wrap width that paint uses, from the width it is given.
    Size measure(Size available) override {
        const Insets pad = style().padding;
        const float padW = pad.left + pad.right, padH = pad.top + pad.bottom;
        if (childMode_) {
            const float maxW = Window::kTooltipMaxWidth + padW;
            Size s = Panel::measure({std::min(available.w, maxW), available.h});
            s.w = std::min(s.w, maxW);
            return s;
        }
        const Size t = detail::measureText(*this, text_, multiLineOptions(style(), options(wrapWidthFor(available.w))));
        return {t.w + padW, t.h + padH};
    }
    void arrange(Rect r) override {
        if (childMode_) {
            Panel::arrange(r);
            return;
        }
        Widget::arrange(r);
        wrapWidth_ = wrapWidthFor(r.w);
    }

protected:
    void stringsChanged() override {
        if (childMode_ && rich_ && rich_->visible()) setLabel(rich_->text());  // its prompts have names
    }
    void paintContent(Painter& p) override {
        if (childMode_) return;
        paintText(p, *this, text_, paddedBox(*this, style().padding), style().foreground,
                  multiLineOptions(style(), options(wrapWidth_)), Align::Start, bounds());
    }

private:
    void showRich(bool on) {
        if (rich_ && rich_->visible() != on) rich_->setVisible(on, Transition::Immediate);
    }
    void enterChildMode(const std::string& name) {
        childMode_ = true;
        text_.clear();
        setLabel(name);
        invalidateLayout();
    }
    // The text width for a border-box width w: at most kTooltipMaxWidth.
    float wrapWidthFor(float w) const {
        const Insets pad = style().padding;
        float wrap = Window::kTooltipMaxWidth;
        if (std::isfinite(w)) wrap = std::clamp(w - pad.left - pad.right, 0.f, wrap);
        return wrap;
    }
    static TextOptions options(float wrapWidth) {
        TextOptions o;
        o.maxWidth = wrapWidth;
        o.wrap = true;
        return o;
    }
    std::string text_;
    // The rich text's Label (created on first use, hidden while another kind shows).
    Label* rich_ = nullptr;
    // Whether a child (the rich Label or a content widget) shows, laid out as a Panel.
    bool childMode_ = false;
    // The width arrange() was given, less the padding, so painting breaks the lines as the
    // measure at that width did.
    float wrapWidth_ = Window::kTooltipMaxWidth;
};

}  // namespace detail

namespace {
float cleanGap(float g) { return std::isfinite(g) && g > 0.f ? g : 0.f; }
}  // namespace

Popup::Popup() { setVisible(false, Transition::Immediate); }

void Popup::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (isOpen() && dismissible_) out.actions.add(AccessAction::Dismiss);
    // Unnamed: the anchor's name (a Dropdown's list is named as the Dropdown), without
    // allocating once warm.
    if (out.name.empty() && anchor_ && anchor_ != this) detail::AccessTreeBuilder::nameInto(*anchor_, out.name);
}

// Dismiss is Escape's dismissal of this popup: dismissByKey() (close() by default; a subclass
// such as ColorButton's popup cancels its session there). Like Escape it does not depend on
// enabled(): a disabled open popup still closes.
bool Popup::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Dismiss) return Widget::performAccessibilityAction(action, args);
    if (!isOpen() || !dismissible_) return false;
    dismissByKey();
    return true;
}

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

Popup& Popup::open(Widget& anchor, Placement p) { return openWith(anchor, p, std::nullopt, std::nullopt); }

Popup& Popup::openAt(Widget& anchor, Vec2 windowPoint) {
    return openWith(anchor, placement_, windowPoint, std::nullopt);
}

namespace {
// Non-finite coordinates mean 0, and so do negative or non-finite sizes.
Rect saneRect(Rect r) {
    auto fin = [](float v) { return std::isfinite(v) ? v : 0.f; };
    return {fin(r.x), fin(r.y), std::max(0.f, fin(r.w)), std::max(0.f, fin(r.h))};
}
}  // namespace

Popup& Popup::openNear(Widget& anchor, Rect windowRect, Placement p) {
    return openWith(anchor, p, std::nullopt, saneRect(windowRect));
}

Popup& Popup::moveNear(Rect windowRect) {
    const Rect r = saneRect(windowRect);
    if (!isOpen() || !nearRect_ || *nearRect_ == r) return *this;
    nearRect_ = r;
    invalidateLayout();
    return *this;
}

void Popup::movePoint(Vec2 windowPoint) {
    if (!isOpen() || !point_ || *point_ == windowPoint) return;
    point_ = windowPoint;
    invalidateLayout();
}

Popup& Popup::openWith(Widget& anchor, Placement p, std::optional<Vec2> point, std::optional<Rect> rect) {
    Window* win = window();
    // During teardown (destroyed handlers) the popup stays closed, and nothing here may throw.
    if (win && (win->refusesPopup(anchor) || win->refusesPopup(*this))) return *this;
    if (anchor.window() != win) throw std::logic_error("wb::Popup: the anchor must be in the popup's window");
    if (!win || parent() != &win->overlay())
        throw std::logic_error("wb::Popup: the popup must be a child of its window's overlay");
    if (Window::themeChainReaches(anchor, *this))
        throw std::logic_error("wb::Popup: the anchor must not be inside the popup");
    // Under a hidden overlay it could not show, yet it would sit on the stack as open.
    for (const Widget* x = parent(); x; x = x->parent())
        if (!x->visible()) return *this;

    Context::DispatchGuard guard(*context());
    const bool wasOpen = open_;
    const bool moved = wasOpen && anchor_ != &anchor;
    if (anchor_ != &anchor) {
        anchor_ = &anchor;
        win->popupAnchorChanged(*this);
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
    point_ = point;
    nearRect_ = rect;
    if (!wasOpen) {
        const Widget* f = win->focusedWidget();
        focusAtOpen_ = f ? f->serial() : 0;
    }
    open_ = true;
    // Opening again cancels an auto-close queued since the last layout (a hidden owner's).
    std::erase_if(win->autoClose_, [this](const Window::AutoClose& e) { return e.popup == this; });
    ++openGeneration_;
    win->raisePopup(*this);
    setVisible(true);
    invalidateLayout();  // also when it was already visible: the anchor or placement changed
    openChanged();
    if (moved) win->popupReanchored_.emit();
    // Last (user code; this stays alive under the guard). Opening an open popup again moves it.
    if (!wasOpen && dismissible_) context()->emitFeedback(UiFeedback::Open, this);
    return *this;
}

namespace {
// Whether p is q or owned by q (in turn).
bool ownedBy(const Popup* p, const Popup& q) {
    for (; p; p = p->owner())
        if (p == &q) return true;
    return false;
}
}  // namespace

void Popup::close() { closeChain(true); }

void Popup::closeChain(bool returnFocus) {
    if (!isOpen()) return;
    Window* win = window();
    // The handlers below may remove this popup or its anchor: keep both alive until we return.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    // Focus inside this popup or a popup of its chain below it returns to this one's target.
    bool focusInside = false;
    for (const Widget* f = win ? win->focusedWidget() : nullptr; f && !focusInside; f = f->parent())
        if (auto* fp = dynamic_cast<const Popup*>(f)) focusInside = ownedBy(fp, *this);
    // Every open popup this one owns, in turn (also through a closed or hidden owner between
    // them), deepest first; ties topmost first. They return no focus: only this one does.
    // Removals are deferred by the guard, so every entry stays alive.
    if (win) {
        std::vector<std::pair<int, Popup*>> owned;
        for (auto it = win->popups_.rbegin(); it != win->popups_.rend(); ++it) {
            int depth = 0;
            for (const Popup* o = (*it)->owner_; o; o = o->owner_) {
                ++depth;
                if (o == this) {
                    owned.emplace_back(depth, *it);
                    break;
                }
            }
        }
        std::stable_sort(owned.begin(), owned.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        const std::uint64_t before = openGeneration_;
        for (const auto& o : owned) o.second->closeChain(false);
        // A closed handler closed this popup already, or re-opened it (the re-open stands).
        if (!isOpen() || openGeneration_ != before) return;
    }
    open_ = false;
    const std::uint64_t generation = openGeneration_;
    // Purges the popup stack and clears focus inside (blurred fires). With its own on-disappear
    // (detail::overlayExit) the picture lingers as a ghost (no input, no hit tests, not on the
    // stack); every state above and below changes now.
    setVisible(false, detail::overlayExit(*this) ? Transition::Animated : Transition::Immediate);
    openChanged();
    // A blurred handler re-opened it: it never closed, or the handler's own close() (of that
    // re-opening) already emitted closed.
    if (open_ || openGeneration_ != generation) return;
    // Close for the popup close() was called on, not for those closing in its cascade (one
    // moment), and not for a non-dismissible one (a tooltip). A handler re-opening it keeps
    // the re-opening, as for blurred.
    if (returnFocus && dismissible_) {
        if (Context* c = context()) c->emitFeedback(UiFeedback::Close, this);
        if (open_ || openGeneration_ != generation) return;
    }
    closed.emit();
    if (returnFocus && focusInside && !open_)
        if (Widget* target = focusReturnTarget(); target && target->window()) {
            // A field that had the focus keeps its selection; another is focused as by any code.
            if (target->serial() == focusAtOpen_) target->window()->returnFocusTo(*target);
            else target->focus();
        }
}

Popup& Popup::setOwner(Popup* owner) {
    if (owner) {
        if (ownedBy(owner, *this))
            throw std::logic_error("wb::Popup: an owner must not be owned by this popup");
        if (owner->window() != window())
            throw std::logic_error("wb::Popup: the owner must be in the popup's window");
    }
    if (owner == owner_) return *this;
    owner_ = owner;
    ownerGone_.disconnect();
    if (owner) {
        ownerGone_ = owner->destroyed.connect([this] {
            close();
            owner_ = nullptr;
            ownerGone_.disconnect();
        });
    }
    return *this;
}

Popup& Popup::setPassThrough(Widget* w) {
    if (w == passThrough_) return *this;
    passThrough_ = w;
    passGone_.disconnect();
    if (w) {
        passGone_ = w->destroyed.connect([this] {
            passThrough_ = nullptr;
            passGone_.disconnect();
        });
    }
    return *this;
}

void Popup::place(Rect area) {
    // A cross-window moveTo closes the popups anchored in the moved subtree first.
    assert((!open_ || !anchor_ || anchor_->window() == window()) && "an open popup's anchor is in another window");
    if (open_ && (!anchor_ || Window::anchorOutOfView(*anchor_))) {
        if (Window* win = window()) win->markAutoClose(*this);
        return;
    }
    if (!anchor_) return;
    if (point_) {
        placeAtPoint(area);
        return;
    }
    // The anchor's drawn box (its bounds through its render transforms): popups are not its
    // children, so they are not transformed with it. The place is worked out left to right: for an
    // anchor laid out right to left everything is reflected in the overlay, and the result back.
    const bool turn = detail::rtl(*anchor_);
    const Rect a =
        detail::mirrorIf(turn, area, nearRect_ ? *nearRect_ : anchor_->mapRectToWindow(anchor_->bounds()));
    std::optional<float> fixedWidth;
    if (matchAnchorWidth_) fixedWidth = a.w;
    Size size = detail::preferredSize(*this, {area.w, area.h}, fixedWidth);

    // Main axis: the direction the popup opens in. Cross axis: along the anchor's edge.
    const bool vertical = placement_ == Placement::Below || placement_ == Placement::Above;
    bool forward = false;
    switch (placement_) {
    case Placement::Below:
    case Placement::End: forward = true; break;
    case Placement::Above:
    case Placement::Start: break;
    case Placement::Right: forward = !turn; break;
    case Placement::Left: forward = turn; break;
    }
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

    arrange(detail::mirrorIf(turn, area,
                             vertical ? Rect{crossPos, mainPos, crossLen, mainLen}
                                      : Rect{mainPos, crossPos, mainLen, crossLen}));
}

void Popup::placeAtPoint(Rect area) {
    const Size size = detail::preferredSize(*this, {area.w, area.h}, std::nullopt);
    // One axis: start at p, or end at p when that does not fit and the other side has more room,
    // then clamp into [lo, lo + len].
    auto axis = [](float p, float extent, float lo, float len) {
        extent = std::min(extent, len);
        float pos = p;
        const float after = lo + len - p, before = p - lo;
        if (extent > after && before > after) pos = p - extent;
        pos = std::clamp(pos, lo, std::max(lo, lo + len - extent));
        return std::pair{pos, extent};
    };
    // Left to right, as in place().
    const bool turn = detail::rtl(*anchor_);
    const auto [x, w] = axis(detail::mirrorIf(turn, area, {point_->x, 0, 0, 0}).x, size.w, area.x, area.w);
    const auto [y, h] = axis(point_->y, size.h, area.y, area.h);
    arrange(detail::mirrorIf(turn, area, {x, y, w, h}));
}

// Window's tooltip.

namespace {
// The nearest widget of w's chain (w first) with a tooltip of any kind; null when there is none.
const Widget* tooltipOwnerFor(const Widget* w) {
    for (; w; w = w->parent())
        if (!w->tooltip().empty() || w->richTooltip() || w->hasTooltipContent()) return w;
    return nullptr;
}
}  // namespace

void Window::hideTooltip() {
    hideHoverTooltip();
    hideFocusTooltip();
    dropProgrammaticTooltip();
}

void Window::hideHoverTooltip() {
    ctx_->cancelTimer(std::exchange(tooltipTimer_, TimerId::Invalid));
    tooltipSource_ = nullptr;
    if (!tooltipProgAnchor_ && !tooltipFocusAnchor_) hideTooltipPopup();  // the other kinds stay
}

void Window::dropTooltipSpot() {
    if (!tooltipSource_ || !tooltipSpot_ || tooltipSpot_->text.empty()) return;
    hideHoverTooltip();
    tooltipSpotStale_ = true;
}

void Window::hideFocusTooltip() {
    ctx_->cancelTimer(std::exchange(focusTipTimer_, TimerId::Invalid));
    focusTipSource_ = nullptr;
    focusTipOwed_ = false;
    if (tooltipFocusAnchor_) hideTooltipPopup();
}

Window& Window::setTooltipOnFocus(bool on) {
    tooltipOnFocus_ = on;
    if (!on) hideFocusTooltip();
    return *this;
}

void Window::focusMovedForTooltip() {
    hideFocusTooltip();
    if (ctx_->dragActive()) {  // it would cover the targets: at the drag's end
        focusTipOwed_ = true;
        return;
    }
    if (!tooltipOnFocus_ || !focusVisible_ || !focused_ || tearingDown_ || !tooltipOwnerFor(focused_)) return;
    // The latest cause wins: a hover tooltip waiting (or showing) gives way.
    hideHoverTooltip();
    focusTipSource_ = focused_;
    // Cancelled by every hide and by teardown, so `this` is alive whenever it fires.
    focusTipTimer_ = ctx_->addTimer(kTooltipDelay, [this] {
        focusTipTimer_ = TimerId::Invalid;
        showFocusTooltip();
    });
}

void Window::showFocusTooltip() {
    Widget* src = focusTipSource_;
    if (!src || focused_ != src || !focusVisible_ || !tooltipOnFocus_ || tearingDown_) return;
    if (!mayAnchorTooltip(*src)) return;
    const Widget* owner = tooltipOwnerFor(src);
    if (!owner) return;
    Context::DispatchGuard guard(*ctx_);  // a content factory may remove widgets or the window
    // One tooltip per window: a hover one waiting or showing, or a programmatic one, goes.
    ctx_->cancelTimer(std::exchange(tooltipTimer_, TimerId::Invalid));
    tooltipSource_ = nullptr;
    if (presentTooltip(*src, owner, nullptr, std::nullopt, TipCause::Focus) && focusTipSource_ == src)
        tooltipFocusAnchor_ = src;
}

void Window::dropProgrammaticTooltip() {
    if (tooltipProgAnchor_) hideTooltipPopup();
}

void Window::hideTooltipPopup(Transition mode) {
    // The state goes first: hiding re-enters onSubtreeUnavailable, which then finds nothing.
    tooltipProgAnchor_ = nullptr;
    tooltipProgText_.reset();
    tooltipFocusAnchor_ = nullptr;
    Widget* content = std::exchange(tooltipContent_, nullptr);
    // An immediate hide also ends a ghost's content from an earlier animated hide.
    if (mode == Transition::Immediate) dropRetiredTooltipContent();
    // Hiding takes it off the popup stack without emitting closed: no user code runs (the
    // tooltip has no host properties, so an exit's first values call no setter). Its own
    // on-disappear (detail::overlayExit, a theme's "Tooltip" rule) plays as a ghost.
    if (tooltip_ && tooltip_->visible()) {
        const bool exits = mode == Transition::Animated && detail::overlayExit(*tooltip_);
        tooltip_->setVisible(false, exits ? Transition::Animated : Transition::Immediate);
    }
    if (!content || content->dying_) return;
    // A ghost paints its content to the end of the exit: the content is kept, retired, and goes
    // when the ghost ends (settleTooltipGhost) or the tooltip shows again.
    if (tooltip_ && tooltip_->exiting() && content->parent() == tooltip_) {
        dropRetiredTooltipContent();
        tooltipRetired_ = content;
        return;
    }
    // Otherwise the content goes with the hidden popup and is destroyed by the next flush (its
    // destructor and destroyed handlers are user code). It is not hidden itself here:
    // openTooltipPopup hides a retired one before the popup shows again.
    ctx_->deferRemove(*content);
}

void Window::dropRetiredTooltipContent() {
    Widget* c = std::exchange(tooltipRetired_, nullptr);
    if (c && !c->dying_) ctx_->deferRemove(*c);
}

void Window::settleTooltipGhost() {
    if (tooltipRetired_ && !(tooltip_ && tooltip_->exiting())) dropRetiredTooltipContent();
}

void Window::setTooltipTarget(Widget* w, PointerKey k) {
    if (ctx_->dragActive()) w = nullptr;  // dragEndedForTooltip has it asked again
    tooltipKey_ = k;
    if (tooltipTarget_ == w) return;
    tooltipTarget_ = w;
    hoverChangedForTooltip(w, k);
}

void Window::dragStartedForTooltip() {
    setTooltipTarget(nullptr, {});
    hideHoverTooltip();
    const bool owed = focusTipOwed_ || focusTipTimer_ != TimerId::Invalid || tooltipFocusAnchor_;
    hideFocusTooltip();
    focusTipOwed_ = owed;
    focusTipFirst_ = false;
    hoverTipHeldAt_.reset();
}

void Window::dragEndedForTooltip(bool carried, bool byPointer) {
    hoverDirty_ = true;
    if (carried) focusTipOwed_ = true;
    focusTipFirst_ = !byPointer;
    dragRestAt_ = hoverPos_ ? std::optional(hoverPos_->pos) : std::nullopt;
}

void Window::startOwedFocusTooltip() {
    if ((!focusTipOwed_ && !focusTipFirst_) || layoutDirty_ || ctx_->dragActive()) return;
    const bool owed = std::exchange(focusTipOwed_, false);
    const bool first = std::exchange(focusTipFirst_, false);
    if (tooltipProgAnchor_) return;  // one the app shows stays
    // After a drag that the mouse ended, its own tooltip, waiting or shown, wins.
    if (owed && (first || !tooltipSource_)) focusMovedForTooltip();
    // Else the focused widget's does (this one, or one that a focus move started since the end), and
    // the mouse's waits for a move.
    if (!first || focusTipTimer_ == TimerId::Invalid || !hoverPos_) return;
    hideHoverTooltip();
    hoverTipHeldAt_ = hoverPos_->pos;
}

void Window::hoverChangedForTooltip(Widget* hovered, PointerKey k) {
    hideHoverTooltip();
    tooltipSpot_.reset();
    tooltipSpotStale_ = false;
    if (!hovered || k.type == PointerType::Touch || tearingDown_) return;
    const Vec2 p =
        hoverPos_ && hoverPos_->key == k ? hoverPos_->pos : hovered->mapToWindow(hovered->bounds().center());
    std::optional<std::optional<TooltipSpot>> spot = askTooltipSpot(*hovered, p);
    if (!spot) return;  // a tooltipAt removed or un-hovered the widget: nothing to start
    tooltipSpot_ = std::move(*spot);
    startTooltip(*hovered);
}

void Window::hoverMovedForTooltip(Widget* hovered, PointerKey k, Vec2 p) {
    if (!hovered || tooltipTarget_ != hovered || k.type == PointerType::Touch || tearingDown_) return;
    std::optional<std::optional<TooltipSpot>> spot = askTooltipSpot(*hovered, p);
    if (!spot) return;  // a tooltipAt removed or un-hovered the widget: nothing to start
    if (*spot == tooltipSpot_ && !tooltipSpotStale_) return;
    tooltipSpotStale_ = false;
    hideHoverTooltip();
    tooltipSpot_ = std::move(*spot);
    startTooltip(*hovered);
}

std::optional<std::optional<TooltipSpot>> Window::askTooltipSpot(Widget& hovered, Vec2 p) {
    std::optional<TooltipSpot> spot;
    {
        // tooltipAt must not change the tree, but a removal it requests waits for the guard
        // (every caller is inside one already, so nothing is destroyed here), so the walk never
        // reads a freed widget.
        Context::DispatchGuard guard(*ctx_);
        spot = tooltipSpotFor(hovered, p);
        // Still under the pointer and staying: only then may the answer start a tooltip for it.
        if (tearingDown_ || tooltipTarget_ != &hovered || ctx_->removalPending(hovered)) return std::nullopt;
    }
    if (tearingDown_ || tooltipTarget_ != &hovered) return std::nullopt;  // an outermost guard flushed
    return spot;
}

std::optional<TooltipSpot> Window::tooltipSpotFor(const Widget& hovered, Vec2 p) {
    for (const Widget* w = &hovered; w; w = w->parent_) {
        // Asked in w's own frame; the answer's anchor comes back to the window as its drawn box.
        const std::optional<Vec2> local = w->mapFromWindow(p);
        if (!local) continue;
        std::optional<TooltipSpot> spot;
        try {
            spot = w->tooltipAt(*local);
        } catch (...) {
            continue;  // documented as never throwing: a throw counts as no answer
        }
        if (!spot) continue;
        if (spot->text.empty()) return TooltipSpot{};  // "no tooltip here": one value, any anchor
        spot->anchor = w->mapRectToWindow(spot->anchor);
        return spot;
    }
    return std::nullopt;
}

void Window::startTooltip(Widget& hovered) {
    if (hoverTipHeldAt_) return;
    if (tooltipSpot_ ? tooltipSpot_->text.empty() : !tooltipOwnerFor(&hovered)) return;
    // The latest cause wins: a pointer move that starts a hover tooltip ends a focus one.
    if (hoverByMove_) hideFocusTooltip();
    tooltipSource_ = &hovered;
    // Cancelled by every hide and by teardown, so `this` is alive whenever it fires.
    tooltipTimer_ = ctx_->addTimer(kTooltipDelay, [this] {
        tooltipTimer_ = TimerId::Invalid;
        showPendingTooltip();
    });
}

void Window::showPendingTooltip() {
    Widget* src = tooltipSource_;
    if (!src || tooltipTarget_ != src || tearingDown_) return;
    // Not while that pointer is pressed.
    if (findCapture(tooltipKey_) != captures_.end()) return;
    if (tooltipSpot_) {
        if (tooltipSpot_->text.empty()) return;
        presentTooltip(*src, nullptr, &tooltipSpot_->text, tooltipSpot_->anchor, TipCause::Hover);
        return;
    }
    const Widget* owner = tooltipOwnerFor(src);
    if (!owner) return;
    // The programmatic tooltip of this very widget's own tooltip already shows it: it stays.
    if (tooltipProgAnchor_ == src && !tooltipProgText_ && owner == src) return;
    presentTooltip(*src, owner, nullptr, std::nullopt, TipCause::Hover);
}

// Whether `anchor` may have a programmatic tooltip of this window.
bool Window::mayAnchorTooltip(const Widget& anchor) const {
    return anchor.window() == this && !tearingDown_ && anchor.shownInWindow() &&
           !ctx_->removalPending(anchor) && !(tooltip_ && detail::within(&anchor, *tooltip_)) &&
           inModalRegion(anchor, true);
}

void Window::showTooltip(Widget& anchor) {
    if (!anchor.hasOwnTooltip() || !mayAnchorTooltip(anchor)) return;
    Context::DispatchGuard guard(*ctx_);  // a content factory may remove widgets or the window
    hideTooltip();
    if (presentTooltip(anchor, &anchor, nullptr, std::nullopt, TipCause::Programmatic)) tooltipProgAnchor_ = &anchor;
}

void Window::showTooltip(Widget& anchor, Rect spot, TooltipSide side) {
    if (!anchor.hasOwnTooltip() || !mayAnchorTooltip(anchor)) return;
    const Rect at = anchor.mapRectToWindow(spot);
    const Placement p = side == TooltipSide::Above ? Placement::Above : Placement::Below;
    // The anchor's own tooltip shows from showTooltip already: moved, not rebuilt (no user code).
    // The same spot and side change nothing (no relayout), so a per-frame call stays idle.
    if (tooltipProgAnchor_ == &anchor && !tooltipProgText_ && tooltip_ && tooltip_->isOpen()) {
        if (tooltip_->placement() == p && tooltip_->nearRect_ && *tooltip_->nearRect_ == at) return;
        // A move is a new show: a pending hover or focus tooltip is cancelled (neither hides
        // this programmatic one).
        hideHoverTooltip();
        hideFocusTooltip();
        if (tooltip_->placement() == p && tooltip_->nearRect_) tooltip_->moveNear(at);
        else tooltip_->openNear(anchor, at, p);
        return;
    }
    Context::DispatchGuard guard(*ctx_);  // a content factory may remove widgets or the window
    hideTooltip();
    if (presentTooltip(anchor, &anchor, nullptr, at, TipCause::Programmatic, side)) tooltipProgAnchor_ = &anchor;
}

Widget* Window::tooltipAnchor() const {
    return tooltip_ && tooltip_->isOpen() ? tooltip_->anchor() : nullptr;
}

void Window::refreshTooltip() {
    if (!tooltip_ || !tooltip_->isOpen() || tearingDown_) return;
    Context::DispatchGuard guard(*ctx_);  // a content factory may remove widgets or the window
    if (Widget* a = tooltipProgAnchor_) {
        std::optional<std::string> text = tooltipProgText_;
        const std::optional<Rect> spot = tooltip_->nearRect_;
        const TooltipSide side = tooltip_->placement() == Placement::Above ? TooltipSide::Above : TooltipSide::Below;
        if (!text && !a->hasOwnTooltip()) {
            hideTooltipPopup();
            return;
        }
        if (presentTooltip(*a, text ? nullptr : a, text ? &*text : nullptr, spot, TipCause::Programmatic, side)) {
            tooltipProgAnchor_ = a;
            tooltipProgText_ = std::move(text);
        }
        return;
    }
    if (Widget* a = tooltipFocusAnchor_) {
        const Widget* owner = tooltipOwnerFor(a);
        if (!owner) {
            hideTooltipPopup();
            return;
        }
        if (presentTooltip(*a, owner, nullptr, std::nullopt, TipCause::Focus) && focusTipSource_ == a)
            tooltipFocusAnchor_ = a;
        return;
    }
    // A hover tooltip: its source stays the hovered widget while it shows.
    Widget* src = tooltipSource_;
    if (!src || tooltip_->anchor() != src) return;
    if (tooltipSpot_) {
        if (tooltipSpot_->text.empty()) return;
        const TooltipSpot spot = *tooltipSpot_;
        presentTooltip(*src, nullptr, &spot.text, spot.anchor, TipCause::Hover);
        return;
    }
    const Widget* owner = tooltipOwnerFor(src);
    if (!owner) {
        hideTooltipPopup();
        return;
    }
    presentTooltip(*src, owner, nullptr, std::nullopt, TipCause::Hover);
}

void Window::showTooltip(Widget& anchor, std::string text) {
    if (text.empty() || !mayAnchorTooltip(anchor)) return;
    hideTooltip();
    if (presentTooltip(anchor, nullptr, &text, std::nullopt, TipCause::Programmatic)) {
        tooltipProgAnchor_ = &anchor;
        tooltipProgText_ = std::move(text);
    }
}

bool Window::presentTooltip(Widget& anchor, const Widget* owner, const std::string* text,
                            const std::optional<Rect>& spot, TipCause cause, TooltipSide side) {
    // The shown tooltip (a programmatic one, a content widget) goes; the pending source stays.
    // It is replaced at once, so no exit plays (a refused open below leaves it hidden).
    hideTooltipPopup(Transition::Immediate);
    std::unique_ptr<Widget> content;
    if (!text && owner && owner->hasTooltipContent()) {
        // User code: removals and window destruction wait for this scope. The factory is copied,
        // as it may replace itself.
        Context::DispatchGuard guard(*ctx_);
        const std::function<std::unique_ptr<Widget>()> make = owner->tooltipExtras_->content;
        try {
            content = make();
        } catch (...) {
            ctx_->deferError(std::current_exception());  // rethrown by the next update()
            return false;
        }
        if (!content) return false;
        // The factory may have removed the anchor, hidden it, destroyed the window or shown
        // another tooltip: then this one does not open (the widget it made is destroyed).
        const bool windowGoing =
            std::find(ctx_->pendingWindows_.begin(), ctx_->pendingWindows_.end(), this) != ctx_->pendingWindows_.end();
        const bool stale =
            cause == TipCause::Hover ? tooltipSource_ != &anchor || tooltipTarget_ != &anchor
            : cause == TipCause::Focus
                ? focusTipSource_ != &anchor || focused_ != &anchor || !focusVisible_ || !inModalRegion(anchor, true)
                : !inModalRegion(anchor, true);
        if (windowGoing || tearingDown_ || anchor.window() != this || !anchor.shownInWindow() ||
            ctx_->removalPending(anchor) || tooltipContent_ || tooltipProgAnchor_ || tooltipFocusAnchor_ ||
            (tooltip_ && tooltip_->visible()) || stale)
            return false;
        return openTooltipPopup(anchor, std::move(content), owner, nullptr, spot, side);
    }
    return openTooltipPopup(anchor, nullptr, owner, text, spot, side);
}
bool Window::openTooltipPopup(Widget& anchor, std::unique_ptr<Widget> content, const Widget* owner,
                              const std::string* text, const std::optional<Rect>& spot, TooltipSide side) {
    if (!tooltip_) {
        tooltip_ = &overlayPtr_->add<detail::TooltipPopup>();
        tooltip_->setInputExcluded(true);  // a content widget inside takes no input either
    }
    auto& tip = static_cast<detail::TooltipPopup&>(*tooltip_);  // tooltip_ only ever holds one
    dropRetiredTooltipContent();  // an exit ghost's content goes (hidden below with the others)
    // A content widget retired by a hide awaits the next flush: hidden now, so it neither lays out
    // nor paints in this tooltip (the popup is hidden, so this runs no user code).
    for (const auto& c : tip.children_)
        if (c->pendingRemoval_ && c->visible_) c->setVisible(false, Transition::Immediate);
    const RichText* rich = owner ? owner->richTooltip() : nullptr;
    if (content) {
        tooltipContent_ = content.get();
        tip.attach(std::move(content), Widget::npos);
        tip.setContent(owner->tooltip());
    } else if (text) {
        tip.setText(*text);
    } else if (rich) {
        tip.setRich(*rich);
    } else if (owner && !owner->tooltip().empty()) {
        tip.setText(owner->tooltip());
    } else {
        return false;
    }
    // A spot opens on its side of the rect; a widget's tooltip below the anchor (following it).
    if (spot) tip.openNear(anchor, *spot, side == TooltipSide::Above ? Placement::Above : Placement::Below);
    else tip.open(anchor, Placement::Below);
    if (tip.isOpen()) return true;
    hideTooltipPopup();  // refused (the overlay is hidden): the content goes again
    return false;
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

bool Window::anchorOutOfView(const Widget& a) {
    for (const Widget* x = &a; x; x = x->parent_)
        if (x->inputExcluded_) return true;
    return a.visibleBounds().empty();
}

void Window::markAutoClose(Popup& p, bool always) {
    auto it = std::find_if(autoClose_.begin(), autoClose_.end(), [&](const AutoClose& e) { return e.popup == &p; });
    if (it == autoClose_.end()) autoClose_.push_back({&p, always});
    else it->always |= always;
}

Popup* detail::popupHoldingFocus(const Widget& editor) {
    const Window* w = editor.window();
    if (!w) return nullptr;
    Popup* nearest = nullptr;
    const Widget* focused = w->focusedWidget();
    if (!focused) return nullptr;
    for (SourceWalk x(*focused, SourceWalk::By::Theme); x.at(); x.next()) {
        if (x.at() == &editor) return nearest;
        if (auto* p = dynamic_cast<const Popup*>(x.at()); p && p->isOpen()) nearest = const_cast<Popup*>(p);
    }
    return nullptr;
}

bool detail::PopupWait::waits(const Widget& editor, const std::function<void()>& again) {
    Popup* const p = popupHoldingFocus(editor);
    if (p && p == popup_) return true;
    stop();
    if (!p) return false;
    popup_ = p;
    // One call for all of them. It disconnects first, so nothing stays connected to a window the editor
    // leaves, and `again` may destroy this.
    const auto once = [this, again] {
        stop();
        again();
    };
    moved_ = editor.window()->focusChanged.connect([once](Widget*, Widget*) { once(); });
    anchored_ = editor.window()->popupReanchored_.connect(once);
    closed_ = p->closed.connect(once);
    gone_ = p->destroyed.connect(once);  // removed while open
    return true;
}

void detail::PopupWait::stop() {
    popup_ = nullptr;
    moved_.disconnect();
    anchored_.disconnect();
    closed_.disconnect();
    gone_.disconnect();
}

Popup* Window::topDismissiblePopup() const {
    for (auto it = popups_.rbegin(); it != popups_.rend(); ++it)
        if ((*it)->dismissible() && (*it)->isOpen()) return *it;
    return nullptr;
}

Window::Dismiss Window::popupDismissedAt(Vec2 pos, PointerType type) const {
    Popup* top = nullptr;
    for (auto it = popups_.rbegin(); it != popups_.rend() && !top; ++it) {
        Popup* p = *it;
        if (!p->isOpen()) continue;
        if (p->dismissible()) top = p;
        else if (p->hitTestVisible() && p->visibleAt(pos)) return {};  // a popup above it
    }
    if (!top) return {};
    // The chain's root: the outermost open dismissible popup of this window reached through
    // owners. A closed owner between them does not break the chain; a non-dismissible open owner
    // ends it (light dismiss never closes one).
    auto rootOf = [this](Popup* p) {
        Popup* root = p;
        for (Popup* o = p->owner(); o && o->window() == this; o = o->owner()) {
            if (!o->isOpen()) continue;
            if (!o->dismissible()) break;
            root = o;
        }
        return root;
    };
    Popup* root = rootOf(top);
    // What is actually under the pointer, for the pass-through widgets.
    const Widget* hit = hitTest(pos, type);
    for (Popup* p : popups_) {
        if (!p->isOpen() || rootOf(p) != root) continue;
        if (p->visibleAt(pos)) return {};
        if (const Widget* pass = p->passThrough(); pass && detail::within(hit, *pass)) return {};
    }
    return {root, false};
}

void Window::closePopupsFor(const Widget& keep, bool inside) {
    Context::DispatchGuard guard(*ctx_);  // closed handlers: removals wait, every entry stays alive
    std::vector<Popup*> open;
    for (auto it = popups_.rbegin(); it != popups_.rend(); ++it)
        if ((*it)->isOpen() && themeChainReaches(**it, keep) == inside) open.push_back(*it);
    // Topmost first. close() is a no-op on one an earlier close() (its owner's) closed already.
    for (Popup* p : open) p->close();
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
    for (detail::SourceWalk w(from, detail::SourceWalk::By::Theme); w.at(); w.next())
        if (w.at() == &target) return true;
    return false;
}

void Window::invalidatePopupsOf(const Widget& w) {
    const auto reaches = [&w](const Widget& from) {
        for (detail::SourceWalk x(from, detail::SourceWalk::By::Direction); x.at(); x.next())
            if (x.at() == &w) return true;
        return false;
    };
    const auto visit = [&reaches](const auto& self, Widget& x) -> void {
        if (x.directionSource() && reaches(x)) {
            x.invalidateLayoutTree();
            return;
        }
        for (const auto& c : x.children_) self(self, *c);
    };
    visit(visit, *rootPtr_);
    visit(visit, *overlayPtr_);
}

void Window::popupAnchorChanged(Popup& p) {
    if (ctx_->layoutDirectionUsed_) p.invalidateLayoutTree();
}

}  // namespace wb
