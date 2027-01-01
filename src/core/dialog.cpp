// Dialog: a modal scrim with a centred card, showMessage, and the input dialogs (askText,
// askNumber, askChoice, confirm).
#include "widgetbox/dialog.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "animation_detail.hpp"
#include "dialog_detail.hpp"
#include "layout_detail.hpp"
#include "mirror.hpp"
#include "number_text.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "toast_detail.hpp"
#include "tree_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

namespace {

constexpr float kMinCardWidth = 320;
constexpr float kCardFraction = 0.9f;  // of the dialog's bounds, on each axis
constexpr float kSpacing = 8;          // between the card's children, and between buttons
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr std::string_view kButtonRowTag = "dialog-buttons";
constexpr float kGripZone = 10;  // the resize zone of the grip's corner, inside the card

using Cursor = PlatformBackend::Cursor;

float clean(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }
Insets cleanInsets(Insets i) { return {clean(i.left), clean(i.top), clean(i.right), clean(i.bottom)}; }

bool drawsShadow(const Style& s) {
    return s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) && std::isfinite(s.shadow->offset.x) &&
           std::isfinite(s.shadow->offset.y);
}

// Controls that use Enter themselves (builtInKey activates them): the dialog leaves it to them.
bool usesEnter(Role r) {
    return r == Role::Button || r == Role::Checkbox || r == Role::Radio || r == Role::Dropdown ||
           r == Role::ToolButton || r == Role::Switch;
}

bool showsWithin(const Widget& w, const Widget& top) {
    for (const Widget* x = &w; x; x = x->parent()) {
        if (!x->visible()) return false;
        if (x == &top) return true;
    }
    return false;
}

// The first enabled, visible Button tagged "primary" under w, in child order.
Button* findDefault(const Widget& w, const Widget& top) {
    for (const auto& c : w.children()) {
        if (auto* b = dynamic_cast<Button*>(c.get());
            b && b->tag() == "primary" && b->enabled() && showsWithin(*b, top))
            return b;
        if (Button* b = findDefault(*c, top)) return b;
    }
    return nullptr;
}

}  // namespace

Dialog::Dialog(std::string title) : title_(std::move(title)) {
    setVisible(false, Transition::Immediate);
    layout().anchors = {0, 0, 1, 1};
}

Dialog::~Dialog() = default;

bool Dialog::textsOutdated() const { return ownTexts_ && detail::textOutdated(textsFrom_, *this); }

void Dialog::refreshOwnTexts() {
    if (!ownTexts_) return;
    detail::noteTable(textsFrom_, *this);
    // Held: a model's signal in here may run user code that sets another table.
    const std::shared_ptr<const Strings> strings = textsFrom_;
    ownTexts_->refresh(strings ? *strings : detail::englishStrings());
}

void Dialog::stringsChanged() { refreshOwnTexts(); }

detail::OwnTextList& detail::DialogTexts::of(Dialog& d) {
    if (!d.ownTexts_) d.ownTexts_ = std::make_unique<OwnTextList>();
    return *d.ownTexts_;
}

void detail::DialogTexts::title(Dialog& d, StringId id) {
    // Not label(): only setTitle sets that, and an app may have given another.
    of(d).add(d, [&d, id](const Strings& s) {
        if (OwnText::isAppSet(d, OwnText::Text) || d.title_ == s.get(id)) return;
        d.title_ = s.get(id);
        d.invalidateLayout();
        d.invalidatePaint();
    });
}

Button& detail::DialogTexts::button(Dialog& d, std::string text, StringId own, int result, bool isDefault) {
    const bool ours = text.empty();
    Button& b = d.addButton(std::move(text), result, isDefault);
    if (ours) of(d).text(b, own);
    return b;
}

void detail::DialogTexts::startOwnSize(Dialog& d, Size size) {
    d.setCardSize(size);
    d.ownSize_ = true;
}

void detail::DialogTexts::fitOwnSize(Dialog& d, Size size) {
    if (!d.ownSize_ || d.size_ == size) return;
    // A card that the user moved keeps its corner: when it grows, afterLayout() pulls it back
    // inside, as if the window had become smaller.
    if (d.pos_ && d.size_ && size.w > d.size_->w) d.placedIn_.w = kInf;
    d.size_ = size;
}

std::span<const std::string_view> Dialog::styleParts() const {
    static constexpr std::string_view kParts[] = {"card", "title", "grip"};
    return kParts;
}

