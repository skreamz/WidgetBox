// DockPanel, DockStack, DockArea and DockSpace: widgets rebuilt from the DockLayout model.
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_set>

#include "dock_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/splitter.hpp"

namespace wb {

namespace detail {

// The DockSpace's hidden child holding closed panels (and those a maximised panel hides).
class DockParking final : public Widget {
public:
    explicit DockParking(DockSpace& s) : space_(&s) {
        setVisible(false, Transition::Immediate);
        setHitTestVisible(false);
    }
    std::string_view typeName() const override { return "DockParking"; }

protected:
    void childDetached(Widget& child) override { space_->panelDetached(child); }

private:
    DockSpace* space_;
};

}  // namespace detail

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);
constexpr float kWeightEpsilon = 1e-4f;

// Focuses the first focusable, visible, enabled widget of w's subtree (pre-order). Runs user code
// (focus handlers) only on the widget it focuses, then stops.
// It stops once focus moved at all (handlers may have changed the tree), and walks a copy of
// the children (removals wait for the caller's dispatch scope, so the pointers stay valid).
bool focusFirstIn(Widget& w) {
    if (!w.visible()) return false;
    if (w.isFocusable() && w.enabled()) {
        const Window* win = w.window();
        const Widget* before = win ? win->focusedWidget() : nullptr;
        w.focus();
        if (w.hasFocus() || (win && win->focusedWidget() != before)) return true;
    }
    std::vector<Widget*> kids;
    kids.reserve(w.children().size());
    for (const auto& c : w.children()) kids.push_back(c.get());
    for (Widget* c : kids)
        if (c->parent() == &w && focusFirstIn(*c)) return true;
    return false;
}

bool focusInside(const Widget& w) {
    const Window* win = w.window();
    if (!win) return false;
    for (const Widget* f = win->focusedWidget(); f; f = f->parent())
        if (f == &w) return true;
    return false;
}

DockNode* findIn(DockNode& n, DockNodeId id) {
    if (n.id == id) return &n;
    for (auto& c : n.children)
        if (DockNode* f = findIn(c, id)) return f;
    return nullptr;
}

DockNode* findNode(DockLayout& l, DockNodeId id) {
    if (DockNode* n = findIn(l.main, id)) return n;
    for (auto& f : l.floats)
        if (DockNode* n = findIn(f.root, id)) return n;
    return nullptr;
}

const DockNode* firstStack(const DockNode& n) {
    if (n.kind == DockNode::Kind::Tabs) return &n;
    for (const auto& c : n.children)
        if (const DockNode* s = firstStack(c)) return s;
    return nullptr;
}

template <class F>
void forEachStackIn(const DockNode& n, F& f) {
    if (n.kind == DockNode::Kind::Tabs) f(n);
    for (const auto& c : n.children) forEachStackIn(c, f);
}

template <class F>
void forEachStack(const DockLayout& l, F&& f) {
    forEachStackIn(l.main, f);
    for (const auto& fl : l.floats) forEachStackIn(fl.root, f);
}

bool isClosed(const DockLayout& l, std::string_view id) {
    return std::find(l.closed.begin(), l.closed.end(), id) != l.closed.end();
}

void collectStacks(const Widget& w, std::vector<DockStack*>& out) {
    for (const auto& c : w.children()) {
        if (!c->visible()) continue;
        if (auto* s = dynamic_cast<DockStack*>(c.get())) out.push_back(s);
        else if (dynamic_cast<Splitter*>(c.get())) collectStacks(*c, out);
    }
}

void panelsIn(const DockNode& n, std::vector<std::string>& out) {
    for (const auto& id : n.panels) out.push_back(id);
    for (const auto& c : n.children) panelsIn(c, out);
}

// The index of the last DockFrame among the overlay's children (npos: none).
std::size_t lastFrameIndex(const Widget& layer) {
    std::size_t last = kNpos;
    const auto& kids = layer.children();
    for (std::size_t i = 0; i < kids.size(); ++i)
        if (kids[i]->typeName() == "DockFrame") last = i;
    return last;
}

}  // namespace

// ---- DockPanel.

DockPanel::DockPanel(std::string id, std::string title) : BoxLayout(true), id_(std::move(id)), title_(std::move(title)) {
    setHitTestVisible(false);
}

DockPanel::~DockPanel() = default;

TabInfo DockPanel::tabInfo() const {
    return TabInfo{.text = title_, .icon = icon_, .closable = closable_, .tooltip = tooltip()};
}

void DockPanel::infoChanged() {
    if (space_) space_->panelInfoChanged(*this);
}

DockPanel& DockPanel::setTitle(std::string title) {
    title_ = std::move(title);
    infoChanged();
    return *this;
}

DockPanel& DockPanel::setIcon(std::optional<Icon> icon) {
    icon_ = icon;
    infoChanged();
    return *this;
}

DockPanel& DockPanel::setClosable(bool on) {
    closable_ = on;
    infoChanged();
    return *this;
}

DockPanel& DockPanel::setFloatable(bool on) {
    floatable_ = on;
    return *this;
}

DockPanel& DockPanel::setDetachable(bool on) {
    detachable_ = on;
    return *this;
}

DockPanel& DockPanel::setCanClose(std::function<bool()> fn) {
    canClose_ = std::move(fn);
    return *this;
}

DockPanel& DockPanel::setStateSaver(std::function<std::string()> save, std::function<void(std::string_view)> restore) {
    save_ = std::move(save);
    restore_ = std::move(restore);
    if (space_ && restore_) space_->deliverPending(*this);
    return *this;
}

DockPanel& DockPanel::setTooltip(std::string text) {
    Widget::setTooltip(std::move(text));
    infoChanged();
    return *this;
}

DockPanel& DockPanel::setTooltip(RichText text) {
    Widget::setTooltip(std::move(text));
    infoChanged();
    return *this;
}

bool DockPanel::isOpen() const {
    return space_ && findDockPanel(space_->dockLayout(), id_).has_value();
}

bool DockPanel::isFloating() const {
    if (!space_) return false;
    const auto loc = findDockPanel(space_->dockLayout(), id_);
    return loc && loc->floatIndex;
}

void DockPanel::activate() {
    if (space_) space_->activatePanel(*this);
}

void DockPanel::describeAccessibility(AccessInfo& out) const {
    BoxLayout::describeAccessibility(out);
    if (out.name.empty()) out.name = title_;
    // Widget's performAccessibilityAction runs activate() while enabled.
    if (enabled() && isOpen()) out.actions.add(AccessAction::Activate);
}

bool DockPanel::close() {
    return space_ ? space_->closePanel(*this) : false;
}

// ---- DockStack.

