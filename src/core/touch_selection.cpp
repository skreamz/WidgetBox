// Touch selection: the shared controller of a text widget's handles and edit bar (Layer 4b D3).
#include "touch_selection.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <variant>

#include "layout_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/transform.hpp"

namespace wb::detail {

namespace {

constexpr float kSqrt2 = 1.41421356f;
constexpr float kSeparatorWidth = 1;

Rect unite(Rect a, Rect b) {
    const float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

// r moved (not resized) into `area`, as Popup's placement clamps it.
Rect clampInto(Rect r, Rect area) {
    r.x = std::clamp(r.x, area.x, std::max(area.x, area.x + area.w - r.w));
    r.y = std::clamp(r.y, area.y, std::max(area.y, area.y + area.h - r.h));
    return r;
}

// The end's point: its caret line's x at the middle of the line.
Vec2 endPoint(Rect end) { return {end.x, end.y + end.h * 0.5f}; }

// Whether `end` comes before `other` in reading order (an earlier row, or the same row further
// left).
bool before(Rect end, Rect other) {
    const float half = std::max(std::min(end.h, other.h), 1.f) * 0.5f;
    if (std::abs(end.y - other.y) >= half) return end.y < other.y;
    return end.x < other.x;
}

StringId labelOf(EditBar::Item i) {
    switch (i) {
    case EditBar::Item::Cut: return StringId::EditCut;
    case EditBar::Item::Copy: return StringId::EditCopy;
    case EditBar::Item::Paste: return StringId::EditPaste;
    case EditBar::Item::SelectAll: return StringId::EditSelectAll;
    case EditBar::Item::More: break;
    }
    return StringId::EditMore;
}

}  // namespace

// ---- ContextMenuHook ----------------------------------------------------------------------------

bool ContextMenuHook::applies(Widget& target, Vec2 windowPoint) {
    Window* win = target.window();
    if (!win) return false;
    Menu* menu = nullptr;
    return win->touchHoldOwner(target, windowPoint, false, menu) && menu;
}

bool ContextMenuHook::open(Widget& target, Vec2 windowPoint) {
    Window* win = target.window();
    return win && win->openContextMenu(target, windowPoint, false);
}

// ---- SelectionHandle ----------------------------------------------------------------------------

SelectionHandle::SelectionHandle(TouchSelection& owner, bool caretEnd) : owner_(&owner), caretEnd_(caretEnd) {
    setDismissible(false);
    setGap(0);
    // A touch affordance a screen reader never uses (its touches explore; it selects through
    // SetSelection): hidden, so it is no stray node and is never named after its field.
    setAccessibilityHidden(true);
}

Rect SelectionHandle::knobRect() const {
    const float r = clean(style().radius);
    const Vec2 c{bounds().x + centre_.x, bounds().y + centre_.y};
    return {c.x - r, c.y - r, 2 * r, 2 * r};
}

Rect SelectionHandle::inkBounds() const {
    Rect ink = unite(bounds(), knobRect());
    if (look_ == SelectionHandles::Lollipop)
        ink = unite(ink, {bounds().x + stem_.x, bounds().y + stem_.y, stem_.w, stem_.h});
    return ink;
}

Size SelectionHandle::measure(Size) { return size_; }

void SelectionHandle::arrange(Rect r) { Popup::arrange(r); }

void SelectionHandle::setShape(Kind k, SelectionHandles look, Size size, Vec2 centre, Rect stem) {
    if (k == kind_ && look == look_ && size == size_ && centre == centre_ && stem == stem_) return;
    const bool sizeDiffers = size != size_;
    kind_ = k;
    look_ = look;
    size_ = size;
    centre_ = centre;
    stem_ = stem;
    if (sizeDiffers) invalidateLayout();
    invalidatePaint();
}

void SelectionHandle::paint(Painter& p) {
    const Style& s = style();
    const float r = clean(s.radius);
    const Vec2 c{bounds().x + centre_.x, bounds().y + centre_.y};
    const Rect knob{c.x - r, c.y - r, 2 * r, 2 * r};
    const Color col = s.background;
    if (look_ == SelectionHandles::Lollipop && col.a > 0)
        p.fillRect({bounds().x + stem_.x, bounds().y + stem_.y, stem_.w, stem_.h}, col);
    auto shape = [&] {
        p.fillRoundedRect(knob, r, col);
        if (look_ != SelectionHandles::Teardrop) return;
        // The quarter toward the end's point is squared off: the drop's tip.
        switch (kind_) {
        case Kind::Start: p.fillRect({c.x, c.y - r, r, r}, col); break;
        case Kind::End: p.fillRect({c.x - r, c.y - r, r, r}, col); break;
        case Kind::Caret:
            // Turned 45 degrees: the tip points straight up at the caret.
            p.pushTransform(Affine2::translation(c) * Affine2::rotation(45) * Affine2::translation({-c.x, -c.y}));
            p.fillRect({c.x - r, c.y - r, r, r}, col);
            p.popTransform();
            break;
        }
    };
    detail::paintSkinOr(p, *this, 0, knob, s, col.a > 0, shape);
}

bool SelectionHandle::handleEvent(const Event& e) {
    const auto* pe = std::get_if<PointerEvent>(&e);
    if (!pe || !owner_) return false;
    const bool mine = dragging_ && pe->pointerId == dragId_ && pe->type == dragType_;
    if (pe->action == PointerAction::Down) {
        // A mouse or pen press ends the touch selection (D3); handles are touch-only.
        if (pe->type != PointerType::Touch) {
            if (!dragging_) owner_->mousePressed();
            return true;
        }
        if (dragging_ || pe->button != 0) return true;  // one finger per handle
        // A lost drag's end is told now, not at the next layout, during this one; it may hide the handle.
        if (std::exchange(dropOwed_, false)) owner_->dropFinished(*this);
        if (!owner_ || !holdsCapture(*pe)) return true;
        dragging_ = true;
        moved_ = false;
        dragId_ = pe->pointerId;
        dragType_ = pe->type;
        downPos_ = pe->pos;
        grab_ = pe->pos - endPoint(owner_->host_.endRect(caretEnd_));
        owner_->handlePressed(*this);
        return true;
    }
    if (pe->action == PointerAction::Move) {
        if (!mine) return true;
        if (!moved_) {
            // The caret handle is also tapped: it drags only past the touch slop.
            const Vec2 d = pe->pos - downPos_;
            const float slop = context() ? context()->gestureSettings().touchSlop : 0.f;
            if (kind_ == Kind::Caret && d.x * d.x + d.y * d.y <= slop * slop) return true;
            moved_ = true;
        }
        owner_->handleDragged(*this, pe->pos - grab_);
        return true;
    }
    if (pe->action == PointerAction::Up || pe->action == PointerAction::Cancel) {
        if (!mine) return true;
        dragging_ = false;
        owner_->handleReleased(*this, pe->action == PointerAction::Up && !moved_);
        return true;
    }
    return false;
}

void SelectionHandle::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!dragging_ || type != dragType_ || pointerId != dragId_) return;
    dragging_ = false;
    if (!owner_) return;
    owner_->handleDropped(*this);
    // No user code here: the drag's end is told after the next layout.
    dropOwed_ = true;
    requestAfterLayout();
}