Dialog& Dialog::setTitle(std::string t) {
    detail::OwnText::appSet(*this, detail::OwnText::Text);
    if (t == title_) return *this;
    title_ = std::move(t);
    setLabel(title_);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

bool Dialog::isOpen() const {
    const Window* w = window();
    return w && w->onModalStack(*this);
}

Rect Dialog::cardRect() const {
    const Rect b = bounds();
    return {b.x + card_.x, b.y + card_.y, card_.w, card_.h};
}

Dialog& Dialog::setMovable(bool on) {
    if (on == movable_) return *this;
    movable_ = on;
    hoverCursor_ = Cursor::Arrow;  // the next pointer move shows the right one
    refreshCursor();
    return *this;
}

Dialog& Dialog::setResizable(bool on) {
    if (on == resizable_) return *this;
    resizable_ = on;
    hoverCursor_ = Cursor::Arrow;
    refreshCursor();
    invalidatePaint();  // the grip
    return *this;
}

Dialog& Dialog::setCardSize(std::optional<Size> size) {
    ownSize_ = false;  // also when it is the size the dialog has
    if (size == size_) return *this;
    size_ = size;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

void Dialog::resetPlacement() {
    if (!pos_) return;
    pos_.reset();
    invalidateLayout();
    invalidatePaint();
}

Button& Dialog::addButton(std::string text, int result, bool isDefault) {
    Row* row = nullptr;
    if (const auto kids = children(); !kids.empty())
        if (auto* r = dynamic_cast<Row*>(kids.back().get()); r && r->tag() == kButtonRowTag) row = r;
    if (!row) {
        row = &add<Row>();
        row->setTag(std::string(kButtonRowTag));
        row->setSpacing(kSpacing);
        row->layout().crossAlign = Align::End;
    }
    Button& b = row->add<Button>(std::move(text));
    if (isDefault) b.setTag("primary");
    b.onClick([alive = std::weak_ptr<Dialog*>(alive_), result] {
        if (const auto d = alive.lock()) (*d)->close(result);
    });
    return b;
}

void Dialog::setReturnFocus(Widget* w) {
    if (w == returnFocus_) return;
    returnFocus_ = w;
    returnGone_.disconnect();
    if (w) {
        returnGone_ = w->destroyed.connect([this] {
            returnFocus_ = nullptr;
            returnGone_.disconnect();
        });
    }
}

Dialog& Dialog::open() {
    Window* win = window();
    if (!win || parent() != &win->overlay())
        throw std::logic_error("wb::Dialog: the dialog must be a child of its window's overlay");
    if (isOpen() || win->refusesPopup(*this) || removalPendingFor(*this) || !win->overlay().visible()) return *this;
    Context::DispatchGuard guard(*context());  // handlers below: removals wait
    if (textsOutdated()) refreshOwnTexts();    // made before it was in a window
    const std::uint64_t gen = ++generation_;
    auto stillOurs = [&] {
        return generation_ == gen && !isOpen() && window() == win && parent() == &win->overlay() &&
               !removalPendingFor(*this) && win->overlay().visible();
    };
    // Popups below close first: focus returns from them, so the right widget is recorded.
    win->closePopupsFor(*this, false);
    if (!stillOurs()) return *this;
    Widget* f = win->focusedWidget();
    setReturnFocus(f && !detail::within(f, *this) ? f : nullptr);
    moveTo(win->overlay());  // raise above the other overlay children
    detail::raiseToasts(*win);  // toasts stay above the dialog
    setVisible(true);
    invalidateLayout();
    win->pushModal(*this);  // drops focus, hover and captures outside the dialog
    if (generation_ != gen || !isOpen()) return *this;
    open_ = true;
    if (Button* b = findDefault(*this, *this)) b->focus();
    if (generation_ != gen || !isOpen()) return *this;
    if (!detail::within(win->focusedWidget(), *this) && !win->focusFirstIn(*this)) focus();
    // Last: user code (this stays alive under the guard).
    if (generation_ == gen && isOpen()) context()->emitFeedback(UiFeedback::Open, this);
    return *this;
}

void Dialog::close(int result) {
    if (!isOpen()) return;
    Window* win = window();
    Context::DispatchGuard guard(*context());
    const std::uint64_t gen = generation_;
    // Popups opened from inside the dialog close with it.
    win->closePopupsFor(*this, true);
    if (!isOpen() || generation_ != gen) return;  // a closed handler closed or re-opened it
    Widget* f = win->focusedWidget();
    const bool focusInside = !f || Window::themeChainReaches(*f, *this);
    open_ = false;
    win->popModal(*this);
    // Clears focus inside (blurred fires). With its own on-disappear (detail::overlayExit) the
    // picture lingers as a ghost, the scrim fading over the exit's time (paint); it takes no input.
    setVisible(false, detail::overlayExit(*this) ? Transition::Animated : Transition::Immediate);
    if (generation_ != gen || isOpen()) return;  // a blurred handler re-opened it
    returnFocus(*win, focusInside);
    if (!closeFeedback(gen)) return;
    finished.emit(result);
}

bool Dialog::closeFeedback(std::uint64_t gen) {
    if (generation_ != gen || isOpen()) return false;  // a focus handler re-opened it
    context()->emitFeedback(UiFeedback::Close, this);
    return generation_ == gen && !isOpen();  // as for a re-open by a blurred handler
}

void Dialog::returnFocus(Window& win, bool focusInside) {
    Widget* target = returnFocus_;
    setReturnFocus(nullptr);
    // Closed out of order: a dialog above that would return into this one returns where this
    // one would have.
    for (Widget* m : std::vector<Widget*>(win.modals_))
        if (auto* d = dynamic_cast<Dialog*>(m); d && d != this && detail::within(d->returnFocus_, *this))
            d->setReturnFocus(target);
    if (!focusInside) return;
    Widget* m = win.modal();
    if (!m) {
        if (target) win.returnFocusTo(*target);  // refused when it can no longer take focus
        return;
    }
    if (target && detail::within(target, *m)) win.returnFocusTo(*target);
    // Not there (no target inside it, or refused): the modal's first Tab stop, else the modal.
    const Widget* now = win.focusedWidget();
    if (win.modal() == m && !(now && Window::themeChainReaches(*now, *m)))
        if (!win.focusFirstIn(*m)) m->focus();
}

void Dialog::modalLost() {
    if (!open_) return;
    open_ = false;
    Window* win = window();
    if (!win) return;
    Context::DispatchGuard guard(*context());
    const std::uint64_t gen = generation_;
    const Widget* f = win->focusedWidget();
    returnFocus(*win, !f || Window::themeChainReaches(*f, *this));
    if (!closeFeedback(gen)) return;  // a focus handler re-opened it
    finished.emit(Rejected);
}

void Dialog::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (out.name.empty()) out.name = title_;
    const bool openNow = isOpen();
    out.states.modal = openNow;
    if (openNow && escapeRejects_ && enabled()) out.actions.add(AccessAction::Dismiss);
}

void Dialog::describeAccessibilityPart(int /*index*/, AccessInfo& out) const {
    out.role = AccessRole::Heading;
    out.name = title_;
    out.level = 1;
}

Rect Dialog::accessibilityPartRect(int /*index*/) const { return titleRect().intersect(cardRect()); }

void Dialog::backReject() {
    // A consumed back input: Back, then reject()'s Close; a removal waits for the reject.
    Context::DispatchGuard guard(*context());
    context()->emitFeedback(UiFeedback::Back, this);
    reject();
}

bool Dialog::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Dismiss) return Widget::performAccessibilityAction(action, args);
    if (!isOpen() || !escapeRejects_ || !enabled()) return false;
    reject();  // as Escape
    return true;
}