DockStack::DockStack(Passkey) {
    // Dock drags: a tab dragged off the bar carries its panel, a press-drag on the empty strip
    // area the whole stack (dock_drag.cpp).
    bar().setDragOutEnabled(true);
    barSlots_[0] = bar().dragStarting.connect(
        [this](std::size_t i, DragData& d, DragOptions& o) { tabDragStarting(i, d, o); });
    setDragSource([this](DragData& d, DragOptions& o) { return prepareStackDrag(d, o); });
    // The bar's slots are dropped when the bar leaves this stack (childDetached) or dies with it,
    // so a moved bar never reaches the stack again; currentChanged is this stack's own.
    barSlots_[1] = bar().closeRequested.connect([this](std::size_t i) {
        if (space_) space_->tabCloseRequested(*this, i);
    });
    barSlots_[2] = bar().tabDoubleClicked.connect([this](std::size_t i) {
        if (space_) space_->tabDoubleClicked(*this, i);
    });
    // After TabView's own slots (connected in its constructor): the pages already follow.
    barSlots_[3] = bar().currentChanged.connect([this](std::optional<std::size_t>) {
        if (space_) space_->stackUserSwitched(*this);
    });
    barSlots_[4] = bar().tabMoved.connect([this](std::size_t, std::size_t) {
        if (space_) space_->stackReordered(*this);
    });
    currentChanged.connect([this](std::optional<std::size_t>) {
        if (space_) space_->stackCurrentChanged(*this);
    });
}

DockStack::~DockStack() {
    // A stack can die without its DockSpace (a frame's, in the window's teardown): forget it.
    if (space_)
        if (const auto it = space_->stacks_.find(node_); it != space_->stacks_.end() && it->second == this)
            space_->stacks_.erase(it);
}

DockStack& DockStack::setCurrent(std::size_t index) {
    TabView::setCurrent(index);
    if (space_) space_->stackCurrentChanged(*this);  // the model follows
    return *this;
}

DockPanel* DockStack::currentPanel() const {
    return dynamic_cast<DockPanel*>(currentPage());
}

DockPanel* DockStack::panelAt(std::size_t index) const {
    return dynamic_cast<DockPanel*>(page(index));
}

std::span<const std::string_view> DockStack::styleParts() const {
    static constexpr std::string_view parts[] = {"empty"};
    return parts;
}

void DockStack::paintContent(Painter& p) {
    if (pageCount() != 0) return;
    const Rect b = bounds();
    const float top = bar().visible() ? bar().bounds().y + bar().bounds().h : b.y;
    const Rect box{b.x, top, b.w, std::max(0.f, b.y + b.h - top)};
    const Style& s = partStyle(0);
    const std::string& text = detail::stringsOf(*this).get(StringId::DockEmpty);
    detail::paintText(p, *this, s, text, box, s.foreground, {}, Align::Center);
}

void DockStack::childDetached(Widget& child) {
    if (&child == &bar())
        for (ScopedConnection& c : barSlots_) c.disconnect();  // the bar left (moved or removed)
    TabView::childDetached(child);
    if (space_) space_->panelDetached(child);
}

void DockStack::focusWithinChanged(bool inside) {
    if (inside && space_) space_->stackFocused(*this);
}

// ---- DockArea.

std::vector<DockStack*> DockArea::stacks() const {
    std::vector<DockStack*> out;
    collectStacks(*this, out);
    return out;
}

DockStack* DockArea::stackAt(Vec2 windowPoint) const {
    for (DockStack* s : stacks())
        if (s->visibleBounds().contains(windowPoint)) return s;
    return nullptr;
}

DockStack* DockArea::stackOf(DockNodeId id) const {
    for (DockStack* s : stacks())
        if (s->node() == id) return s;
    return nullptr;
}

Size DockArea::measure(Size available) {
    Size out{};
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = c->measureCached(available);
        out = {std::max(out.w, s.w), std::max(out.h, s.h)};
    }
    return out;
}

void DockArea::arrange(Rect r) {
    const bool right = detail::rtl(*this);
    // A frame's area is not always laid out with its window: the frame sees to that (its clamp), and it
    // stays where it is when something around the dock turns.
    const bool placed = window() && (!floating_ || ownWindow_);
    const Size in = placed ? window()->layoutSize() : Size{};
    // A turn around the dock may move it, also when its own direction stays.
    const std::uint64_t turns = placed ? context()->layoutTurns_ : 0;
    const bool moved = fromRight_ && (*fromRight_ != right || in != laidOutIn_ || turns != turns_);
    fromRight_ = right;
    laidOutIn_ = in;
    turns_ = turns;
    Widget::arrange(r);
    for (const auto& c : children())
        if (c->visible()) c->arrangeCached(r);
    if (moved && space_) space_->noteAreaMoved();
}

bool DockArea::fromRight() const { return fromRight_ ? *fromRight_ : detail::rtl(*this); }

const Widget* DockArea::directionSource() const { return ownWindow_ ? space_ : nullptr; }

// ---- DockSpace.

// The tree the widgets show: the model pruned of placeholder-only stacks, splits re-normalised
// over their built children, one-child splits replaced by that child. node null: the empty stack.
struct DockSpace::Built {
    const DockNode* node = nullptr;
    std::vector<Built> kids;
    std::vector<std::size_t> modelIdx;
    std::vector<float> weights;
};

DockSpace::DockSpace() : DockArea(DockArea::Passkey{}) {
    space_ = this;
    parking_ = &add<detail::DockParking>(*this);
    normalizeDock(layout_);  // the empty main stack gets its id
    reconcile();
}

DockSpace::~DockSpace() {
    // Nothing may call back into this space: its panels, stacks, frames and their areas forget it
    // (a frame's panels die with the frame, after this). End-of-drag callbacks hold alive_.
    *alive_ = nullptr;
    carryFocusGone_.disconnect();
    for (auto& [id, e] : registry_) {
        e.gone.disconnect();
        if (e.panel) e.panel->space_ = nullptr;
    }
    for (auto& [id, st] : stacks_) st->space_ = nullptr;
    const std::vector<DockFrame*> frames = std::exchange(frames_, {});
    for (DockFrame* f : frames) {
        f->space_ = nullptr;
        f->area_->space_ = nullptr;
    }
    // The drop overlay showing one of this space's areas goes with it (no user code).
    if (Window* w = window())
        if (detail::DockDropOverlay* o = detail::DockDropOverlay::of(*w);
            o && o->area() && (o->area()->space() == this || o->area()->space() == nullptr)) {
            o->clear();
            o->remove(Transition::Immediate);
        }
    // Its frames and its tab menu live in the window's overlay.
    for (DockFrame* f : frames) f->remove(Transition::Immediate);
    tabMenuOpen_.disconnect();
    tabMenuGone_.disconnect();
    if (Menu* m = std::exchange(tabMenu_, nullptr)) m->remove(Transition::Immediate);
    // Its OS windows go (their panels with them; under ~Context no platform call is made).
    std::vector<std::unique_ptr<OsFloat>> os = std::exchange(osFloats_, {});
    for (auto& o : os) dropOsFloat(*o);
}

Widget& DockSpace::parkingWidget() { return *parking_; }

DockPanel* DockSpace::panel(std::string_view id) const {
    const auto it = registry_.find(id);
    return it == registry_.end() ? nullptr : it->second.panel;
}

std::vector<DockPanel*> DockSpace::panels() const {
    std::vector<DockPanel*> out;
    out.reserve(order_.size());
    for (const auto& id : order_)
        if (DockPanel* p = panel(id)) out.push_back(p);
    return out;
}

DockPanel* DockSpace::maximized() const { return layout_.maximized.empty() ? nullptr : panel(layout_.maximized); }

DockPanel* DockSpace::activePanel() const {
    const auto it = stacks_.find(activeStack_);
    return it == stacks_.end() ? nullptr : it->second->currentPanel();
}