void SelectionHandle::afterLayout() {
    Popup::afterLayout();
    if (!std::exchange(dropOwed_, false) || !owner_) return;
    owner_->dropFinished(*this);
}

// ---- EditBar ------------------------------------------------------------------------------------

EditBar::EditBar(TouchSelection& owner) : owner_(&owner) {
    setDismissible(false);
    setGap(0);
    // Hidden from screen readers, as the handles: it appears for a touch hold, which a screen
    // reader turns into exploration, and the reader edits through SetText, SetSelection and its
    // own clipboard actions.
    setAccessibilityHidden(true);
}

std::span<const std::string_view> EditBar::styleParts() const {
    static constexpr std::array<std::string_view, 2> kParts{"item", "separator"};
    return kParts;
}

std::string_view EditBar::itemLabel(std::size_t i) const { return stringsOf(*this).get(labelOf(items_[i])); }

std::span<const std::string_view> EditBar::itemLabels() const {
    for (std::size_t i = 0; i < count_; ++i) labels_[i] = itemLabel(i);
    return {labels_.data(), count_};
}

void EditBar::setItems(std::span<const Item> items) {
    const std::size_t n = std::min(items.size(), kMaxItems);
    if (n == count_ && std::equal(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(n), items_.begin()))
        return;
    count_ = n;
    std::copy_n(items.begin(), n, items_.begin());
    hot_ = pressed_ = pressItem_ = npos;
    invalidateLayout();
    invalidatePaint();
}