bool Dialog::handleEvent(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down || k->mods.ctrl || k->mods.alt || k->mods.super) return false;
        if (k->key == Key::Escape || k->key == Key::Back) {
            if (!escapeRejects_ || k->mods.shift) return false;
            if (!k->repeat) backReject();
            return true;
        }
        if (k->key == Key::Enter && !k->mods.shift) {
            const Window* win = window();
            const Widget* f = win ? win->focusedWidget() : nullptr;
            if (!f || !(f == this || (detail::within(f, *this) && !usesEnter(f->role())))) return false;
            Button* b = findDefault(*this, *this);
            if (!b) return false;
            if (!k->repeat) {
                Context::DispatchGuard guard(*context());  // b stays alive through the feedback
                context()->emitFeedback(UiFeedback::Activate, b);
                b->clicked.emit();
            }
            return true;
        }
        return false;
    }
    if (auto* g = std::get_if<GamepadEvent>(&e); g && g->down && !g->repeat && g->button == GamepadButton::B) {
        if (!escapeRejects_) return false;
        backReject();
        return true;
    }
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        if (gesture_ && p->type == gesture_->type && p->pointerId == gesture_->id) {
            if (p->action == PointerAction::Move && !gesture_->cancelled) {
                dragTo(p->pos);
            } else if ((p->action == PointerAction::Up && p->button == 0) || p->action == PointerAction::Cancel) {
                gesture_.reset();  // the rect reached stays
                if (p->type != PointerType::Touch) hoverCursor_ = cursorAt(p->pos, p->type);
                refreshCursor();
            }
            return true;
        }
        // The hover cursor follows the zone under a mouse or pen (refreshed only when this
        // dialog owns the cursor).
        if (!gesture_ && p->type != PointerType::Touch) {
            const Cursor c = p->action == PointerAction::Leave ? Cursor::Arrow : cursorAt(p->pos, p->type);
            if (c != hoverCursor_) {
                hoverCursor_ = c;
                refreshCursor();
            }
        }
        if (!gesture_ && p->action == PointerAction::Down && p->button == 0 && holdsCapture(*p)) {
            const unsigned edges = resizable_ ? edgesAt(p->pos, p->type) : 0u;
            if (edges != 0 || (movable_ && onTitleBand(p->pos))) {
                gesture_ = Gesture{p->type, p->pointerId, p->pos, card_, edges, pos_, size_, ownSize_};
                gesture_->active = edges != 0;  // a move waits for kDragThreshold
                refreshCursor();
            }
        }
        // The scrim and the card swallow pointer input: nothing bubbles past the dialog.
        return true;
    }
    return std::holds_alternative<ScrollEvent>(e);
}

// --- Moving and resizing ----------------------------------------------------------------------

float Dialog::titleBandHeight() const {
    return std::min(card_.h, cleanInsets(partStyle(0).padding).top + titleH_);
}

Insets Dialog::cardPadding() const { return detail::sided(cleanInsets(partStyle(0).padding), fromRight_); }

Size Dialog::maxCardSize() const {
    const Rect b = bounds();
    return {clean(b.w * kCardFraction), clean(b.h * kCardFraction)};
}

Size Dialog::minCardSize() const {
    const Insets pad = cleanInsets(partStyle(0).padding);
    const Size title = titleSize(), hi = maxCardSize();
    // The 90 % cap wins.
    return {std::min(hi.w, std::max(kMinCardSize.w, title.w + pad.left + pad.right)),
            std::min(hi.h, std::max(kMinCardSize.h, title.h + pad.top + pad.bottom))};
}

bool Dialog::onTitleBand(Vec2 p) const {
    const Rect c = cardRect();
    return p.x >= c.x && p.x < c.x + c.w && p.y >= c.y && p.y < c.y + titleBandHeight();
}