DockNodeId DockSpace::defaultStack() const {
    if (activeStack_ != 0) {
        const DockNode* n = findDockNode(layout_, activeStack_);
        if (n && n->kind == DockNode::Kind::Tabs) return activeStack_;
    }
    const DockNode* s = firstStack(layout_.main);
    return s ? s->id : layout_.main.id;
}

bool DockSpace::place(DockPanel& p, const DockPlacement& where) {
    if (!where.relativeTo.empty() && where.relativeTo != p.id()) {
        if (const auto loc = findDockPanel(layout_, where.relativeTo))
            return dockPanelAt(layout_, p.id(), loc->stack, where.side, kNpos, where.fraction);
    }
    if (where.side == DockSide::Center) return dockPanelAt(layout_, p.id(), defaultStack(), DockSide::Center);
    return dockPanelAt(layout_, p.id(), layout_.main.id, where.side, kNpos, where.fraction);
}

DockNodeId DockSpace::maximizedStack() const {
    if (layout_.maximized.empty()) return 0;
    const auto loc = findDockPanel(layout_, layout_.maximized);
    return loc && !loc->floatIndex ? loc->stack : 0;
}

void DockSpace::unmaximizeFor(const std::vector<std::string>& ids, DockNodeId maxStack) {
    if (layout_.maximized.empty()) return;
    for (const auto& id : ids) {
        const auto loc = findDockPanel(layout_, id);
        if (loc && !loc->floatIndex && loc->stack != maxStack) {
            layout_.maximized.clear();  // a dock un-maximises (Unity), so the panels show
            return;
        }
    }
}

bool DockSpace::placeDefault(DockPanel& p) {
    if (const auto it = defaults_.find(p.id()); it != defaults_.end()) {
        const DockPlacement where = it->second;
        if (place(p, where)) return true;
    }
    return place(p, DockPlacement{});
}

DockSpace& DockSpace::setDefaultPlacement(std::string_view id, DockPlacement where) {
    defaults_.insert_or_assign(std::string(id), std::move(where));
    return *this;
}

void DockSpace::registerPanel(DockPanel& p, DockPlacement where) {
    const std::string id = p.id();
    defaults_.try_emplace(id, where);  // an explicit setDefaultPlacement wins
    p.space_ = this;
    Entry e;
    e.panel = &p;
    e.gone = p.destroyed.connect([this, &p] {
        if (panel(p.id()) == &p) unregister(p);
    });
    registry_.emplace(id, std::move(e));
    order_.push_back(id);
    // A placeholder keeps its place (in a tree or closed).
    if (!findDockPanel(layout_, id) && !isClosed(layout_, id)) {
        const DockNodeId maxStack = maximizedStack();
        // A new tab does not take over its stack: the stack's current stays.
        std::unordered_map<DockNodeId, std::string> currents;
        forEachStack(layout_, [&](const DockNode& n) { currents[n.id] = n.current; });
        if (!place(p, where) && !place(p, DockPlacement{})) {
            layout_.closed.push_back(id);  // nowhere to go: closed
            normalizeDock(layout_);
        } else if (const auto loc = findDockPanel(layout_, id)) {
            DockNode* n = findNode(layout_, loc->stack);
            const auto it = currents.find(loc->stack);
            if (n && it != currents.end() && !it->second.empty() &&
                std::find(n->panels.begin(), n->panels.end(), it->second) != n->panels.end())
                n->current = it->second;
        }
        unmaximizeFor({id}, maxStack);
    }
    changed();
    if (p.restore_) deliverPending(p);
}

void DockSpace::unregister(DockPanel& p) {
    const std::string id = p.id();
    const auto it = registry_.find(id);
    if (it == registry_.end() || it->second.panel != &p) return;
    registry_.erase(it);
    std::erase(order_, id);
    places_.erase(id);
    p.space_ = nullptr;
    removeDockPanel(layout_, id);
    if (emittedActive_ == &p) emittedActive_ = nullptr;
    dirty_ = true;
    needsReconcile_ = true;
    requestAfterLayout();  // a no-op while this DockSpace is being destroyed
}

void DockSpace::panelDetached(Widget& child) {
    if (reconciling_) {
        // Our own moves land in the parking or one of our stacks; a handler's move elsewhere
        // unregisters the panel as usual (removals wait for the reconcile's guard).
        const Widget* np = child.parent();
        const auto* s = dynamic_cast<const DockStack*>(np);
        if (np == parking_ || (s && s->space_ == this)) return;
    }
    auto* p = dynamic_cast<DockPanel*>(&child);
    if (p && p->space_ == this) unregister(*p);
}

void DockSpace::panelInfoChanged(DockPanel& p) {
    auto* s = dynamic_cast<DockStack*>(p.parent());
    if (!s || s->space_ != this) return;
    const std::size_t i = s->indexOfPage(p);
    if (i != npos) s->setPageInfo(i, p.tabInfo());
    requestAfterLayout();  // an OS window's title follows (refreshOsTitles)
}

void DockSpace::stackFocused(DockStack& s) {
    if (s.space_ != this) return;
    activeStack_ = s.node_;
    requestAfterLayout();
}

void DockSpace::stackUserSwitched(DockStack& s) {
    if (s.space_ != this) return;
    activeStack_ = s.node_;
    requestAfterLayout();
}

void DockSpace::stackCurrentChanged(DockStack& s) {
    if (reconciling_ || s.space_ != this) return;
    DockNode* n = findNode(layout_, s.node_);
    const DockPanel* cur = s.currentPanel();
    if (!n || n->kind != DockNode::Kind::Tabs || !cur || n->current == cur->id()) return;
    n->current = cur->id();
    dirty_ = true;
    requestAfterLayout();
}

void DockSpace::stackReordered(DockStack& s) {
    if (s.space_ != this) return;
    DockNode* n = findNode(layout_, s.node_);
    if (!n || n->kind != DockNode::Kind::Tabs) return;
    // The registered panels take the pages' order; placeholders keep their slots.
    std::vector<std::string> pages;
    for (std::size_t i = 0; i < s.pageCount(); ++i)
        if (const DockPanel* p = s.panelAt(i)) pages.push_back(p->id());
    std::size_t k = 0;
    std::vector<std::string> order = n->panels;
    for (auto& id : order)
        if (panel(id) && k < pages.size()) id = pages[k++];
    if (order == n->panels) return;
    n->panels = std::move(order);
    dirty_ = true;
    requestAfterLayout();
}

void DockSpace::tabCloseRequested(DockStack& s, std::size_t index) {
    DockPanel* p = s.panelAt(index);
    if (p && p->closable() && s.space_ == this) closePanel(*p);
}

void DockSpace::tabDoubleClicked(DockStack& s, std::size_t index) {
    DockPanel* p = s.panelAt(index);
    if (!p || s.space_ != this) return;
    setMaximized(maximized() == p ? nullptr : p);
}