Size EditBar::measure(Size) {
    const Insets pad = style().padding;
    const Style& is = partStyle(0);
    const Insets ip = is.padding;
    float w = pad.left + pad.right, h = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const Size t = detail::measureText(*this, is, itemLabel(i), TextOptions{});
        w += t.w + ip.left + ip.right;
        h = std::max(h, t.h + ip.top + ip.bottom);
    }
    if (count_ > 1) w += kSeparatorWidth * static_cast<float>(count_ - 1);
    return {w, h + pad.top + pad.bottom};
}

void EditBar::arrange(Rect r) {
    Popup::arrange(r);
    const Insets pad = style().padding;
    const Style& is = partStyle(0);
    const Insets ip = is.padding;
    const float itemH = std::max(0.f, r.h - pad.top - pad.bottom);
    float x = r.x + pad.left;
    for (std::size_t i = 0; i < count_; ++i) {
        const float w = detail::measureText(*this, is, itemLabel(i), TextOptions{}).w + ip.left + ip.right;
        rects_[i] = mirrorIf(rtl(*this), r, {x, r.y + pad.top, w, itemH});
        x += w + kSeparatorWidth;
    }
}

std::size_t EditBar::itemAt(Vec2 p) const {
    for (std::size_t i = 0; i < count_; ++i)
        if (rects_[i].contains(p)) return i;
    return npos;
}

void EditBar::paintContent(Painter& p) {
    const WidgetStates restState = state() & ~(WidgetState::Hovered | WidgetState::Pressed);
    // The items rest in the bar's state without its hover and press: only the lit item shows them.
    std::optional<Style> restOwned;
    const Style* rest = &partStyle(0);
    if (restState != state()) rest = &restOwned.emplace(resolvePartIn(theme(), restState, 0));
    const Style& sep = partStyle(1);
    for (std::size_t i = 0; i < count_; ++i) {
        const bool lit = i == pressed_ || (pressed_ == npos && !pressing_ && i == hot_);
        std::optional<Style> litOwned;
        const Style* st = rest;
        if (lit) st = &litOwned.emplace(resolvePartIn(theme(), restState | (i == pressed_ ? WidgetState::Pressed : WidgetState::Hovered), 0));
        const Rect box = rects_[i];
        detail::paintSkinOrFill(p, *this, 1, box, *st, st->radius);
        paintText(p, *this, *st, itemLabel(i), box, st->foreground, TextOptions{}, Align::Center);
        if (i + 1 < count_) {
            const Rect line{rtl(*this) ? box.x - kSeparatorWidth : box.x + box.w, box.y, kSeparatorWidth, box.h};
            detail::paintSkinOrFill(p, *this, 2, line, sep, 0);
        }
    }
}

bool EditBar::handleEvent(const Event& e) {
    const auto* pe = std::get_if<PointerEvent>(&e);
    if (!pe || !owner_) return false;
    const bool mine = pressing_ && pe->pointerId == pressId_ && pe->type == pressType_;
    const auto setLit = [this](std::size_t& slot, std::size_t v) {
        if (slot == v) return;
        slot = v;
        invalidatePaint();
    };
    if (pe->action == PointerAction::Down) {
        if (pe->type != PointerType::Touch) {
            if (!pressing_) owner_->mousePressed();  // D3: a mouse or pen press ends it
            return true;
        }
        if (pressing_ || pe->button != 0) return true;
        pressing_ = true;
        pressId_ = pe->pointerId;
        pressType_ = pe->type;
        pressItem_ = itemAt(pe->pos);
        setLit(pressed_, pressItem_);
        return true;
    }
    if (pe->action == PointerAction::Move) {
        if (mine) setLit(pressed_, itemAt(pe->pos) == pressItem_ ? pressItem_ : npos);
        else if (!pressing_ && pe->type != PointerType::Touch) setLit(hot_, itemAt(pe->pos));
        return true;
    }
    if (pe->action == PointerAction::Up || pe->action == PointerAction::Cancel) {
        if (!mine) return true;
        const std::size_t item = pressItem_;
        const bool hit = pe->action == PointerAction::Up && item != npos && itemAt(pe->pos) == item;
        pressing_ = false;
        pressItem_ = npos;
        setLit(pressed_, npos);
        if (hit) owner_->barItemTapped(items_[item]);
        return true;
    }
    if (pe->action == PointerAction::Leave) {
        setLit(hot_, npos);
        return false;
    }
    return false;
}