unsigned Dialog::edgesAt(Vec2 p, PointerType type) const {
    const Rect c = cardRect();
    if (!(c.w > 0 && c.h > 0)) return 0;
    const float z = type == PointerType::Touch ? kTouchResizeZone : kResizeZone;
    const float right = c.x + c.w, bottom = c.y + c.h;
    if (!(p.x >= c.x - z && p.x <= right + z && p.y >= c.y - z && p.y <= bottom + z)) return 0;
    // Inside the card a zone reaches no further than that side's padding, so it never covers
    // the children (a compact card's buttons).
    const Insets pad = cardPadding();
    // The grip's corner.
    const bool onGrip = fromRight_ ? p.x >= c.x && p.x < c.x + std::min(kGripZone, pad.left)
                                   : p.x >= right - std::min(kGripZone, pad.right) && p.x < right;
    if (onGrip && p.y >= bottom - std::min(kGripZone, pad.bottom) && p.y < bottom)
        return (fromRight_ ? kLeft : kRight) | kBottom;
    // How far p lies from an edge, or infinity when it is inside the card past that side's reach.
    auto reach = [z](float outside, float side) {
        if (outside >= 0) return outside <= z ? outside : kInf;          // outside the card
        return -outside < std::min(z, side) ? -outside : kInf;          // inside it
    };
    const float dl = reach(c.x - p.x, pad.left), dr = reach(p.x - right, pad.right);
    const float dt = reach(c.y - p.y, pad.top), db = reach(p.y - bottom, pad.bottom);
    unsigned edges = 0;
    if (dl < kInf && dl <= dr) edges |= kLeft;
    else if (dr < kInf) edges |= kRight;
    if (dt < kInf && dt <= db) edges |= kTop;
    else if (db < kInf) edges |= kBottom;
    return edges;
}

Cursor Dialog::cursorAt(Vec2 p, PointerType type) const {
    if (const unsigned e = resizable_ ? edgesAt(p, type) : 0u; e != 0) {
        const bool h = e & (kLeft | kRight), v = e & (kTop | kBottom);
        if (h && v) return e == (kLeft | kTop) || e == (kRight | kBottom) ? Cursor::ResizeNWSE : Cursor::ResizeNESW;
        return h ? Cursor::ResizeH : Cursor::ResizeV;
    }
    if (movable_ && onTitleBand(p)) return Cursor::Move;
    return Cursor::Arrow;
}

Cursor Dialog::cursor() const {
    if (gesture_ && !gesture_->cancelled) {
        const unsigned e = gesture_->edges;
        if (e == 0) return Cursor::Move;
        const bool h = e & (kLeft | kRight), v = e & (kTop | kBottom);
        if (h && v) return e == (kLeft | kTop) || e == (kRight | kBottom) ? Cursor::ResizeNWSE : Cursor::ResizeNESW;
        return h ? Cursor::ResizeH : Cursor::ResizeV;
    }
    return hoverCursor_;
}

bool Dialog::claimsPointerAt(Vec2 p, PointerType type) const { return resizable_ && edgesAt(p, type) != 0; }

void Dialog::dragTo(Vec2 pos) {
    Gesture& g = *gesture_;
    const Vec2 d = pos - g.start;
    if (!g.active) {
        if (!(std::hypot(d.x, d.y) > kDragThreshold)) return;
        g.active = true;
    }
    // lo wins over hi (a window smaller than what must stay visible).
    auto fit = [](float v, float lo, float hi) { return std::max(lo, std::min(v, hi)); };
    const Rect b = bounds(), s = g.startCard;
    Rect n = s;
    if (g.edges == 0) {
        const float band = std::min(titleBandHeight(), s.h);
        const float keepX = std::min(kKeepVisible, s.w), keepY = std::min(kKeepVisible, band);
        n.x = fit(s.x + d.x, keepX - s.w, b.w - keepX);
        n.y = fit(s.y + d.y, keepY - band, b.h - keepY);
    } else {
        const Size lo = minCardSize(), hi = maxCardSize();
        if (g.edges & kLeft) {
            const float right = s.x + s.w;
            const float left = fit(s.x + d.x, 0.f, b.w - kKeepVisible);
            n.w = std::clamp(right - left, lo.w, std::max(lo.w, hi.w));
            n.x = right - n.w;
        } else if (g.edges & kRight) {
            const float right = fit(s.x + s.w + d.x, kKeepVisible, b.w);
            n.w = std::clamp(right - s.x, lo.w, std::max(lo.w, hi.w));
        }
        if (g.edges & kTop) {
            const float bottom = s.y + s.h;
            const float top = fit(s.y + d.y, 0.f, b.h - kKeepVisible);
            n.h = std::clamp(bottom - top, lo.h, std::max(lo.h, hi.h));
            n.y = bottom - n.h;
        } else if (g.edges & kBottom) {
            const float bottom = fit(s.y + s.h + d.y, kKeepVisible, b.h);
            n.h = std::clamp(bottom - s.y, lo.h, std::max(lo.h, hi.h));
        }
        size_ = Size{n.w, n.h};
        ownSize_ = false;
    }
    pos_ = Vec2{n.x, n.y};
    placedIn_ = {b.w, b.h};
    invalidateLayout();
    invalidatePaint();
}

bool Dialog::cancelPointerGesture() {
    if (!gesture_ || !gesture_->active || gesture_->cancelled) return false;
    gesture_->cancelled = true;
    pos_ = gesture_->savedPos;
    size_ = gesture_->savedSize;
    ownSize_ = gesture_->savedOwnSize;
    invalidateLayout();
    invalidatePaint();
    refreshCursor();
    return true;
}

void Dialog::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!gesture_ || gesture_->type != type || gesture_->id != pointerId) return;
    // The rect reached stays; a move or resize owes no signal. No user code here.
    gesture_.reset();
    hoverCursor_ = Cursor::Arrow;
}