void DockSpace::splitSizesChanged(DockNodeId id, Splitter& sp) {
    const auto it = splits_.find(id);
    if (it == splits_.end() || it->second.widget != &sp) return;
    SplitInfo& info = it->second;
    if (std::exchange(info.ignoreNext, false)) return;  // our own setSizes (P16)
    const std::vector<float> sizes = sp.sizes();
    if (sizes.size() != info.modelChildren.size()) return;
    double total = 0;
    for (float s : sizes) total += std::max(0.f, s);
    if (!(total > 0)) return;
    DockNode* n = findNode(layout_, id);
    if (!n || n->kind != DockNode::Kind::Split || n->weights.size() != n->children.size()) return;
    double builtTotal = 0;
    for (std::size_t m : info.modelChildren) {
        if (m >= n->weights.size()) return;
        builtTotal += n->weights[m];
    }
    bool moved = false;
    std::vector<float> reported(sizes.size());
    for (std::size_t k = 0; k < sizes.size(); ++k) {
        reported[k] = static_cast<float>(std::max(0.f, sizes[k]) / total);
        const float w = static_cast<float>(reported[k] * builtTotal);
        float& old = n->weights[info.modelChildren[k]];
        if (std::abs(w - old) > kWeightEpsilon) moved = true;
    }
    info.reported = reported;
    if (!moved) return;
    for (std::size_t k = 0; k < sizes.size(); ++k)
        n->weights[info.modelChildren[k]] = std::max(1e-6f, static_cast<float>(reported[k] * builtTotal));
    dirty_ = true;
    requestAfterLayout();
}

void DockSpace::activatePanel(DockPanel& p) {
    if (p.space_ != this) return;
    const auto loc = findDockPanel(layout_, p.id());
    if (!loc) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (DockNode* n = findNode(layout_, loc->stack); n && n->current != p.id()) {
        n->current = p.id();
        changed();
    }
    activeStack_ = loc->stack;
    activeId_ = p.id();
    refreshActiveTags();
    requestAfterLayout();
    auto* s = dynamic_cast<DockStack*>(p.parent());
    if (s && s->space_ == this && !focusInside(p)) focusFirstIn(p);
    if (panel(p.id()) != &p) return;  // a focus handler unregistered it
    if (DockFrame* f = frameOfPanel(p)) raiseFrame(*f);
    if (const OsFloat* o = osFloatOfPanel(p)) raiseOsWindow(*o);
}

void DockSpace::changed() {
    dirty_ = true;
    requestAfterLayout();
    if (reconciling_) {
        needsReconcile_ = true;  // a handler run by the reconcile: at afterLayout
        return;
    }
    reconcile();
}

bool DockSpace::dockPanel(DockPanel& p, DockPanel& relativeTo, DockSide side, float fraction) {
    if (panel(p.id()) != &p || panel(relativeTo.id()) != &relativeTo) return false;
    const auto loc = findDockPanel(layout_, relativeTo.id());
    if (!loc) return false;
    const bool wasClosed = isClosed(layout_, p.id());
    const DockNodeId maxStack = maximizedStack();
    if (!dockPanelAt(layout_, p.id(), loc->stack, side, kNpos, fraction)) return false;
    unmaximizeFor({p.id()}, maxStack);
    places_.erase(p.id());
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    changed();
    if (wasClosed) p.opened.emit();
    return true;
}

bool DockSpace::dockPanelAtEdge(DockPanel& p, DockSide side, float fraction) {
    if (panel(p.id()) != &p) return false;
    if (side == DockSide::Center && layout_.main.kind != DockNode::Kind::Tabs) return false;
    const bool wasClosed = isClosed(layout_, p.id());
    const DockNodeId maxStack = maximizedStack();
    if (!dockPanelAt(layout_, p.id(), layout_.main.id, side, kNpos, fraction)) return false;
    unmaximizeFor({p.id()}, maxStack);
    places_.erase(p.id());
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    changed();
    if (wasClosed) p.opened.emit();
    return true;
}

bool DockSpace::closePanel(DockPanel& p) {
    if (panel(p.id()) != &p) return false;
    const auto loc = findDockPanel(layout_, p.id());
    if (!loc) return false;  // already closed
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (p.canClose_ && !p.canClose_()) return false;
    // canClose is user code: it may have changed anything.
    if (panel(p.id()) != &p) return false;
    const auto at = findDockPanel(layout_, p.id());
    if (!at) return false;
    parkClosed(p.id());
    changed();
    p.closed.emit();
    return true;
}

void DockSpace::parkClosed(const std::string& id) {
    const auto at = findDockPanel(layout_, id);
    if (!at) return;
    Place place;
    place.stack = at->stack;
    place.index = at->index;
    if (const DockNode* n = findDockNode(layout_, at->stack))
        for (const auto& o : n->panels)
            if (o != id) place.neighbours.push_back(o);
    removeDockPanel(layout_, id);
    layout_.closed.push_back(id);
    normalizeDock(layout_);
    places_[id] = std::move(place);
}

bool DockSpace::showPanel(DockPanel& p) {
    if (panel(p.id()) != &p) return false;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (!isClosed(layout_, p.id())) {
        const auto loc = findDockPanel(layout_, p.id());
        if (!loc) return false;
        if (DockNode* n = findNode(layout_, loc->stack); n && n->current != p.id()) {
            n->current = p.id();
            changed();
        }
        return true;
    }
    const DockNodeId maxStack = maximizedStack();
    bool done = false;
    if (const auto it = places_.find(p.id()); it != places_.end()) {
        const Place& pl = it->second;
        const DockNode* n = findDockNode(layout_, pl.stack);
        if (n && n->kind == DockNode::Kind::Tabs)
            done = dockPanelAt(layout_, p.id(), pl.stack, DockSide::Center, pl.index);
        for (std::size_t i = 0; !done && i < pl.neighbours.size(); ++i)
            if (const auto loc = findDockPanel(layout_, pl.neighbours[i]))
                done = dockPanelAt(layout_, p.id(), loc->stack, DockSide::Center);
    }
    if (!done) done = placeDefault(p);
    if (!done) return false;
    unmaximizeFor({p.id()}, maxStack);
    places_.erase(p.id());
    changed();
    p.opened.emit();
    return true;
}

void DockSpace::forgetPanel(std::string_view id) {
    if (id.empty() || panel(id)) return;
    places_.erase(std::string(id));
    pendingState_.erase(std::string(id));
    const bool hadState = layout_.panelState.erase(std::string(id)) != 0;
    if (removeDockPanel(layout_, id) || hadState) changed();
}

DockSpace& DockSpace::setMaximized(DockPanel* p) {
    std::string id;
    if (p && panel(p->id()) == p) {
        const auto loc = findDockPanel(layout_, p->id());
        if (loc && !loc->floatIndex) id = p->id();
    }
    if (id == layout_.maximized) return *this;
    layout_.maximized = std::move(id);
    changed();
    return *this;
}

// ---- The reconcile.