void EditBar::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!pressing_ || type != pressType_ || pointerId != pressId_) return;
    pressing_ = false;
    pressItem_ = pressed_ = npos;
}

// ---- TouchSelection -----------------------------------------------------------------------------

TouchSelection::TouchSelection(TouchSelectionHost& host) : host_(host) {}

TouchSelection::~TouchSelection() {
    if (pressCtx_) {
        PressHook::remove(*pressCtx_, *this);
        ScrollMotionHook::remove(*pressCtx_, *this);
    }
    cancelCaretTimer();
    for (SelectionHandle* h : handles_)
        if (h) {
            if (h->dragging()) cancelDrag(*h);
            h->dropOwed_ = false;  // its owner is going: nothing is told after layout
        }
    for (int slot = 0; slot < 3; ++slot) {
        gone_[static_cast<std::size_t>(slot)].disconnect();
        Popup* w = slot < 2 ? static_cast<Popup*>(handles_[static_cast<std::size_t>(slot)]) : bar_;
        if (!w) continue;
        if (slot < 2) handles_[static_cast<std::size_t>(slot)]->owner_ = nullptr;
        else bar_->owner_ = nullptr;
        w->remove(Transition::Immediate);
    }
}

void TouchSelection::forget(int slot) {
    gone_[static_cast<std::size_t>(slot)].disconnect();
    if (slot < 2) handles_[static_cast<std::size_t>(slot)] = nullptr;
    else bar_ = nullptr;
}

bool TouchSelection::ensureWidgets() {
    Window* win = host_.hostWidget().window();
    if (!win) return false;
    if (!pressCtx_) {  // once: the host stays in this Context
        pressCtx_ = host_.hostWidget().context();
        if (pressCtx_) {
            PressHook::add(*pressCtx_, *this);
            ScrollMotionHook::add(*pressCtx_, *this);
        }
    }
    Widget& overlay = win->overlay();
    for (int slot = 0; slot < 2; ++slot) {
        auto& h = handles_[static_cast<std::size_t>(slot)];
        if (h) continue;
        h = &overlay.add<SelectionHandle>(*this, slot == 1);
        gone_[static_cast<std::size_t>(slot)] = h->destroyed.connect([this, slot] { forget(slot); });
    }
    if (!bar_) {
        bar_ = &overlay.add<EditBar>(*this);
        gone_[2] = bar_->destroyed.connect([this] { forget(2); });
    }
    return true;
}

float TouchSelection::knobRadius() const {
    const SelectionHandle* h = handles_[0] ? handles_[0] : handles_[1];
    return h ? clean(h->style().radius) : 0.f;
}

bool TouchSelection::inTextBox(Rect end) const {
    const Rect box = host_.visibleTextBox();
    const Vec2 p = endPoint(end);
    constexpr float eps = 0.5f;
    return p.x >= box.x - eps && p.x <= box.x + box.w + eps && p.y >= box.y && p.y <= box.y + box.h;
}

void TouchSelection::openOrMove(Popup& p, Rect r) {
    // Placed Below a zero-height rect at r's top-left, with no gap: r is already inside the
    // window, so the popup neither flips nor moves.
    const Rect near{r.x, r.y, r.w, 0};
    if (!p.isOpen()) p.openNear(host_.hostWidget(), near, Placement::Below);
    else p.moveNear(near);
}