void Dialog::afterLayout() {
    if (textsOutdated()) refreshOwnTexts();
    // The bounds shrank on an axis since the card was placed: keep it fully inside them on that
    // axis. Growth leaves the card where it is.
    const Rect b = bounds();
    if (!pos_ || (b.w == placedIn_.w && b.h == placedIn_.h)) return;
    const bool narrower = b.w < placedIn_.w, shorter = b.h < placedIn_.h;
    placedIn_ = {b.w, b.h};
    const Vec2 p{narrower ? std::clamp(pos_->x, 0.f, std::max(0.f, b.w - card_.w)) : pos_->x,
                 shorter ? std::clamp(pos_->y, 0.f, std::max(0.f, b.h - card_.h)) : pos_->y};
    if (p == *pos_) return;
    pos_ = p;
    invalidateLayout();
    invalidatePaint();
}

void Dialog::windowChanged(Window* /*old*/) {
    // Moved to another window: an open one was already rejected in the old window (moveTo's
    // pre-phase), so it only arrives hidden.
    if (!isOpen() && visible()) setVisible(false, Transition::Immediate);
}

Size Dialog::titleSize() const {
    if (title_.empty()) return {0, 0};
    const Style& t = partStyle(1);
    const Insets pad = cleanInsets(t.padding);
    Size text{0, 0};
    if (Context* ctx = context()) {
        const float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
        text = ctx->textCache().measure(ctx->fonts(), title_, detail::fontKeyOf(*this, t), t.fontSize, scale,
                                        detail::styledOptions(t, {}));
    }
    return {text.w + pad.left + pad.right, text.h + pad.top + pad.bottom};
}

Rect Dialog::titleRect() const {
    const Rect card = cardRect();
    const Insets cp = cardPadding(), tp = detail::sided(cleanInsets(partStyle(1).padding), fromRight_);
    return {card.x + cp.left + tp.left, card.y + cp.top + tp.top,
            std::max(0.f, card.w - cp.left - cp.right - tp.left - tp.right),
            std::max(0.f, titleH_ - tp.top - tp.bottom)};
}

// The dialog fills the overlay through its anchors; the card is sized in arrange.
Size Dialog::measure(Size /*available*/) { return {0, 0}; }

void Dialog::arrange(Rect r) {
    Widget::arrange(r);
    if (textsOutdated()) requestAfterLayout();  // no texts change during a layout
    fromRight_ = detail::rtl(*this);
    const Rect b = bounds();
    const Insets pad = cardPadding();
    const float padW = pad.left + pad.right, padH = pad.top + pad.bottom;
    const float maxW = clean(b.w * kCardFraction), maxH = clean(b.h * kCardFraction);
    const Size title = titleSize();
    float w = 0, h = 0, innerW = 0;
    if (size_) {
        // An explicit size, within the limits (the 90 % cap wins).
        const Size lo = minCardSize();
        w = std::clamp(clean(size_->w), lo.w, std::max(lo.w, maxW));
        h = std::clamp(clean(size_->h), lo.h, std::max(lo.h, maxH));
        innerW = std::max(0.f, w - padW);
        detail::measureBoxChildren(*this, true, {innerW, kInf}, kSpacing);
    } else {
        const float minW = std::min(kMinCardWidth, maxW);  // the 90 % cap wins
        const float roomW = std::max(0.f, maxW - padW);
        Size content = detail::measureBoxChildren(*this, true, {roomW, kInf}, kSpacing);
        w = std::clamp(std::max(content.w, title.w) + padW, minW, std::max(minW, maxW));
        innerW = std::max(0.f, w - padW);
        // Heights are measured at the width the children get.
        if (innerW != roomW) content = detail::measureBoxChildren(*this, true, {innerW, kInf}, kSpacing);
        h = std::min(title.h + content.h + padH, maxH);
    }
    // A placed card keeps its corner; afterLayout() moves it inside when the bounds' size changed.
    card_ = pos_ ? Rect{pos_->x, pos_->y, w, h} : Rect{(b.w - w) * 0.5f, (b.h - h) * 0.5f, w, h};
    if (pos_ && (b.w != placedIn_.w || b.h != placedIn_.h)) requestAfterLayout();
    titleH_ = title.h;
    const Rect card = cardRect();
    detail::arrangeBoxChildren(*this, true,
                               {card.x + pad.left, card.y + pad.top + title.h, innerW,
                                std::max(0.f, h - padH - title.h)},
                               kSpacing);
}

// Not Widget::inkBounds: the card's shadow is not painted past the bounds; the scrim's bleed is.
Rect Dialog::inkBounds() const {
    const Rect b = bounds(), g = backgroundRect();
    const float x0 = std::min(b.x, g.x), y0 = std::min(b.y, g.y);
    return {x0, y0, std::max(b.x + b.w, g.x + g.w) - x0, std::max(b.y + b.h, g.y + g.h) - y0};
}