void DockSpace::reconcile() {
    std::optional<Context::DispatchGuard> guard;  // removals and handlers' removals wait
    if (Context* c = context()) guard.emplace(*c);
    reconciling_ = true;
    needsReconcile_ = false;
    hookPlatform();

    // 0. The snapshot it builds from. Handlers it runs (focus, blur) may change the layout and
    // the registry: those changes only mark the space for another reconcile at afterLayout, and
    // never touch what this one walks.
    const DockLayout snap = layout_;
    std::unordered_map<std::string, DockPanel*> snapPanels;
    std::vector<std::string> snapOrder;
    for (const auto& id : order_)
        if (DockPanel* p = panel(id)) {
            snapPanels.emplace(id, p);
            snapOrder.push_back(id);
        }
    snap_ = &snap;
    snapPanels_ = &snapPanels;
    // The panel holding focus and its stack: when this rebuild parks it, focus moves on (step 7).
    Window* const focusWin = window();
    std::string focusId;
    DockNodeId focusStack = 0;
    for (const auto& id : snapOrder)
        if (DockPanel* p = snapPanels.at(id); focusInside(*p)) {
            focusId = id;
            if (const auto* s = dynamic_cast<const DockStack*>(p->parent()); s && s->space_ == this)
                focusStack = s->node_;
            break;
        }

    // 1. The tree to build.
    auto registered = [this](const std::string& id) { return snapPanel(id) != nullptr; };
    std::function<std::optional<Built>(const DockNode&)> prune = [&](const DockNode& n) -> std::optional<Built> {
        if (n.kind == DockNode::Kind::Tabs) {
            if (std::none_of(n.panels.begin(), n.panels.end(), registered)) return std::nullopt;
            return Built{&n, {}, {}, {}};
        }
        Built b;
        b.node = &n;
        double total = 0;
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            std::optional<Built> k = prune(n.children[i]);
            if (!k) continue;
            const float w = i < n.weights.size() ? n.weights[i] : 1.f;
            b.kids.push_back(std::move(*k));
            b.modelIdx.push_back(i);
            b.weights.push_back(w);
            total += w;
        }
        if (b.kids.empty()) return std::nullopt;
        if (b.kids.size() == 1) return std::move(b.kids.front());
        for (float& w : b.weights) w = total > 0 ? static_cast<float>(w / total) : 1.f / static_cast<float>(b.weights.size());
        return b;
    };
    std::optional<Built> top;
    if (!snap.maximized.empty() && snapPanel(snap.maximized)) {
        if (const auto loc = findDockPanel(snap, snap.maximized))
            if (const DockNode* n = findDockNode(snap, loc->stack)) top = Built{n, {}, {}, {}};
    }
    if (!top) top = prune(snap.main);
    if (!top) top = Built{};  // the empty stack

    // 2. Widgets for the nodes, top-down, reusing them by node id; the floats' frames.
    std::vector<Widget*> live;
    build(*top, *this, 0, live);
    std::vector<Widget*> dead;
    buildFrames(prune, live, dead);

    // 3. Panels into their stacks, at their tab index; then each stack's current (once every
    // panel is in place, so a stack never switches to another tab while a focused panel that is
    // leaving it is still its page).
    std::unordered_set<const DockPanel*> placed;
    for (Widget* w : live) {
        auto* s = dynamic_cast<DockStack*>(w);
        if (!s) continue;
        if (const DockNode* n = findDockNode(snap, s->node_); n && n->kind == DockNode::Kind::Tabs)
            placePanels(*s, *n);
    }
    for (Widget* w : live) {
        auto* s = dynamic_cast<DockStack*>(w);
        if (!s) continue;
        if (const DockNode* n = findDockNode(snap, s->node_); n && n->kind == DockNode::Kind::Tabs) {
            applyCurrent(*s, *n);
            for (const auto& id : n->panels)
                if (const DockPanel* p = snapPanel(id); p && s->indexOfPage(*p) != npos) placed.insert(p);
        }
    }
    // 4. Every other panel to the parking (closed, floating, hidden by a maximised panel).
    for (const auto& id : snapOrder) {
        DockPanel* p = snapPanel(id);  // still ours (a handler may have unregistered it)
        if (p && !placed.count(p) && p->parent() != parking_) p->moveTo(*parking_);
    }

    // 5. Dead node widgets go (hidden at once, so a deferred removal never lays them out).
    std::unordered_set<const Widget*> liveSet(live.begin(), live.end());
    for (auto it = stacks_.begin(); it != stacks_.end();) {
        if (liveSet.count(it->second)) {
            ++it;
            continue;
        }
        it->second->space_ = nullptr;
        dead.push_back(it->second);
        it = stacks_.erase(it);
    }
    for (Widget* w : replaced_) dead.push_back(w);
    replaced_.clear();
    for (auto it = splits_.begin(); it != splits_.end();) {
        if (it->second.widget && liveSet.count(it->second.widget)) {
            ++it;
            continue;
        }
        if (it->second.widget) dead.push_back(it->second.widget);
        it = splits_.erase(it);
    }
    auto stray = [&](const Widget& holder, const Widget* keep) {
        for (const auto& c : holder.children())
            if (c.get() != keep && !liveSet.count(c.get()) &&
                std::find(dead.begin(), dead.end(), c.get()) == dead.end())
                dead.push_back(c.get());
    };
    stray(*this, parking_);
    for (const DockFrame* f : frames_) stray(f->area(), nullptr);
    for (const auto& o : osFloats_)
        if (o->area) stray(*o->area, nullptr);
    std::unordered_set<const Widget*> deadSet(dead.begin(), dead.end());
    for (Widget* w : dead) {
        bool inDead = false;
        for (const Widget* a = w->parent(); a && a != this && !inDead; a = a->parent()) inDead = deadSet.count(a) != 0;
        if (inDead) continue;  // goes with its dead ancestor
        if (w->visible()) w->setVisible(false, Transition::Immediate);
        w->remove(Transition::Immediate);
    }

    // 6. The active stack follows its panel; else (its stack is gone) the maximised panel's, else
    // the first shown stack, so a shown panel is always active. Minimums and tags.
    auto shownStackOf = [this](const DockPanel* p) -> DockNodeId {
        const auto* s = p ? dynamic_cast<const DockStack*>(p->parent()) : nullptr;
        return s && s->space_ == this && stacks_.count(s->node_) ? s->node_ : 0;
    };
    if (!stacks_.count(activeStack_)) {
        activeStack_ = 0;
        if (panel(activeId_))
            if (const auto loc = findDockPanel(layout_, activeId_); loc && stacks_.count(loc->stack))
                activeStack_ = loc->stack;
        if (activeStack_ == 0) activeStack_ = shownStackOf(maximized());
        if (activeStack_ == 0)
            for (DockStack* s : stacks())
                if (s->currentPanel() && stacks_.count(s->node_)) {
                    activeStack_ = s->node_;
                    break;
                }
    }
    snap_ = nullptr;
    snapPanels_ = nullptr;
    refreshMinimums();
    refreshActiveTags();
    recordDocked();
    refreshTabMenu();

    // 7. Focus that left with a parked panel (closed, hidden by a maximise) moves to the current
    // panel of the stack it left, else to the maximised panel, else to the active stack's (user
    // code: focus handlers; their docking changes wait for afterLayout).
    if (!focusId.empty() && focusWin && window() == focusWin) {
        const Widget* now = focusWin->focusedWidget();
        DockPanel* const was = panel(focusId);
        const bool lost =
            !now || (parking_ && focusInside(*parking_)) || (was && !shownStackOf(was) && focusInside(*was));
        if (lost) {
            DockPanel* to = nullptr;
            if (const auto it = stacks_.find(focusStack); it != stacks_.end()) to = it->second->currentPanel();
            if (!shownStackOf(to)) to = maximized();
            if (!shownStackOf(to)) to = activePanel();
            if (const DockNodeId st = shownStackOf(to)) {
                activeStack_ = st;
                activeId_ = to->id();
                refreshActiveTags();
                DockStack* s = stacks_.at(st);  // removals wait for this reconcile's guard
                if (!focusFirstIn(*to)) s->bar().focus();
            }
        }
    }
    // 8. A widget that held focus in panels floated into an OS window is focused there (user
    // code), and each OS window's title follows its panel.
    if (Widget* f = std::exchange(carryFocus_, nullptr)) {
        carryFocusGone_.disconnect();
        if (Window* fw = f->window()) {
            if (std::exchange(carryRaise_, false) && fw->id() != carryFrom_) raiseWindowOf(*fw);
            if (fw->focusedWidget() != f) f->focus();
        }
    }
    carryRaise_ = false;
    refreshOsTitles();
    reconciling_ = false;
    if (needsReconcile_ || framesOwed_) requestAfterLayout();
}