void TouchSelection::placeHandle(SelectionHandle& h, SelectionHandle::Kind k, Rect end, bool show) {
    // A held handle stays while its end is outside the text box (auto-scroll catches up), held
    // at the box's edge; it hides after its release if the end is still outside.
    if (show && h.dragging() && !inTextBox(end)) {
        const Rect tb = host_.visibleTextBox();
        end.x = std::clamp(end.x, tb.x, std::max(tb.x, tb.x + tb.w));
        end.y = std::clamp(end.y, tb.y - end.h * 0.5f, std::max(tb.y, tb.y + tb.h) - end.h * 0.5f);
    } else if (!show || !inTextBox(end)) {
        if (h.dragging()) cancelDrag(h);
        if (h.isOpen()) h.close();
        return;
    }
    Window* win = host_.hostWidget().window();
    if (!win) return;
    const Context* c = host_.hostWidget().context();
    const SelectionHandles look = c ? c->gestureSettings().selectionHandles : SelectionHandles::Teardrop;
    const float r = knobRadius();
    const float hit = std::max(kHandleHitRadius, r);
    const float bottom = end.y + end.h;
    Vec2 centre;
    Rect stem{};
    if (look == SelectionHandles::Teardrop) {
        // The tip at the bottom of the caret line; the knob leans away from the selection.
        if (k == SelectionHandle::Kind::Start) centre = {end.x - r, bottom + r};
        else if (k == SelectionHandle::Kind::End) centre = {end.x + r, bottom + r};
        else centre = {end.x, bottom + r * kSqrt2};
    } else {
        // A 2-unit stem over the row; the start's knob above it, the end's below.
        stem = {end.x - 1, end.y, 2, end.h};
        centre = k == SelectionHandle::Kind::Start ? Vec2{end.x, end.y - r} : Vec2{end.x, bottom + r};
    }
    // The hit area is the knob's square only: the stem over the row is painted, never hit.
    Rect box{centre.x - hit, centre.y - hit, 2 * hit, 2 * hit};
    box = clampInto(box, win->contentRect());
    const Vec2 origin{box.x, box.y};
    h.setShape(k, look, {box.w, box.h}, centre - origin, {stem.x - origin.x, stem.y - origin.y, stem.w, stem.h});
    openOrMove(h, box);
}

void TouchSelection::place() {
    if (!handles_[0] || !handles_[1]) return;
    SelectionHandle& anchorHandle = *handles_[0];
    SelectionHandle& caretHandle = *handles_[1];
    using K = SelectionHandle::Kind;
    if (mode_ == Mode::Selection) {
        const Rect a = host_.endRect(false), c = host_.endRect(true);
        const bool caretFirst = before(c, a);
        placeHandle(anchorHandle, caretFirst ? K::End : K::Start, a, true);
        placeHandle(caretHandle, caretFirst ? K::Start : K::End, c, true);
    } else {
        placeHandle(anchorHandle, K::Start, {}, false);
        placeHandle(caretHandle, K::Caret, host_.endRect(true), mode_ == Mode::Caret && caretHandleOn_);
    }
    placeBar();
}

void TouchSelection::fillBar() {
    if (!bar_) return;
    std::array<EditBar::Item, EditBar::kMaxItems> items{};
    std::size_t n = 0;
    const bool sel = host_.hasSelection();
    const bool edit = host_.editable();
    const bool secret = host_.password();
    if (edit && sel && !secret && host_.canRun(EditAction::Cut)) items[n++] = EditBar::Item::Cut;
    if (sel && !secret && host_.canRun(EditAction::Copy)) items[n++] = EditBar::Item::Copy;
    if (edit) {
        PlatformBackend* pl = host_.hostWidget().context() ? host_.hostWidget().context()->platform() : nullptr;
        if (pl && pl->hasClipboardText() && host_.canRun(EditAction::Paste)) items[n++] = EditBar::Item::Paste;
    }
    if (!host_.selectionIsAll() && host_.canRun(EditAction::SelectAll)) items[n++] = EditBar::Item::SelectAll;
    if (host_.moreApplies()) items[n++] = EditBar::Item::More;
    bar_->setItems({items.data(), n});
}