void Dialog::paint(Painter& p) {
    const Style& s = style();
    // The scrim; during an exit (a ghost) it fades out over the exit's time, whatever the exit
    // animates.
    const float scrimFade = exiting() ? 1.f - detail::exitProgress(*this) : 1.f;
    if (scrimFade < 1.f) p.pushOpacity(scrimFade);
    detail::paintSkinOrFill(p, *this, 0, backgroundRect(), s, 0);
    if (scrimFade < 1.f) p.popOpacity();

    const Style& c = partStyle(0);
    const Rect card = cardRect();
    {
        detail::PartEffects fx(p, *this, 1, card, c);
        if (drawsShadow(c)) p.shadow(card, c.radius, c.shadow->blur, c.shadow->offset, c.shadow->color);
        detail::paintSkinOrFill(p, *this, 1, card, c, c.radius);
        if (c.borderWidth > 0 && c.border.a > 0) p.strokeRoundedRect(card, c.radius, c.borderWidth, c.border);
    }
    if (resizable_) {
        // The grip: three diagonal lines in the bottom corner at the end, part "grip"'s mark. They are drawn
        // for the right corner, and turned round for the left one.
        const Style& g = partStyle(2);
        const Rect box = detail::mirrorIf(fromRight_, card, {card.x + card.w - 3 - 9, card.y + card.h - 3 - 9, 9, 9});
        const float right = fromRight_ ? box.x + box.w : card.x + card.w - 3, bottom = card.y + card.h - 3;
        detail::paintEndArrow(p, *this, 3, box, g, [&] {
            if (g.foreground.a == 0) return;
            for (const float len : {3.f, 6.f, 9.f}) {
                const Vec2 line[] = {{right - len, bottom}, {right, bottom - len}};
                p.strokePolyline(line, 1.f, g.foreground);
            }
        });
    }

    const Style& t = partStyle(1);
    const Rect box = titleRect();
    // Cut where it leaves its box, or the card when that has no room for the box.
    detail::paintText(p, *this, t, title_, box, t.foreground, {}, Align::Start, box.intersect(card));
}

Dialog& detail::DialogTexts::openMessage(Window& w, Dialog& d, std::function<void(int)> done) {
    refresh(d);
    d.onFinished([&d, onDone = std::move(done)](int r) {
        d.remove(Transition::Immediate);  // deferred (close() runs in a dispatch scope); a no-op while being removed
        if (onDone) onDone(r);
    });
    d.open();
    // Not opened: nothing would ever remove it.
    if (!d.isOpen())
        w.context().post([alive = std::weak_ptr<Dialog*>(d.alive_)] {
            if (const auto p = alive.lock()) (*p)->remove(Transition::Immediate);
        });
    return d;
}

Dialog& showMessage(Window& w, std::string title, std::string text, std::vector<std::pair<std::string, int>> buttons,
                    std::function<void(int)> done) {
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    d.add<Label>(std::move(text)).setWrap(true);
    for (std::size_t i = 0; i < buttons.size(); ++i)
        d.addButton(std::move(buttons[i].first), buttons[i].second, i + 1 == buttons.size());
    return detail::DialogTexts::openMessage(w, d, std::move(done));
}

Dialog& showMessage(Window& w, std::string title, std::string text) {
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    d.add<Label>(std::move(text)).setWrap(true);
    detail::DialogTexts::button(d, {}, StringId::DialogOk, Dialog::Accepted, true);
    return detail::DialogTexts::openMessage(w, d, {});
}

Dialog& detail::showOwnMessage(Window& w, StringId title, std::function<std::string(const Strings&)> text,
                               const std::vector<std::pair<StringId, int>>& buttons, std::function<void(int)> done) {
    Dialog& d = w.overlay().add<Dialog>();
    DialogTexts::title(d, title);
    Label& label = d.add<Label>(std::string{});
    label.setWrap(true);
    DialogTexts::of(d).add(label,
                           [&label, make = std::move(text)](const Strings& s) { OwnText::text(label, make(s)); });
    for (std::size_t i = 0; i < buttons.size(); ++i)
        DialogTexts::button(d, {}, buttons[i].first, buttons[i].second, i + 1 == buttons.size());
    return DialogTexts::openMessage(w, d, std::move(done));
}

// --- Input dialogs ----------------------------------------------------------------------------

namespace {

constexpr std::string_view kErrorTag = "dialog-error";
// askChoice's list shows min(count, kChoiceMaxRows) rows, at least kChoiceMinRows.
constexpr std::size_t kChoiceMinRows = 2, kChoiceMaxRows = 8;

// What an input dialog's handlers share: whether the value is acceptable (OK is enabled).
struct AskState {
    bool valid = true;
};

// The prompt above the field (none when empty).
void addPrompt(Dialog& d, const std::string& label) {
    if (!label.empty()) d.add<Label>(label).setWrap(true);
}

// The error line under the field: always at least one line tall (empty while the value is
// valid), so the field does not move when validity flips. A long wrapped message may grow it.
class ErrorLabel final : public Label {
public:
    ErrorLabel() : Label(std::string{}) {}
    Size measure(Size available) override {
        Size m = Label::measure(available);
        if (!context()) return m;
        const Style& s = style();
        m.h = std::max(m.h, detail::measureText(*this, "Ag", {}).h + s.padding.top + s.padding.bottom);
        return m;
    }
};

Label& addError(Dialog& d) {
    Label& error = d.add<ErrorLabel>();
    error.setTag(std::string(kErrorTag));
    error.setWrap(true);
    return error;
}

// Shows `message` (nullopt: valid) on the field, the error line and the OK button. `reworded`: the
// text was judged before, so what an app put in place of the message since then stays.
void showError(AskState& state, TextField& field, Label& error, Button& ok, std::optional<std::string> message,
               bool reworded = false) {
    state.valid = !message;
    ok.setEnabled(state.valid);
    using Own = detail::OwnText;
    if (!reworded) {
        Own::reclaim(field, Own::Reason);
        Own::reclaim(error, Own::Text);
    }
    Own::reason(field, message.value_or(std::string{}));
    Own::text(error, std::move(message).value_or(std::string{}));
}

// showMessage's lifetime: the first `finished` answers (at most once) and removes the dialog
// (deferred: close() and the modal loss run in a dispatch scope; a no-op while it is being
// removed, when the answer is a Rejected that reads nothing).
void answerOnce(Dialog& d, std::function<void(int)> answer) {
    d.onFinished([&d, answered = std::make_shared<bool>(false), fn = std::move(answer)](int r) {
        if (*answered) return;
        *answered = true;
        d.remove(Transition::Immediate);
        fn(r);
    });
}

// Opens d and focuses `field`; when open() is a no-op, removes d on the next update instead
// (nothing would ever remove it), as showMessage does.
void openOrDrop(Window& w, Dialog& d, Widget& field) {
    d.open();
    if (d.isOpen()) {
        field.focus();
        return;
    }
    auto alive = std::make_shared<Dialog*>(&d);
    d.destroyed.connect([alive] { *alive = nullptr; });
    w.context().post([alive] {
        if (*alive) (*alive)->remove(Transition::Immediate);
    });
}

// askText's field: asks the app's check again in another language, for a message that shows.
class AskTextField final : public TextField {
public:
    using TextField::TextField;