void DockSpace::buildFrames(const std::function<std::optional<Built>(const DockNode&)>& prune,
                            std::vector<Widget*>& live, std::vector<Widget*>& dead) {
    Window* w = window();
    const std::vector<DockFloatState>& floats = snap_->floats;
    if (!w) {
        framesOwed_ = !floats.empty();
        return;
    }
    framesOwed_ = false;
    Widget& layer = w->overlay();
    std::vector<std::optional<Built>> trees(floats.size());
    for (std::size_t i = 0; i < floats.size(); ++i) trees[i] = prune(floats[i].root);
    // OS floats first: an osWindow float shows in its own window while the platform has multiple
    // windows; which window shows which float follows the frames' rule below. A window that
    // cannot be created makes it a frame (the model's float too).
    std::vector<std::unique_ptr<OsFloat>> oldOs = std::exchange(osFloats_, {});
    std::vector<std::unique_ptr<OsFloat>> chosenOs(floats.size());
    auto shown = [&](const DockArea& a, const DockNode& root) {
        std::vector<std::string> ids;
        panelsIn(root, ids);
        std::size_t n = 0;
        for (const DockStack* st : a.stacks())
            for (std::size_t k = 0; k < st->pageCount(); ++k)
                if (const DockPanel* p = st->panelAt(k); p && std::find(ids.begin(), ids.end(), p->id()) != ids.end())
                    ++n;
        return n;
    };
    const bool multi = multipleWindows();
    std::vector<bool> os(floats.size(), false);
    for (std::size_t i = 0; i < floats.size(); ++i)
        os[i] = trees[i] && floats[i].osWindow && multi &&
                std::find(osFailed_.begin(), osFailed_.end(), floats[i].root.id) == osFailed_.end();
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!os[i]) continue;
        for (auto& o : oldOs)
            if (o && o->window && o->area && o->root == floats[i].root.id) {
                chosenOs[i] = std::move(o);
                break;
            }
    }
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!os[i] || chosenOs[i]) continue;
        std::unique_ptr<OsFloat>* best = nullptr;
        std::size_t bestN = 0;
        for (auto& o : oldOs) {
            if (!o || !o->window || !o->area) continue;
            if (const std::size_t n = shown(*o->area, floats[i].root); n > bestN) {
                bestN = n;
                best = &o;
            }
        }
        if (best) chosenOs[i] = std::move(*best);
    }
    // Tear-off is opt-in per panel: a float with no window yet that holds a panel that is not
    // detachable (a restored text, a panel changed since) is a frame, keeping osWindow for the
    // next save. A window it already has stays (a panel docked into it by dockPanel).
    for (std::size_t i = 0; i < floats.size(); ++i)
        if (os[i] && !chosenOs[i] && !allDetachable(floats[i].root)) os[i] = false;
    for (auto& o : oldOs)
        if (o) dropOsFloat(*o);  // its window goes once its panels moved on (deferred)
    oldOs.clear();
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!os[i]) continue;
        if (!chosenOs[i]) chosenOs[i] = createOsFloat(floats[i]);
        if (!chosenOs[i]) {
            os[i] = false;
            const DockNodeId root = floats[i].root.id;
            if (std::find(freshOs_.begin(), freshOs_.end(), root) == freshOs_.end()) {
                // A restored (or re-homed) OS float: a frame for this session, its osWindow and
                // desktop point kept for the next save.
                osFailed_.push_back(root);
                continue;
            }
            for (DockFloatState& fl : layout_.floats)  // a fresh tear-off: the frame is its float
                if (fl.root.id == root) {
                    fl.osWindow = false;
                    fl.desktopPos.reset();
                    dirty_ = true;
                }
            continue;
        }
        OsFloat& o = *chosenOs[i];
        o.root = floats[i].root.id;
        build(*trees[i], *o.area, 0, live);
        osFloats_.push_back(std::move(chosenOs[i]));
    }
    freshOs_.clear();
    // Which frame shows which float: the one that showed the same root, else the one showing
    // the most of its panels; the others go.
    std::vector<DockFrame*> old = frames_;
    std::vector<DockFrame*> chosen(floats.size(), nullptr);
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!trees[i] || os[i]) continue;
        for (DockFrame*& f : old)
            if (f && f->root_ == floats[i].root.id) {
                chosen[i] = std::exchange(f, nullptr);
                break;
            }
    }
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!trees[i] || os[i] || chosen[i]) continue;
        std::vector<std::string> ids;
        panelsIn(floats[i].root, ids);
        DockFrame** best = nullptr;
        std::size_t bestN = 0;
        for (DockFrame*& f : old) {
            if (!f) continue;
            std::size_t n = 0;
            for (const DockStack* st : f->area().stacks())
                for (std::size_t k = 0; k < st->pageCount(); ++k)
                    if (const DockPanel* p = st->panelAt(k); p && std::find(ids.begin(), ids.end(), p->id()) != ids.end())
                        ++n;
            if (n > bestN) {
                bestN = n;
                best = &f;
            }
        }
        if (best) chosen[i] = std::exchange(*best, nullptr);
    }
    for (DockFrame* f : old)
        if (f) dead.push_back(f);
    frames_.clear();
    for (std::size_t i = 0; i < floats.size(); ++i) {
        if (!trees[i] || os[i]) continue;
        DockFrame* f = chosen[i];
        if (!f) {
            const std::size_t last = lastFrameIndex(layer);
            f = &layer.insert<DockFrame>(last == kNpos ? 0 : last + 1, DockFrame::Passkey{});
            f->space_ = this;
            f->area_->space_ = this;
            f->place(floats[i].rect);
        } else if (!f->gesture_) {
            f->place(floats[i].rect);
        }
        f->root_ = floats[i].root.id;
        if (!f->visible()) f->setVisible(true, Transition::Immediate);
        build(*trees[i], *f->area_, 0, live);
        f->requestAfterLayout();  // the clamp, once its content's minimum is known
        frames_.push_back(f);
    }
    // The frames in the overlay in the layout's order (back to front).
    std::size_t prev = kNpos;
    for (DockFrame* f : frames_) {
        std::size_t i = layer.indexOf(*f);
        if (prev != kNpos && i < prev) {
            f->moveTo(layer, prev);
            i = prev;
        }
        prev = i;
    }
}