void TouchSelection::placeBar() {
    if (!bar_) return;
    Window* win = host_.hostWidget().window();
    if (!barWanted_ || dragging() || mode_ == Mode::Off || !win || bar_->items().empty() || scrollMoving()) {
        if (bar_->isOpen()) bar_->close();
        return;
    }
    const Rect area = win->contentRect();
    const Size size = detail::preferredSize(*bar_, {area.w, area.h});
    const Context* ctx = host_.hostWidget().context();
    const bool lollipop = ctx && ctx->gestureSettings().selectionHandles == SelectionHandles::Lollipop;
    const float r = knobRadius();
    const Rect box = host_.visibleTextBox();
    // Above the first visible row (the start knob in Lollipop mode); below the end's knob when
    // there is no room above.
    float top = 0, bottom = 0, cx = 0;
    if (mode_ == Mode::Selection) {
        const Rect a = host_.endRect(false), c = host_.endRect(true);
        const bool caretFirst = before(c, a);
        const Rect s = caretFirst ? c : a, e = caretFirst ? a : c;
        const bool sv = inTextBox(s), ev = inTextBox(e);
        top = sv ? (lollipop ? s.y - 2 * r : s.y) : box.y;
        bottom = ev ? e.y + e.h + 2 * r : box.y + box.h;
        const bool sameRow = sv && ev && std::abs(s.y - e.y) < std::max(std::min(s.h, e.h), 1.f) * 0.5f;
        // Rows of a right-to-left layout go on at the left; on one row its two ends say which way.
        const bool leftwards = rtl(host_.hostWidget()) && (s.y != e.y || e.x < s.x);
        if (sameRow) cx = (s.x + e.x) * 0.5f;
        else if (sv) cx = leftwards ? (box.x + s.x) * 0.5f : (s.x + box.x + box.w) * 0.5f;
        else if (ev) cx = leftwards ? (e.x + box.x + box.w) * 0.5f : (box.x + e.x) * 0.5f;
        else cx = box.x + box.w * 0.5f;
        if (const std::optional<Rect> all = host_.selectionBounds()) {
            const float left = std::max(all->x, box.x), right = std::min(all->x + all->w, box.x + box.w);
            if (right > left) cx = (left + right) * 0.5f;
        }
    } else {
        const Rect c = host_.endRect(true);
        top = c.y;
        bottom = c.y + c.h + (mode_ == Mode::Caret && caretHandleOn_ && !lollipop ? r * (1 + kSqrt2) : 0.f);
        cx = c.x;
    }
    float y = top - kBarGap - size.h;
    if (y < area.y) y = bottom + kBarGap;
    openOrMove(*bar_, clampInto({cx - size.w * 0.5f, y, size.w, size.h}, area));
}

void TouchSelection::showSelection() {
    if (!ensureWidgets()) return;
    resume_.reset();
    cancelCaretTimer();
    mode_ = Mode::Selection;
    caretHandleOn_ = false;
    barWanted_ = true;
    fillBar();
    place();
}

void TouchSelection::showCaretHandle() {
    const Context* c = host_.hostWidget().context();
    if (!c || c->gestureSettings().selectionHandles != SelectionHandles::Teardrop) {
        hideAll();
        return;
    }
    if (!ensureWidgets()) return;
    resume_.reset();
    mode_ = Mode::Caret;
    caretHandleOn_ = true;
    barWanted_ = false;
    place();
    armCaretTimer();
}

void TouchSelection::showBarOnly() {
    if (!ensureWidgets()) return;
    resume_.reset();
    cancelCaretTimer();
    mode_ = Mode::BarOnly;
    caretHandleOn_ = false;
    barWanted_ = true;
    fillBar();
    place();
}

void TouchSelection::hideAll() {
    for (SelectionHandle* h : handles_)
        if (h && h->dragging()) cancelDrag(*h);
    cancelCaretTimer();
    resume_.reset();
    mode_ = Mode::Off;
    barWanted_ = false;
    caretHandleOn_ = false;
    for (SelectionHandle* h : handles_)
        if (h && h->isOpen()) h->close();
    if (bar_ && bar_->isOpen()) bar_->close();
}

void TouchSelection::hideBar() {
    barWanted_ = false;
    if (mode_ == Mode::BarOnly || (mode_ == Mode::Caret && !caretHandleOn_)) mode_ = Mode::Off;
    if (bar_ && bar_->isOpen()) bar_->close();
}

void TouchSelection::setDragging(bool on) {
    if (hostDragging_ == on) return;
    hostDragging_ = on;
    if (!on && barWanted_) fillBar();
    placeBar();
}

void TouchSelection::relayout() {
    if (mode_ == Mode::Off) return;
    place();
}

void TouchSelection::windowChanged() {
    // A drop the move caused is told now (user code may run here), not in the old window.
    for (SelectionHandle* h : handles_)
        if (h && std::exchange(h->dropOwed_, false)) dropFinished(*h);
    hideAll();
    Window* win = host_.hostWidget().window();
    for (int slot = 0; slot < 3; ++slot) {
        Popup* w = slot < 2 ? static_cast<Popup*>(handles_[static_cast<std::size_t>(slot)]) : bar_;
        if (!w || w->window() == win) continue;
        if (win && w->moveTo(win->overlay())) continue;
        // No window, or the widget is being removed: drop it (built again at the next show).
        gone_[static_cast<std::size_t>(slot)].disconnect();
        if (slot < 2) {
            handles_[static_cast<std::size_t>(slot)]->owner_ = nullptr;
            handles_[static_cast<std::size_t>(slot)] = nullptr;
        } else {
            bar_->owner_ = nullptr;
            bar_ = nullptr;
        }
        w->remove(Transition::Immediate);
    }
}