    std::function<void()> recheck;

protected:
    void stringsChanged() override {
        TextField::stringsChanged();
        if (recheck) recheck();
    }
};

// askNumber's field: Escape always reaches the dialog (one Escape cancels, a typed entry
// included), Enter does nothing while the text is invalid (no commit clamps it), and a text
// change the field makes itself (a blur's commit or revert, with no `changed`) is checked again.
class AskNumberField final : public NumberField {
public:
    using NumberField::NumberField;

    std::function<void(bool reworded)> check;  ///< checks text() and records it in checked
    std::string checked;                       ///< the text check() last saw
    std::string checkedPoint;                  ///< the region's decimal separator then: it decides what the text means
    std::function<void()> reword;              ///< says again what is wrong, when the words are the library's
    bool blocked = false;                      ///< the text is invalid: Enter does nothing

    bool handleEvent(const Event& e) override {
        if (const auto* k = std::get_if<KeyEvent>(&e); k && k->down && !composing()) {
            // Any Enter (Shift, Ctrl...): NumberField would commit, clamping the entry.
            if (k->key == Key::Enter && blocked) return true;
            // An open session (one a throwing handler stranded) is NumberField's to end first.
            const bool plain = !k->mods.shift && !k->mods.ctrl && !k->mods.alt && !k->mods.super;
            if (k->key == Key::Escape && plain && !editing()) return false;
        }
        return NumberField::handleEvent(e);
    }

protected:
    void afterLayout() override {
        NumberField::afterLayout();
        checkAgain();
    }
    void stringsChanged() override {
        NumberField::stringsChanged();
        if (checkAgain()) return;
        if (reword) reword();
        else if (blocked) check(true);  // the app's words, which only its check can say again
    }

private:
    // Whether the text, or what it means, was new.
    bool checkAgain() {
        if (!check || (text() == checked && checkedPoint == detail::regionOf(*this).decimalSeparator)) return false;
        check(false);
        return true;
    }
};

// askChoice's list: as tall as min(count, kChoiceMaxRows) rows, at least kChoiceMinRows, from
// the current row height (so scaled text still shows several rows).
class ChoiceList final : public ListView {
public:
    explicit ChoiceList(std::size_t count) : count_(count) {}
    Size measure(Size available) override {
        Size m = ListView::measure(available);
        const auto rows = static_cast<float>(std::clamp(count_, kChoiceMinRows, kChoiceMaxRows));
        m.h = std::min(rows * rowHeight(), available.h);  // std::min keeps the rows for a NaN bound
        return m;
    }

private:
    std::size_t count_;
};

// What is wrong with an entry that is not a number (no value) or lies outside the range.
std::string numberMessage(const Strings& strings, const std::optional<double>& value, double lo, double hi,
                          std::string_view point) {
    if (!value) return strings.get(StringId::DialogNotANumber);
    const std::string min = detail::showDecimal(lo, 9, point), max = detail::showDecimal(hi, 9, point);
    const bool hasLo = std::isfinite(lo), hasHi = std::isfinite(hi);
    const StringId id = hasLo && hasHi ? StringId::DialogNumberRange
                        : hasLo        ? StringId::DialogNumberAtLeast
                                       : StringId::DialogNumberAtMost;
    return strings.format(id, {{"min", min}, {"max", max}});
}

// The two buttons of an input dialog: cancel, then OK, which it returns.
Button& addAnswerButtons(Dialog& d, InputOptions& options) {
    detail::DialogTexts::button(d, std::move(options.cancelText), StringId::DialogCancel, Dialog::Rejected);
    Button& ok = detail::DialogTexts::button(d, std::move(options.okText), StringId::DialogOk, Dialog::Accepted, true);
    detail::DialogTexts::refresh(d);
    return ok;
}

}  // namespace

Dialog& askText(Window& w, std::string title, std::string label, std::string initial,
                std::function<void(std::optional<std::string>)> done, InputOptions options) {
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    addPrompt(d, label);
    AskTextField& field = d.add<AskTextField>(std::move(initial));
    field.setLabel(std::move(label));
    field.setMaxLength(options.maxLength);
    if (options.filter) field.setInputFilter(std::move(options.filter));
    field.selectAll();
    Label& error = addError(d);
    Button& ok = addAnswerButtons(d, options);
    auto state = std::make_shared<AskState>();
    auto check = [state, &field, &error, &ok, validate = std::move(options.validate)](bool reworded) {
        showError(*state, field, error, ok, validate ? validate(field.text()) : std::nullopt, reworded);
    };
    check(false);
    field.onChange([check](const std::string&) { check(false); });
    field.recheck = [state, check] {
        if (!state->valid) check(true);
    };
    // The field consumes Enter (Dialog leaves it to the field): it accepts here, while valid.
    field.onSubmit([state, &d](const std::string&) {
        if (state->valid) d.accept();
    });
    answerOnce(d, [state, &field, onDone = std::move(done)](int r) {
        std::optional<std::string> v;
        if (r == Dialog::Accepted && state->valid) v = field.text();
        if (onDone) onDone(std::move(v));
    });
    openOrDrop(w, d, field);
    return d;
}