DockPanel* DockSpace::snapPanel(const std::string& id) const {
    if (!snapPanels_) return panel(id);
    const auto it = snapPanels_->find(id);
    if (it == snapPanels_->end() || panel(id) != it->second) return nullptr;
    return it->second;
}

Widget* DockSpace::build(const Built& b, Widget& parent, std::size_t index, std::vector<Widget*>& live) {
    auto put = [&](Widget& w) {
        if (w.parent() != &parent || parent.indexOf(w) != index) w.moveTo(parent, index);
        if (!w.visible()) w.setVisible(true, Transition::Immediate);
        live.push_back(&w);
    };
    if (!b.node || b.node->kind == DockNode::Kind::Tabs) {
        const DockNodeId id =
            b.node ? b.node->id : (snap_->main.kind == DockNode::Kind::Tabs ? snap_->main.id : 0);
        if (const auto it = stacks_.find(id); it != stacks_.end()) {
            put(*it->second);
            return it->second;
        }
        DockStack& s = parent.insert<DockStack>(index, DockStack::Passkey{});
        s.space_ = this;
        s.node_ = id;
        stacks_[id] = &s;
        live.push_back(&s);
        return &s;
    }
    const DockNodeId id = b.node->id;
    SplitInfo& info = splits_[id];
    Splitter* sp = info.widget;
    if (sp && sp->orientation() != b.node->orientation) {
        // Not expected (a node keeps its orientation): replace it; the old widget dies.
        replaced_.push_back(sp);
        info = SplitInfo{};
        sp = nullptr;
    }
    if (sp) {
        put(*sp);
    } else {
        sp = &parent.insert<Splitter>(index, b.node->orientation);
        sp->setTag("dock");
        sp->onSizesChanged([this, id, sp] { splitSizesChanged(id, *sp); });
        info.widget = sp;
        // A frame's splitter can die without this space (its frame removed): forget it.
        info.gone = sp->destroyed.connect([this, id, sp] {
            if (const auto it = splits_.find(id); it != splits_.end() && it->second.widget == sp)
                it->second.widget = nullptr;
        });
        live.push_back(sp);
    }
    std::vector<const Widget*> before;
    for (const auto& c : sp->children()) before.push_back(c.get());
    std::vector<const Widget*> kids;
    for (std::size_t i = 0; i < b.kids.size(); ++i) {
        Widget* k = build(b.kids[i], *sp, i, live);
        if (static_cast<const Widget&>(*k).layout().stretch != 0) k->layout().stretch = 0;
        kids.push_back(k);
    }
    // Apply the weights when they differ from what the splitter shows, or its panes changed.
    bool apply = info.reported.size() != b.weights.size() || before.size() < kids.size() ||
                 !std::equal(kids.begin(), kids.end(), before.begin());
    for (std::size_t i = 0; !apply && i < b.weights.size(); ++i)
        apply = std::abs(info.reported[i] - b.weights[i]) > kWeightEpsilon;
    info.modelChildren = b.modelIdx;
    if (apply) {
        info.reported = b.weights;
        info.ignoreNext = true;
        sp->setSizes(b.weights);
    }
    return sp;
}

void DockSpace::placePanels(DockStack& s, const DockNode& node) {
    std::size_t i = 0;
    for (const auto& id : node.panels) {
        DockPanel* p = snapPanel(id);  // re-checked per panel: a handler may unregister one
        if (!p) continue;
        const std::size_t j = s.indexOfPage(*p);
        if (j == npos) {
            if (s.adoptPageImpl(*p, p->tabInfo(), i, id == node.current)) ++i;
            continue;
        }
        if (j != i) s.movePage(j, i);
        s.setPageInfo(i, p->tabInfo());
        ++i;
    }
}

void DockSpace::applyCurrent(DockStack& s, const DockNode& node) {
    std::size_t cur = npos;
    for (std::size_t k = 0; k < s.pageCount(); ++k)
        if (const DockPanel* p = s.panelAt(k); p && p->id() == node.current && snapPanel(node.current) == p) cur = k;
    if (cur != npos && s.current() != cur) s.TabView::setCurrent(cur);
}

void DockSpace::refreshMinimums() {
    if (!window()) return;
    const float inf = std::numeric_limits<float>::infinity();
    for (const auto& [id, s] : stacks_) {
        Size m{};
        for (std::size_t i = 0; i < s->pageCount(); ++i) {
            const Size pm = static_cast<const Widget&>(*s->page(i)).layout().minSize;
            m = {std::max(m.w, pm.w), std::max(m.h, pm.h)};
        }
        m.h += s->bar().measureCached({inf, inf}).h;
        const Size old = static_cast<const Widget&>(*s).layout().minSize;
        if (old.w != m.w || old.h != m.h) s->layout().minSize = m;
    }
}

void DockSpace::refreshActiveTags() {
    for (const auto& [id, s] : stacks_) {
        const char* want = id == activeStack_ && activeStack_ != 0 ? "active" : "";
        if (s->bar().tag() != want) s->bar().setTag(want);
    }
}

void DockSpace::afterLayout() {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (needsReconcile_ || (framesOwed_ && window())) reconcile();
    fitKeptOsFloats();  // a restore run during a reconcile
    refreshMinimums();
    refreshActiveTags();
    recordDocked();
    refreshTabMenu();
    refreshOsTitles();
    // The frames' minimums may have changed: each clamps itself after this layout.
    for (DockFrame* f : frames_) f->requestAfterLayout();
    Window* const win = window();
    if (!dragging_.empty()) {
        Context* c = context();
        if (!c || !c->dragActive()) {
            dragging_.clear();  // not expected: the drag's end clears it (dockDragStarted)
        } else if (std::any_of(dragging_.begin(), dragging_.end(),
                               [this](const std::string& id) { return !findDockPanel(layout_, id); })) {
            // A dragged panel left the layout (removed, closed): its drag is cancelled.
            dragging_.clear();
            c->cancelDrag();  // user code (leave hooks, finished)
            if (window() != win || removalPendingFor(*this)) return;
        }
    }
    renewDropPlaces();  // user code
    if (window() != win || removalPendingFor(*this)) return;
    // The closed owed by panels parked when their OS float window was destroyed directly.
    for (std::vector<std::string> due = std::exchange(owedClosed_, {}); !due.empty();) {
        const std::string id = due.front();
        due.erase(due.begin());
        DockPanel* p = panel(id);
        if (!p || !isClosed(layout_, id)) continue;  // re-opened or gone meanwhile
        p->closed.emit();  // user code
        if (window() != win || removalPendingFor(*this)) {
            owedClosed_.insert(owedClosed_.begin(), due.begin(), due.end());
            requestAfterLayout();
            return;
        }
    }
    if (std::exchange(holdEmit_, false)) {
        // layoutChanged was emitted earlier in this update (or the last one): a change made by its
        // handlers is reported at the next update (a second-round request waits for it).
        if (dirty_) requestAfterLayout();
    } else if (std::exchange(dirty_, false)) {
        layoutChanged.emit();  // user code
        if (window() != win || removalPendingFor(*this)) return;
        if (dirty_) {
            holdEmit_ = true;  // changed from a handler: at most once per update
            requestAfterLayout();
        }
    }
    DockPanel* a = activePanel();
    if (a) activeId_ = a->id();
    if (a != emittedActive_) {
        emittedActive_ = a;
        activePanelChanged.emit(a);  // last: user code
    }
}