bool TouchSelection::barShown() const { return bar_ && bar_->isOpen(); }
bool TouchSelection::handlesShown() const { return mode_ == Mode::Selection; }
bool TouchSelection::caretHandleShown() const { return mode_ == Mode::Caret && caretHandleOn_; }

void TouchSelection::armCaretTimer() {
    cancelCaretTimer();
    Context* c = host_.hostWidget().context();
    if (!c) return;
    timerCtx_ = c;
    // Cancelled by every hide, a grab of the handle and the destructor: `this` is alive.
    caretTimer_ = c->addTimer(kCaretHandleSeconds, [this] {
        caretTimer_ = TimerId::Invalid;
        if (mode_ != Mode::Caret) return;
        caretHandleOn_ = false;
        if (handles_[1] && handles_[1]->isOpen()) handles_[1]->close();
        if (!barWanted_) mode_ = Mode::Off;
        else placeBar();
    });
}

void TouchSelection::cancelCaretTimer() {
    if (timerCtx_ && caretTimer_ != TimerId::Invalid) timerCtx_->cancelTimer(caretTimer_);
    caretTimer_ = TimerId::Invalid;
}

void TouchSelection::handlePressed(SelectionHandle& h) {
    ++handleDrags_;
    if (Context* c = host_.hostWidget().context()) c->haptic(HapticFeedback::Selection);
    if (h.kind() == SelectionHandle::Kind::Caret) {
        cancelCaretTimer();
        barBeforeGrab_ = barWanted_;
    }
    placeBar();  // hidden while a handle is held
}

void TouchSelection::handleDragged(SelectionHandle& h, Vec2 windowPoint) {
    const bool caretOnly = h.kind() == SelectionHandle::Kind::Caret;
    if (caretOnly) barWanted_ = false;  // a drag of the caret handle closes its bar
    // A tick per caret stop the dragged end moves to (the grab ticked in handlePressed).
    if (host_.dragEndTo(h.caretEnd(), windowPoint, caretOnly))
        if (Context* c = host_.hostWidget().context()) c->haptic(HapticFeedback::Selection);
    host_.autoScrollToward(windowPoint);
}

void TouchSelection::handleReleased(SelectionHandle& h, bool tap) {
    if (handleDrags_ > 0) --handleDrags_;
    dragEnded(h, tap);
}

void TouchSelection::handleDropped(SelectionHandle&) {
    if (handleDrags_ > 0) --handleDrags_;
}

void TouchSelection::dropFinished(SelectionHandle& h) { dragEnded(h, false); }

void TouchSelection::cancelDrag(SelectionHandle& h) {
    h.dragging_ = false;
    if (handleDrags_ > 0) --handleDrags_;
    host_.handleDragEnded();
}

void TouchSelection::dragEnded(SelectionHandle& h, bool tap) {
    Widget& w = host_.hostWidget();
    Context* c = w.context();
    std::optional<Context::DispatchGuard> guard;  // the host's handlers may remove it: that waits
    if (c) guard.emplace(*c);
    host_.handleDragEnded();
    if (h.kind() == SelectionHandle::Kind::Caret && mode_ == Mode::Caret) {
        // A tap on the caret handle toggles its bar (Paste, Select All).
        barWanted_ = tap ? !barBeforeGrab_ : false;
        armCaretTimer();
    }
    if (barWanted_) fillBar();
    // Re-placed: a handle released with its end outside the text box hides now.
    if (mode_ == Mode::Off) placeBar();
    else place();
}

void TouchSelection::mousePressed() { hideAll(); }

bool TouchSelection::owns(const Widget* w) const {
    for (; w; w = w->parent())
        if (w == handles_[0] || w == handles_[1] || w == bar_) return true;
    return false;
}

// A pending resume wants the next Down too: any Down ends it.
bool TouchSelection::wantsPresses() const { return mode_ != Mode::Off || barShown() || resume_; }