Dialog& askNumber(Window& w, std::string title, std::string label, double initial, double min, double max,
                  std::function<void(std::optional<double>)> done, InputOptions options) {
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    addPrompt(d, label);
    AskNumberField& field = d.add<AskNumberField>();
    field.setRange(min, max);
    field.setValue(initial);
    field.setLabel(std::move(label));
    field.setMaxLength(options.maxLength);  // options.filter is not used: NumberField has its own
    field.selectAll();
    Label& error = addError(d);
    Button& ok = addAnswerButtons(d, options);
    auto state = std::make_shared<AskState>();
    // The shown value is always acceptable (its text may round past a bound: max 99.9999 shows
    // "100"); a typed entry must evaluate inside the range, then pass validate.
    field.check = [state, &field, &error, &ok, validate = std::move(options.validate)](bool reworded) {
        const std::string& t = field.text();
        field.checked = t;
        field.checkedPoint = detail::regionOf(field).decimalSeparator;
        field.reword = nullptr;
        std::optional<std::string> message;
        if (detail::NumberText::entry(field)) {
            const std::optional<double> v = detail::NumberText::evaluate(field);
            if (!v || *v < field.minimum() || *v > field.maximum()) {
                const auto say = [&field, v] {
                    return numberMessage(detail::stringsOf(field), v, field.minimum(), field.maximum(),
                                         detail::regionOf(field).decimalSeparator);
                };
                message = say();
                field.reword = [&field, &error, say] {
                    detail::OwnText::reason(field, say());
                    detail::OwnText::text(error, say());
                };
            }
        }
        if (!message && validate) message = validate(t);
        field.blocked = message.has_value();
        showError(*state, field, error, ok, std::move(message), reworded);
    };
    field.check(false);
    field.onChange([&field](const std::string&) { field.check(false); });
    // Enter commits the entry first (NumberField), then submits.
    field.onSubmit([state, &d](const std::string&) {
        if (state->valid) d.accept();
    });
    answerOnce(d, [state, &field, onDone = std::move(done)](int r) {
        std::optional<double> v;
        if (r == Dialog::Accepted && state->valid) {
            // A typed entry is applied as the field would commit it (rounded and clamped).
            if (detail::NumberText::entry(field))
                if (const std::optional<double> typed = detail::NumberText::evaluate(field)) field.setValue(*typed);
            v = field.value();
        }
        if (onDone) onDone(v);
    });
    openOrDrop(w, d, field);
    return d;
}

Dialog& askChoice(Window& w, std::string title, std::string label, std::vector<std::string> items,
                  std::size_t initial, std::function<void(std::optional<std::size_t>)> done, InputOptions options) {
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    addPrompt(d, label);
    const std::size_t count = items.size();
    ListView& list = d.add<ChoiceList>(count);
    list.setModel(std::make_shared<StringListModel>(std::move(items)));
    list.setSelectionMode(SelectionMode::Single);
    list.setLabel(std::move(label));
    if (initial < count) {
        ItemSelection s;
        s.add(initial, initial);
        list.setSelection(std::move(s));
        list.setCurrent(initial);
        list.scrollToIndex(initial);
    }
    Button& ok = addAnswerButtons(d, options);
    auto check = [&list, &ok] { ok.setEnabled(!list.selection().empty()); };
    check();
    list.onSelectionChanged(check);
    // Enter, a double click or a double tap on a row: that row.
    list.onActivated([&d, &list, count](ItemKey key) {
        if (key >= count) return;
        ItemSelection s;
        s.add(key, key);
        list.setSelection(std::move(s));
        d.accept();
    });
    answerOnce(d, [&list, count, onDone = std::move(done)](int r) {
        std::optional<std::size_t> v;
        if (r == Dialog::Accepted && !list.selection().empty()) {
            const ItemKey key = list.selection().ranges().front().first;
            if (key < count) v = static_cast<std::size_t>(key);
        }
        if (onDone) onDone(v);
    });
    openOrDrop(w, d, list);
    return d;
}

Dialog& confirm(Window& w, std::string title, std::string text, std::function<void(bool)> done, std::string yesText,
                std::string noText, ConfirmDefault def) {
    // showMessage's look, with the default on either button (the no button stays first).
    Dialog& d = w.overlay().add<Dialog>(std::move(title));
    d.add<Label>(std::move(text)).setWrap(true);
    const bool noDefault = def == ConfirmDefault::No;
    Button& no = detail::DialogTexts::button(d, std::move(noText), StringId::DialogCancel, Dialog::Rejected, noDefault);
    Button& yes = detail::DialogTexts::button(d, std::move(yesText), StringId::DialogOk, Dialog::Accepted, !noDefault);
    detail::DialogTexts::refresh(d);
    answerOnce(d, [onDone = std::move(done)](int r) {
        if (onDone) onDone(r == Dialog::Accepted);
    });
    openOrDrop(w, d, noDefault ? no : yes);
    return d;
}

}  // namespace wb