// ---- Saving and restoring.

void DockSpace::deliverPending(DockPanel& p) {
    const auto it = pendingState_.find(p.id());
    if (it == pendingState_.end() || panel(p.id()) != &p || !p.restore_) return;
    const std::string state = std::move(it->second);
    pendingState_.erase(it);
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::function<void(std::string_view)> restore = p.restore_;
    restore(state);
}

std::string DockSpace::saveLayout() const {
    DockLayout l = layout_;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    // Savers are user code: each panel is looked up again before its saver runs.
    const std::vector<std::string> ids = order_;
    for (const auto& id : ids) {
        const DockPanel* p = panel(id);
        if (!p || !p->save_) continue;
        const std::function<std::string()> save = p->save_;  // it may replace itself
        l.panelState[id] = save();
    }
    // OS floats where they are now: the user moves and resizes them through the OS (F23).
    if (Context* c = context(); c && c->platform()) readOsFloats(l, *c->platform(), true);
    return serializeDockLayout(l);
}

void DockSpace::carryIds(DockLayout& parsed) const {
    std::unordered_set<DockNodeId> taken;
    auto zero = [](auto& self, DockNode& n) -> void {
        n.id = 0;
        for (auto& c : n.children) self(self, c);
    };
    zero(zero, parsed.main);
    for (auto& f : parsed.floats) zero(zero, f.root);
    // A stack: the live stack holding its first panel (once).
    auto stacks = [&](auto& self, DockNode& n) -> void {
        if (n.kind == DockNode::Kind::Tabs) {
            if (n.panels.empty()) return;
            if (const auto loc = findDockPanel(layout_, n.panels.front()); loc && taken.insert(loc->stack).second)
                n.id = loc->stack;
            return;
        }
        for (auto& c : n.children) self(self, c);
    };
    stacks(stacks, parsed.main);
    for (auto& f : parsed.floats) stacks(stacks, f.root);
    // A split: the live split at the same tree path with the same orientation.
    auto splits = [&](auto& self, DockNode& n, const DockNode* live) -> void {
        if (n.kind != DockNode::Kind::Split) return;
        if (live && live->kind != DockNode::Kind::Split) live = nullptr;
        if (live && live->orientation == n.orientation && taken.insert(live->id).second) n.id = live->id;
        for (std::size_t i = 0; i < n.children.size(); ++i)
            self(self, n.children[i], live && i < live->children.size() ? &live->children[i] : nullptr);
    };
    splits(splits, parsed.main, &layout_.main);
    // A float's tree: compared with the live float whose first panel matches (once).
    std::vector<bool> used(layout_.floats.size(), false);
    for (auto& f : parsed.floats) {
        std::vector<std::string> ids;
        panelsIn(f.root, ids);
        const DockNode* live = nullptr;
        for (std::size_t j = 0; j < layout_.floats.size() && !live && !ids.empty(); ++j) {
            if (used[j]) continue;
            std::vector<std::string> theirs;
            panelsIn(layout_.floats[j].root, theirs);
            if (!theirs.empty() && theirs.front() == ids.front()) {
                used[j] = true;
                live = &layout_.floats[j].root;
            }
        }
        splits(splits, f.root, live);
    }
    // Every other node gets a fresh id, above every live one.
    parsed.nextId = std::max(parsed.nextId, layout_.nextId);
    normalizeDock(parsed);
}

bool DockSpace::restoreLayout(std::string_view text, std::vector<DockParseError>* errors) {
    std::optional<DockLayout> parsed = parseDockLayout(text, errors);
    if (!parsed) return false;  // nothing changes
    DockLayout& l = *parsed;
    // Registered panels the text does not name are closed (in registration order).
    for (const auto& id : order_)
        if (panel(id) && !findDockPanel(l, id) && !isClosed(l, id)) l.closed.push_back(id);
    // Floats shown as frames are clamped into the window (the frames clamp again once their
    // minimum is known); OS floats are moved onto a display that exists.
    const bool multi = multipleWindows();
    auto inWindow = [&](const DockFloatState& f) { return !f.osWindow || !multi || !allDetachable(f.root); };
    if (Window* w = window())
        for (auto& f : l.floats)
            if (inWindow(f))
                f.rect = DockFrame::clampRect(f.rect, w->contentRect(), {DockFrame::kKeepVisible, DockFrame::kKeepVisible});
    placeRestoredFloats(l);
    carryIds(l);

    // What the handlers below get: the states to restore and the panels opened or closed.
    std::vector<std::pair<std::string, std::string>> states;
    std::vector<std::pair<std::string, bool>> flips;  // id, open now
    for (const auto& id : order_) {
        const DockPanel* p = panel(id);
        if (!p) continue;
        if (const auto it = l.panelState.find(id); it != l.panelState.end() && p->restore_)
            states.emplace_back(id, it->second);
        const bool was = findDockPanel(layout_, id).has_value(), now = findDockPanel(l, id).has_value();
        if (was != now) flips.emplace_back(id, now);
    }

    // States no restorer takes now wait for one (a placeholder registered later).
    std::map<std::string, std::string, std::less<>> pending(l.panelState.begin(), l.panelState.end());
    for (const auto& [id, state] : states) pending.erase(id);

    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::uint64_t mine = ++restores_;
    layout_ = std::move(l);
    osFailed_.clear();  // a restore tries its OS windows again
    pendingState_ = std::move(pending);
    // A closed panel keeps its remembered place while it stays closed: carried ids still name
    // the same stack, fresh ones name nothing (showPanel then falls back).
    std::erase_if(places_, [this](const auto& e) { return !isClosed(layout_, e.first); });
    // The OS windows there now: one the restore keeps (its float's first panel matches) goes to
    // the restored point and size, after the reconcile that keeps it (during one: at afterLayout).
    for (const auto& o : osFloats_)
        if (o->window && std::find(keptOsFloats_.begin(), keptOsFloats_.end(), o->window->id()) == keptOsFloats_.end())
            keptOsFloats_.push_back(o->window->id());
    changed();
    if (!reconciling_) fitKeptOsFloats();
    // The frames grow to their content's minimum now, so the frames' own clamp at afterLayout
    // changes nothing and layoutChanged fires once.
    if (Window* w = window(); w && !reconciling_)
        for (DockFrame* f : std::vector<DockFrame*>(frames_)) {
            if (f->gesture_) continue;
            const Rect r = DockFrame::clampRect(f->rect_, w->contentRect(), f->minimum());
            if (r != f->rect_) {
                f->place(r);
                frameRectChanged(*f);
            }
        }
    // User code from here: a restore or this space's removal from a handler ends this one.
    auto ended = [&] { return restores_ != mine || removalPendingFor(*this); };
    for (const auto& [id, state] : states) {
        if (ended()) return true;
        const DockPanel* p = panel(id);
        if (!p || !p->restore_) continue;
        const std::function<void(std::string_view)> restore = p->restore_;  // it may replace itself
        restore(state);
    }
    for (const auto& [id, open] : flips) {
        if (ended()) return true;
        DockPanel* p = panel(id);
        if (!p || findDockPanel(layout_, id).has_value() != open) continue;
        if (open) p->opened.emit();
        else p->closed.emit();
    }
    return true;
}

}  // namespace wb