void TouchSelection::pointerPressed(Window& window, const PointerEvent& e, Widget* target) {
    resume_.reset();
    if (mode_ == Mode::Off && !barShown()) return;
    Widget& host = host_.hostWidget();
    if (host.window() != &window) return;
    // The handles' and the bar's presses are theirs: a mouse or pen press there hides and is
    // consumed (mousePressed), a touch drags or taps.
    if (owns(target)) return;
    if (e.type == PointerType::Touch) {
        // The host's own presses are its to judge (a tap there places the caret).
        for (const Widget* w = target; w; w = w->parent())
            if (w == &host) return;
    }
    if (e.type == PointerType::Touch) {
        // Inside a ScrollArea that holds the host: the finger may pan it (D3: the selection
        // stays through a scroll). Hidden for now; its pan brings it back (scrollMotionChanged).
        for (const Widget* w = target; w; w = w->parent())
            if (dynamic_cast<const ScrollArea*>(w) && holdsHost(*w)) {
                const Resume r{mode_, barWanted_, caretHandleOn_, e.pointerId};
                hideAll();
                resume_ = r;
                return;
            }
    }
    hideAll();  // D3: a tap outside the host; a mouse or pen press anywhere
}

bool TouchSelection::holdsHost(const Widget& area) const {
    for (const Widget* w = &host_.hostWidget(); w; w = w->parent())
        if (w == &area) return true;
    return false;
}

bool TouchSelection::scrollMoving() const {
    for (const Widget* w = &host_.hostWidget(); w; w = w->parent())
        if (const auto* a = dynamic_cast<const ScrollArea*>(w); a && ScrollMotionHook::moving(*a)) return true;
    return false;
}

void TouchSelection::scrollMoved(ScrollArea& area) {
    if (mode_ == Mode::Off || &area == &host_.hostWidget() || !holdsHost(area)) return;
    place();
}

void TouchSelection::scrollMotionChanged(ScrollArea& area, bool moving) {
    if (!holdsHost(area)) return;
    if (moving) {
        // The finger whose outside Down hid the selection pans: what it hid comes back.
        if (resume_ && mode_ == Mode::Off && host_.hostWidget().window() &&
            ScrollMotionHook::panningWith(area, PointerType::Touch, resume_->pointerId)) {
            const Resume r = *resume_;
            resume_.reset();
            if (r.mode == Mode::Selection) showSelection();
            else if (r.mode == Mode::BarOnly) showBarOnly();
            else if (r.mode == Mode::Caret && r.caretHandleOn) showCaretHandle();
            if (mode_ != Mode::Off) {
                barWanted_ = r.barWanted;
                if (barWanted_) fillBar();
            }
        }
        placeBar();  // hidden while it moves
        return;
    }
    if (mode_ == Mode::Off || !barWanted_ || scrollMoving()) return;
    fillBar();
    placeBar();
}

void TouchSelection::barItemTapped(EditBar::Item item) {
    Widget& w = host_.hostWidget();
    Context* c = w.context();
    if (!c || !bar_) return;
    Context::DispatchGuard guard(*c);  // the action's handlers may remove the host: that waits
    EditBar& bar = *bar_;
    if (item == EditBar::Item::More) {
        // The corner the menu opens from: it goes on from there as the layout does.
        const Vec2 at{bar.bounds().x + (rtl(w) ? bar.bounds().w : 0.f), bar.bounds().y};
        hideBar();
        host_.openMoreMenu(at);
        return;
    }
    EditAction a = EditAction::Copy;
    if (item == EditBar::Item::Cut) a = EditAction::Cut;
    else if (item == EditBar::Item::Paste) a = EditAction::Paste;
    else if (item == EditBar::Item::SelectAll) a = EditAction::SelectAll;
    if (host_.canRun(a)) host_.runAction(a);
    // Removed (removal pending) or taken out of every window by a handler: nothing more shows.
    // A move to another window is not seen here: the host's windowChanged hides the selection.
    if (!w.window() || bar.removalPending(w)) {
        hideAll();
        return;
    }
    switch (a) {
    case EditAction::Copy: hideBar(); break;
    case EditAction::Cut:
    case EditAction::Paste:
        hideAll();
        showCaretHandle();
        break;
    case EditAction::SelectAll: showSelection(); break;
    case EditAction::Undo:
    case EditAction::Redo: break;  // not on the bar
    }
}

}  // namespace wb::detail
