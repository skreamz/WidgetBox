// The accessibility tree (accessibility.hpp): the lazy per-window build, the comparison that
// produces the bridge's events, the value throttle, action routing and the Context's
// accessibility API.

#include "access_tree_builder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

#include "animation_detail.hpp"
#include "unicode_walk.hpp"
#include "widgetbox/detail/access_binding.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/world_screen.hpp"

namespace wb {

namespace {

// A node's ValueChanged is sent at most once per this many seconds of Context::time().
constexpr double kValueThrottle = 0.5;
// Slack for the throttle's comparison: the timer's due time is time() + (due - time()).
constexpr double kValueSlack = 1e-9;

AccessEvent event(AccessEvent::Kind kind, WindowId window, AccessNodeId node,
                  AccessLive live = AccessLive::Off) {
    return AccessEvent{kind, window, node, std::string_view{}, live};
}

// Everything but value, editText and range is equal.
bool sameButValue(const AccessInfo& a, const AccessInfo& b) {
    return a.role == b.role && a.name == b.name && a.description == b.description &&
           a.states == b.states && a.actions == b.actions && a.live == b.live &&
           a.selectionStart == b.selectionStart && a.selectionEnd == b.selectionEnd &&
           a.rowCount == b.rowCount && a.columnCount == b.columnCount && a.rowIndex == b.rowIndex &&
           a.columnIndex == b.columnIndex && a.level == b.level && a.labeledBy == b.labeledBy &&
           a.scrollsFromRight == b.scrollsFromRight && a.maxLength == b.maxLength;
}

// The value text is the same: by the stamp when both have the same nonzero one (TextEdit's
// document, never compared byte by byte), else by the bytes.
bool sameValueText(const AccessInfo& a, const AccessInfo& b) {
    return (a.valueRevision != 0 && a.valueRevision == b.valueRevision) || a.value == b.value;
}

// The descriptions are the same (operator== without comparing stamped values' bytes).
bool sameInfo(const AccessInfo& a, const AccessInfo& b) {
    return sameButValue(a, b) && a.range == b.range && a.editText == b.editText && sameValueText(a, b);
}

void appendStates(std::string& out, const AccessStates& s) {
    const std::pair<bool, const char*> flags[] = {
        {s.disabled, "disabled"},     {s.focusable, "focusable"},   {s.focused, "focused"},
        {s.checkable, "checkable"},   {s.checked, "checked"},       {s.mixed, "mixed"},
        {s.selectable, "selectable"}, {s.selected, "selected"},     {s.expandable, "expandable"},
        {s.expanded, "expanded"},     {s.readOnly, "readOnly"},     {s.modal, "modal"},
        {s.password, "password"},     {s.multiline, "multiline"},   {s.invalid, "invalid"}};
    bool first = true;
    for (const auto& [on, name] : flags) {
        if (!on) continue;
        out += first ? " [" : " ";
        out += name;
        first = false;
    }
    if (!first) out += ']';
}

}  // namespace

// ---- AccessTree ----

const AccessTree::IndexEntry* AccessTree::findIn(const std::vector<IndexEntry>& index, AccessNodeId id) {
    auto it = std::lower_bound(index.begin(), index.end(), id,
                               [](const IndexEntry& e, AccessNodeId v) { return e.id < v; });
    return it != index.end() && it->id == id ? &*it : nullptr;
}

AccessTree::AccessTree(Context& ctx) : ctx_(&ctx) {}

AccessTree::~AccessTree() {
    if (valueTimer_ != TimerId::Invalid) ctx_->cancelTimer(valueTimer_);
}

std::span<const WindowId> AccessTree::windows() const { return windowIds_; }

const AccessTree::WindowTree* AccessTree::treeOf(WindowId w) const {
    for (const WindowTree& wt : trees_)
        if (wt.id == w) return &wt;
    return nullptr;
}

const AccessNode* AccessTree::root(WindowId w) const {
    const WindowTree* wt = treeOf(w);
    return wt && wt->count > 0 ? &wt->slots[0].node : nullptr;
}

const AccessTree::Slot* AccessTree::find(AccessNodeId id) const {
    // The slot must be a live one of this build and hold the node (never trust a stale index).
    for (const WindowTree& wt : trees_)
        if (const IndexEntry* e = findIn(wt.index, id); e && e->slot < wt.count && wt.slots[e->slot].node.id == id)
            return &wt.slots[e->slot];
    return nullptr;
}

AccessTree::Slot* AccessTree::find(AccessNodeId id) {
    return const_cast<Slot*>(static_cast<const AccessTree*>(this)->find(id));
}

const AccessNode* AccessTree::lookup(AccessNodeId id) const {
    if (const Slot* s = find(id)) return &s->node;
    if (id.part == 0) return nullptr;  // only parts are described on demand
    for (std::size_t i = 0; i < onDemandCount_; ++i)
        if (onDemand_[i]->id == id) return onDemand_[i].get();
    return nullptr;
}

const AccessNode* AccessTree::node(AccessNodeId id) {
    if (const AccessNode* n = lookup(id)) return n;
    return id.part > 0 ? detail::AccessTreeBuilder::describePart(*this, id) : nullptr;
}

std::optional<AccessNodeId> AccessTree::hitTest(WindowId w, Vec2 windowPoint) const {
    const WindowTree* wt = treeOf(w);
    if (!wt || wt->count == 0 || !wt->slots[0].node.rect.contains(windowPoint)) return std::nullopt;
    // Preorder: a descendant follows its ancestors and a later sibling (drawn above) follows an
    // earlier one's subtree, so the last node that holds the point is the innermost on top.
    for (std::size_t i = wt->count; i-- > 0;)
        if (wt->slots[i].node.rect.contains(windowPoint)) return wt->slots[i].node.id;
    return std::nullopt;
}

std::optional<AccessNodeId> AccessTree::focus() const { return focus_; }

std::string AccessTree::dump(WindowId w) const {
    std::string out;
    const WindowTree* wt = treeOf(w);
    if (!wt || wt->count == 0) return out;
    struct Printer {
        const WindowTree& tree;
        std::string& text;
        void print(std::size_t slot, std::size_t depth) const {
            const AccessNode& n = tree.slots[slot].node;
            text.append(depth * 2, ' ');
            text += accessRoleName(n.info.role);
            text += " \"";
            text += n.info.name;
            text += '"';
            if (!n.info.value.empty()) {
                text += " value=\"";
                text += n.info.value;
                text += '"';
            }
            if (n.info.maxLength >= 0) text += " maxLength=" + std::to_string(n.info.maxLength);
            appendStates(text, n.info.states);
            text += '\n';
            for (const AccessNodeId& c : n.children)
                if (const IndexEntry* e = findIn(tree.index, c)) print(e->slot, depth + 1);
        }
    };
    Printer{*wt, out}.print(0, 0);
    return out;
}

namespace detail {

// ---- The builder ----

void AccessTreeBuilder::nameInto(const Widget& w, std::string& out) {
    if (w.accessOverrides_ && !w.accessOverrides_->name.empty()) {
        out.assign(w.accessOverrides_->name);
        return;
    }
    if (labelNameInto(w, out)) return;
    if (!w.label().empty()) {
        out.assign(w.label());
        return;
    }
    // A describe may name itself after another widget in turn: the nested call has a scratch too (a
    // popup named after a DateField's text field, named after the DateField), one deeper its own.
    static thread_local std::array<AccessInfo, 2> scratch;
    static thread_local std::size_t depth = 0;
    if (depth == scratch.size()) {
        AccessInfo own;
        w.describeAccessibilityInto(own);
        out.assign(own.name);
        return;
    }
    AccessInfo& info = scratch[depth];
    struct Nested {
        std::size_t& depth;
        ~Nested() { --depth; }
    } guard{depth};
    ++depth;
    w.describeAccessibilityInto(info);
    out.assign(info.name);
}

bool AccessTreeBuilder::givenNameInto(const Widget& w, std::string& out) {
    if (w.accessOverrides_ && !w.accessOverrides_->name.empty()) out = w.accessOverrides_->name;
    else if (!labelNameInto(w, out)) {
        if (w.label().empty()) return false;
        out = w.label();
    }
    return true;
}

std::uint64_t AccessTreeBuilder::announcements(const Context& c) {
    return c.accessTree_ ? c.accessTree_->announcements_ : 0;
}

void joinSpoken(std::string& text, std::string_view then) {
    // The marks that end a sentence or a part of one: Latin and Greek, Armenian, Arabic, Devanagari,
    // Burmese, Ethiopic, Khmer, and the full-width and half-width ones.
    static constexpr std::array<char32_t, 32> kMarks{
        '.',    '!',    '?',    ':',    ';',    ',',    0x2026, 0x203C, 0x2047, 0x2048, 0x2049,
        0x0589, 0x060C, 0x061B, 0x061F, 0x06D4, 0x0964, 0x0965, 0x104A, 0x104B, 0x1362, 0x1367,
        0x17D4, 0x3001, 0x3002, 0xFF01, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF61};
    if (then.empty()) return;
    if (!text.empty()) {
        std::size_t last = previousCodePointStart(text, text.size());
        const bool ended = std::find(kMarks.begin(), kMarks.end(), decodeUtf8(text, last)) != kMarks.end();
        text += ended ? " " : ". ";
    }
    text += then;
}

bool AccessTreeBuilder::labelNameInto(const Widget& w, std::string& out) {
    // Set while a label is read: neither its own link nor one met through its description (a
    // popup named after its anchor) is followed, so no ring of links recurses.
    static thread_local bool following = false;
    const Widget* const label = following ? nullptr : w.labeledBy();
    if (!label) return false;
    struct Following {
        bool& flag;
        ~Following() { flag = false; }
    } guard{following};
    following = true;
    // Read apart, as an empty name must leave `out`; reused, so a re-describe allocates nothing.
    static thread_local std::string name;
    nameInto(*label, name);
    if (name.empty()) return false;
    out.assign(name);
    return true;
}

bool AccessTreeBuilder::partInRange(const Widget& w, std::uint32_t part) {
    // part is 1-based; the limit is asked now, never cached.
    return part > 0 && part <= static_cast<std::uint32_t>(std::max(0, w.accessibilityPartLimit()));
}

void AccessTreeBuilder::resetInfo(AccessInfo& out) {
    // Field by field, so the strings keep their capacity (as describeAccessibilityInto does).
    out.role = AccessRole::Generic;
    out.name.clear();
    out.description.clear();
    out.value.clear();
    out.valueRevision = 0;
    out.editText.reset();
    out.range.reset();
    out.states = AccessStates{};
    out.actions = AccessActions{};
    out.live = AccessLive::Off;
    out.selectionStart = out.selectionEnd = -1;
    out.rowCount = out.columnCount = out.rowIndex = out.columnIndex = out.level = -1;
    out.labeledBy.reset();
    out.scrollsFromRight = false;
    out.maxLength = -1;
}

std::uint32_t AccessTreeBuilder::newSlot(WindowTree& wt) {
    if (wt.count == wt.slots.size()) wt.slots.emplace_back();
    return static_cast<std::uint32_t>(wt.count++);
}

void AccessTreeBuilder::addChildren(Walk& k, Widget& w, std::uint32_t parent, bool inRegion) {
    for (const auto& c : w.children()) addWidget(k, *c, parent, inRegion);
}

void AccessTreeBuilder::addWidget(Walk& k, Widget& x, std::uint32_t parent, bool inRegion) {
    // Hidden, not drawn, awaiting removal (its ancestors were checked on the way down).
    if (!x.visible_ || x.dying_ || x.accessHidden_ || x.pendingRemoval_) return;
    if (const WidgetVisual* v = x.visual_.get(); v && (v->exitRemoves || !x.drawn())) return;
    if (!inRegion) {
        // The pointer's region: toasts stay readable, announced and dismissible above a modal,
        // as they stay clickable (focus and Tab still skip them).
        if (k.win.inModalRegion(x, /*pointer*/ true)) {
            inRegion = true;  // so is its whole subtree
        } else {
            // Outside the modal region: left out, except that an ancestor of the modal lets the
            // walk through to it.
            for (const Widget* m = k.modal; m; m = m->parent_)
                if (m == &x) {
                    addChildren(k, x, parent, false);
                    break;
                }
            return;
        }
    }
    WindowTree& wt = k.wt;
    const std::uint32_t me = newSlot(wt);
    // Before the descriptions, which may run user code: a change made by it is not described yet.
    const std::uint64_t partsChange = x.accessibilityPartsChange();
    x.describeAccessibilityInto(wt.slots[me].node.info);
    // The built parts: [firstPart, firstPart + parts), clipped to [0, limit).
    const int limit = std::max(0, x.accessibilityPartLimit());
    const int firstPart = std::clamp(x.accessibilityFirstPart(), 0, limit);
    const int parts = std::clamp(x.accessibilityPartCount(), 0, limit - firstPart);
    const bool hidesChildren = x.accessibilityHidesChildren();
    {
        const AccessInfo& info = wt.slots[me].node.info;
        if (info.role == AccessRole::Generic && info.name.empty() && info.actions.bits == 0 && parts == 0) {
            // A collapsed container: its children join the parent (none: nothing, a Spacer).
            --wt.count;
            if (!hidesChildren) addChildren(k, x, parent, inRegion);
            return;
        }
    }
    const AccessNodeId id{x.serial(), 0};
    {
        Slot& s = wt.slots[me];
        s.node.id = id;
        s.node.parent = wt.slots[parent].node.id;
        s.node.window = wt.id;
        s.node.rect = visibleRect(k.win, wt.id, x, x.bounds());
        s.node.children.clear();
        s.widget = &x;
        s.node.partsChange = partsChange;
    }
    wt.slots[parent].node.children.push_back(id);
    // The parts' slots follow the widget's in order, so part i's slot is firstSlot + (i - first).
    const std::uint32_t firstSlot = me + 1;
    for (int i = firstPart; i < firstPart + parts; ++i) {
        const std::uint32_t p = newSlot(wt);
        // A nested part (a row's cell) goes under its parent part when that one was built.
        const int holder = x.accessibilityPartParent(i);
        const bool nested = holder >= firstPart && holder < i;
        const std::uint32_t holderSlot = nested ? firstSlot + static_cast<std::uint32_t>(holder - firstPart) : me;
        Slot& s = wt.slots[p];
        resetInfo(s.node.info);
        x.describeAccessibilityPart(i, s.node.info);
        s.node.id = {x.serial(), static_cast<std::uint32_t>(i + 1)};
        s.node.parent = wt.slots[holderSlot].node.id;
        s.node.window = wt.id;
        s.node.rect = visibleRect(k.win, wt.id, x, x.accessibilityPartRect(i));
        s.node.children.clear();
        s.node.partsChange = partsChange;
        s.widget = &x;
        const AccessNodeId partId = s.node.id;
        wt.slots[holderSlot].node.children.push_back(partId);
    }
    if (!hidesChildren) addChildren(k, x, me, inRegion);
    else if (parts > 0) addPartChildren(k, x, x, firstSlot, firstPart, parts, inRegion);
}

void AccessTreeBuilder::addPartChildren(Walk& k, Widget& owner, Widget& w, std::uint32_t firstSlot, int firstPart,
                                        int parts, bool inRegion) {
    for (const auto& c : w.children()) {
        Widget& y = *c;
        if (!y.visible_ || y.dying_ || y.accessHidden_ || y.pendingRemoval_) continue;  // a parked row
        const int part = owner.accessibilityPartOfChild(y);
        if (part >= firstPart && part < firstPart + parts)
            addWidget(k, y, firstSlot + static_cast<std::uint32_t>(part - firstPart), inRegion);
        else if (part < 0)
            addPartChildren(k, owner, y, firstSlot, firstPart, parts, inRegion);
        // A part that is not built: the widget is left out with it.
    }
}

bool AccessTreeBuilder::isOsWindow(const Window& w) {
    return w.kind() != WindowKind::Preview && !w.worldSurface_;
}

Window* AccessTreeBuilder::hostOf(Context& c, const Window& x) {
    if (x.kind() == WindowKind::Preview || !x.worldSurface_) return nullptr;
    if (const WorldScreen* s = x.worldScreen_; s && s->accessProject_)
        for (Window* w : c.windows())
            if (w->id() == s->accessHost_ && isOsWindow(*w)) return w;
    for (Window* w : c.windows())
        if (isOsWindow(*w)) return w;
    return nullptr;
}

Rect AccessTreeBuilder::place(const Window& x, WindowId tree, Rect r) {
    if (x.id() == tree) return r;
    const WorldScreen* s = x.worldScreen_;
    // Without a projection to this window: navigable by swipe, not by touch.
    if (!s || !s->accessProject_ || s->accessHost_ != tree) return {};
    try {
        return s->accessProject_(r).value_or(Rect{});
    } catch (...) {
        // Rethrown by the next update(), as other user callbacks' errors; the node is off screen.
        x.ctx_->deferError(std::current_exception());
        return {};
    }
}

Rect AccessTreeBuilder::visibleRect(const Window& x, WindowId tree, const Widget& w, Rect r) {
    // Clipped by every clipping ancestor and the window (visibleBounds): a child scrolled out of
    // a ScrollArea has no rect over the header above it. Kept in the tree, swipe still reaches it.
    r = r.intersect(w.visibleBounds());
    if (r.empty()) return {};
    return place(x, tree, w.mapRectToWindow(r));
}

bool AccessTreeBuilder::syncAttached(Context& c, WindowTree& wt, Window& host) {
    bool changed = false;
    std::size_t n = 0;
    for (Window* x : c.windows()) {
        if (hostOf(c, *x) != &host) continue;
        if (std::exchange(x->accessibilityChanged_, false)) changed = true;
        const WindowTree::Attached now{x->id(), x->modal(), x->focusedWidget()};
        if (n == wt.attached.size()) {
            wt.attached.push_back(now);
            changed = true;
        } else if (!(wt.attached[n] == now)) {
            wt.attached[n] = now;
            changed = true;
        }
        ++n;
    }
    if (n != wt.attached.size()) {
        wt.attached.resize(n);
        changed = true;
    }
    return changed;
}

void AccessTreeBuilder::addWorld(WindowTree& wt, Window& x) {
    Widget& rootWidget = x.root();
    if (!rootWidget.visible_) return;
    Walk k{wt, x, x.modal()};
    const std::uint32_t r = newSlot(wt);
    const AccessNodeId id{rootWidget.serial(), 0};
    {
        Slot& s = wt.slots[r];
        rootWidget.describeAccessibilityInto(s.node.info);
        s.node.info.role = AccessRole::Group;
        s.node.info.name.assign(x.title());
        s.node.id = id;
        s.node.parent = wt.slots[0].node.id;
        s.node.window = wt.id;
        const Size l = x.layoutSize();
        s.node.rect = place(x, wt.id, {0, 0, l.w, l.h});
        s.node.children.clear();
        s.widget = &rootWidget;
    }
    wt.slots[0].node.children.push_back(id);
    const bool open = k.modal == nullptr;
    addChildren(k, rootWidget, r, open);
    Widget& ov = x.overlay();
    if (ov.visible_) addChildren(k, ov, r, open);
}

void AccessTreeBuilder::build(Context& c, WindowTree& wt, Window& win) {
    std::swap(wt.slots, wt.prevSlots);
    std::swap(wt.index, wt.prevIndex);
    // The index left in wt.index is two builds old: a read during the build (a describe asking
    // the tree for a node) must not reach its slots.
    wt.index.clear();
    wt.prevCount = wt.count;
    wt.count = 0;
    wt.built = true;
    try {
        describeWindow(c, wt, win);
    } catch (...) {
        // describeAccessibility (user code) threw midway: the tree is left empty and consistent
        // (no slot reachable, so no widget pointer of an older build), and the next flush
        // builds it from scratch.
        wt.count = 0;
        wt.index.clear();
        wt.built = false;
        throw;
    }
    wt.index.clear();
    for (std::size_t i = 0; i < wt.count; ++i)
        wt.index.push_back({wt.slots[i].node.id, static_cast<std::uint32_t>(i)});
    std::sort(wt.index.begin(), wt.index.end(),
              [](const IndexEntry& a, const IndexEntry& b) { return a.id < b.id; });
}

void AccessTreeBuilder::describeWindow(Context& c, WindowTree& wt, Window& win) {
    Widget& rootWidget = win.root();
    if (rootWidget.visible_) {
        Walk k{wt, win, win.modal()};
        const std::uint32_t r = newSlot(wt);
        {
            Slot& s = wt.slots[r];
            rootWidget.describeAccessibilityInto(s.node.info);
            s.node.info.role = AccessRole::Window;
            s.node.info.name.assign(win.title());
            s.node.id = {rootWidget.serial(), 0};
            s.node.parent = {};
            s.node.window = win.id();
            const Size l = win.layoutSize();
            s.node.rect = {0, 0, l.w, l.h};
            s.node.children.clear();
            s.widget = &rootWidget;
        }
        // The world screens hanging here first: they are drawn under the window's own UI, and the
        // hit test takes the last node in preorder.
        if (isOsWindow(win))
            for (Window* x : c.windows())
                if (hostOf(c, *x) == &win) addWorld(wt, *x);
        const bool open = k.modal == nullptr;
        addChildren(k, rootWidget, r, open);
        Widget& ov = win.overlay();
        if (ov.visible_) addChildren(k, ov, r, open);
    }
}

void AccessTreeBuilder::pushEvent(AccessTree& t, AccessEvent e, std::uint32_t text) {
    t.events_.push_back(e);
    t.eventTexts_.push_back(text);
}

std::uint32_t AccessTreeBuilder::liveText(AccessTree& t, const AccessInfo& info) {
    if (t.textCount_ == t.texts_.size()) t.texts_.emplace_back();
    std::string& s = t.texts_[t.textCount_];
    s.assign(info.name);
    joinSpoken(s, info.value);
    return static_cast<std::uint32_t>(t.textCount_++);
}

void AccessTreeBuilder::diff(Context& c, AccessTree& t, WindowTree& wt) {
    using Kind = AccessEvent::Kind;
    const double now = c.time();
    // Events only for a window whose root the bridge already knows.
    const bool known = wt.announced;
    const std::size_t firstEvent = t.events_.size();
    std::optional<AccessNodeId> renumbered;  // a widget whose part numbers may name other parts now
    for (std::size_t i = 0; i < wt.count; ++i) {
        Slot& s = wt.slots[i];
        const IndexEntry* e = AccessTree::findIn(wt.prevIndex, s.node.id);
        if (!e) {
            s.valueSentAt = -1e300;
            s.valuePending = false;
            if (known && s.node.info.live != AccessLive::Off)
                pushEvent(t, event(Kind::Announcement, wt.id, s.node.id, s.node.info.live),
                          liveText(t, s.node.info));
            continue;
        }
        const Slot& p = wt.prevSlots[e->slot];
        s.valueSentAt = p.valueSentAt;
        s.valuePending = p.valuePending;
        if (!known) continue;
        if (!renumbered && s.node.id.part == 0 && s.node.partsChange != p.node.partsChange) renumbered = s.node.id;
        const AccessInfo& a = s.node.info;
        const AccessInfo& b = p.node.info;
        const bool rectSame = s.node.rect == p.node.rect;
        if (!rectSame || !sameInfo(a, b)) {
            if (rectSame && sameButValue(a, b)) {
                if (now + kValueSlack >= s.valueSentAt + kValueThrottle) {
                    pushEvent(t, event(Kind::ValueChanged, wt.id, s.node.id));
                    s.valueSentAt = now;
                    s.valuePending = false;
                } else {
                    s.valuePending = true;
                }
            } else {
                // The whole node is read again, its value with it.
                pushEvent(t, event(Kind::NodeChanged, wt.id, s.node.id));
                s.valuePending = false;
            }
            if (a.live != AccessLive::Off && (a.name != b.name || !sameValueText(a, b)))
                pushEvent(t, event(Kind::Announcement, wt.id, s.node.id, a.live), liveText(t, a));
        }
        if (s.node.children != p.node.children) pushEvent(t, event(Kind::TreeChanged, wt.id, s.node.id));
    }
    // A copy of the tree is renewed on an event (the rows of a sort may read the same): with none, its
    // counter would stay behind and every action through it be refused.
    if (renumbered && std::all_of(t.events_.begin() + static_cast<std::ptrdiff_t>(firstEvent), t.events_.end(),
                                  [](const AccessEvent& e) { return e.kind == Kind::Announcement; }))
        pushEvent(t, event(Kind::NodeChanged, wt.id, *renumbered));
    if (known && wt.count == 0) {
        pushEvent(t, event(Kind::TreeChanged, wt.id, AccessNodeId{}));
        wt.announced = false;
    }
}

void AccessTreeBuilder::deliverValues(Context& c, AccessTree& t, WindowTree& wt) {
    const double now = c.time();
    std::size_t pending = 0;
    for (std::size_t i = 0; i < wt.count; ++i) {
        Slot& s = wt.slots[i];
        if (!s.valuePending) continue;
        if (now + kValueSlack >= s.valueSentAt + kValueThrottle) {
            if (wt.announced) pushEvent(t, event(AccessEvent::Kind::ValueChanged, wt.id, s.node.id));
            s.valueSentAt = now;
            s.valuePending = false;
        } else {
            ++pending;
        }
    }
    wt.pendingValues = pending;
}

std::optional<AccessNodeId> AccessTreeBuilder::focusOf(Context& c, const WindowTree& wt, const Window& win) {
    const Widget* f = win.focusedWidget();
    // A focused world screen hanging here takes the keys: its focused widget.
    if (const Window* r = c.inputRedirect(); r && r != &win && r->focusedWidget() && hostOf(c, *r) == &win)
        f = r->focusedWidget();
    if (!f) return std::nullopt;
    const IndexEntry* e = AccessTree::findIn(wt.index, {f->serial(), 0});
    if (!e) return std::nullopt;
    // A widget whose parts hold the focus (a view's current row): the focused part.
    for (std::size_t j = e->slot + std::size_t{1}; j < wt.count; ++j) {
        const AccessNode& n = wt.slots[j].node;
        if (n.id.widget != f->serial() || n.id.part == 0) break;
        if (n.info.states.focused) return n.id;
    }
    return e->id;
}

void AccessTreeBuilder::populate(Context& c, AccessTree& t) {
    t.generation_ = c.redrawGeneration_;
    t.strings_ = c.sharedStrings();
    for (Window* w : c.windows()) {
        // A world screen's window hangs under its host's tree.
        if (w->kind() == WindowKind::Preview || hostOf(c, *w)) continue;
        w->accessibilityChanged_ = false;
        WindowTree& wt = t.trees_.emplace_back();
        wt.id = w->id();
        (void)syncAttached(c, wt, *w);
        try {
            build(c, wt, *w);
            diff(c, t, wt);  // not announced yet: sets the slots' throttle state, no events
        } catch (...) {
            c.deferError(std::current_exception());  // the tree is empty; the next flush builds it
        }
        wt.modal = w->modal();
        wt.focusWidget = w->focusedWidget();
        wt.focus = focusOf(c, wt, *w);
        if (wt.count > 0) t.windowIds_.push_back(wt.id);
        if (!t.focus_ && wt.focus) t.focus_ = wt.focus;
    }
    t.events_.clear();
    t.eventTexts_.clear();
    t.textCount_ = 0;
}

void AccessTreeBuilder::describeOnce(AccessTree& t, Window& w) {
    WindowTree& wt = t.trees_.emplace_back();
    wt.id = w.id();
    build(*t.ctx_, wt, w);
}

bool AccessTreeBuilder::partAlive(const AccessTree& t, AccessNodeId id) {
    const Slot* owner = t.find({id.widget, 0});
    return owner && owner->widget && partInRange(*owner->widget, id.part);
}

bool AccessTreeBuilder::partsDescribed(const AccessTree& t, AccessNodeId id) {
    const Slot* owner = t.find({id.widget, 0});
    return owner && owner->widget && owner->node.partsChange == owner->widget->accessibilityPartsChange();
}

std::shared_ptr<AccessPartTarget> AccessTreeBuilder::partTarget(const AccessTree& t, AccessNodeId id) {
    const Slot* owner = t.find({id.widget, 0});
    return owner && owner->widget ? owner->widget->accessibilityPartTarget(static_cast<int>(id.part - 1)) : nullptr;
}

const AccessNode* AccessTreeBuilder::describePart(AccessTree& t, AccessNodeId id) {
    const Slot* owner = t.find({id.widget, 0});
    if (!owner || !owner->widget || id.part == 0) return nullptr;
    Widget& w = *owner->widget;
    // Any index below the limit (a virtualised view's off-screen rows): see Widget's part contract.
    if (!partInRange(w, id.part)) return nullptr;
    const int i = static_cast<int>(id.part - 1);
    if (t.onDemandCount_ == t.onDemand_.size()) t.onDemand_.push_back(std::make_unique<AccessNode>());
    // Taken now, and the owner's fields copied: the description may describe other parts.
    AccessNode& n = *t.onDemand_[t.onDemandCount_++];
    const AccessNodeId ownerId = owner->node.id;
    const WindowId window = owner->node.window;
    n.id = {};  // found by its id only once it is described
    resetInfo(n.info);
    n.partsChange = w.accessibilityPartsChange();  // before the description, which may run user code
    w.describeAccessibilityPart(i, n.info);
    n.id = id;
    const int holder = w.accessibilityPartParent(i);
    n.parent = holder >= 0 && holder < i ? AccessNodeId{id.widget, static_cast<std::uint32_t>(holder + 1)}
                                         : ownerId;
    n.window = window;
    const Window* in = w.window();
    n.rect = in ? visibleRect(*in, n.window, w, w.accessibilityPartRect(i)) : Rect{};
    n.children.clear();
    return &n;
}

void AccessTreeBuilder::widgetGone(AccessTree& t, const Widget& w) {
    const AccessNodeId first{w.serial(), 0};
    for (WindowTree& wt : t.trees_) {
        auto it = std::lower_bound(wt.index.begin(), wt.index.end(), first,
                                   [](const IndexEntry& e, AccessNodeId v) { return e.id < v; });
        for (; it != wt.index.end() && it->id.widget == first.widget; ++it) wt.slots[it->slot].widget = nullptr;
    }
}

void AccessTreeBuilder::runAction(Context& c, AccessNodeId id, const AccessPartTarget* target, AccessAction action,
                                  const AccessArgs& args, bool byShownText) {
    AccessTree* t = c.accessTree_.get();
    if (!t) return;
    const Slot* owner = t->find({id.widget, 0});
    if (!owner || !owner->widget) return;
    Widget& w = *owner->widget;
    if (w.dying_ || c.removalPending(w)) return;
    // The tree's rules again, now: a widget hidden, no longer drawn or left outside its window's
    // modal region (a modal opened since the request) takes no action. A world screen's widget
    // follows its own window's modal.
    for (const Widget* a = &w; a; a = a->parent_) {
        if (!a->visible_ || a->accessHidden_ || a->pendingRemoval_) return;
        if (const WidgetVisual* v = a->visual_.get(); v && (v->exitRemoves || !a->drawn())) return;
    }
    Window* win = w.window();
    if (!win || !win->inModalRegion(w, /*pointer*/ true) || InputBlockHook::blocked(*win)) return;
    AccessNodeId now = id;
    if (id.part > 0) {
        if (target) {
            // An item may have another number now, or none: a no-op then.
            const int part = w.accessibilityPartOfTarget(*target);
            if (part < 0) return;
            now.part = static_cast<std::uint32_t>(part) + 1;
        }
        // The part may have gone since the request (the parts shrank): a no-op then.
        if (!partInRange(w, now.part)) return;
    }
    if (byShownText) {
        AccessInfo info;
        if (now.part > 0) describePartNow(c, w, now.part, info);
        else w.describeAccessibilityInto(info);
        // The description may have run user code: the rules above again.
        if (shownTextActions(info).has(action)) runAction(c, id, target, action, args);
        return;
    }
    if (now.part == 0) (void)w.performAccessibilityAction(action, args);
    else (void)w.performAccessibilityPartAction(static_cast<int>(now.part - 1), action, args);
}

void AccessTreeBuilder::postAction(Context& c, AccessNodeId id, std::shared_ptr<AccessPartTarget> target,
                                   AccessAction action, AccessArgs args, bool byShownText) {
    c.post([ctx = &c, id, action, bound = std::move(target), a = std::move(args), byShownText] {
        runAction(*ctx, id, bound.get(), action, a, byShownText);
    });
}

bool AccessTreeBuilder::mayRequest(const AccessTree& t, AccessNodeId id, AccessAction action,
                                   std::uint64_t partsChange, std::shared_ptr<AccessPartTarget>& target) {
    const AccessNode* n = t.lookup(id);
    if (!n || !n->info.actions.has(action)) return false;
    if (id.part == 0) return true;
    if (!partAlive(t, id)) return false;
    // The number is from before a change of the rows or columns: it may name another one now.
    if (!partsDescribed(t, id)) return false;
    // Or it was read before a change that is described by now.
    if (t.find({id.widget, 0})->node.partsChange != partsChange) return false;
    target = partTarget(t, id);
    return true;
}

Widget* AccessTreeBuilder::ownerOf(const AccessTree& t, AccessNodeId id) {
    const Slot* owner = t.find({id.widget, 0});
    return owner ? owner->widget : nullptr;
}

std::uint64_t AccessTreeBuilder::partsChangeOf(const Widget& w) { return w.accessibilityPartsChange(); }

std::uint32_t AccessTreeBuilder::partOf(const Widget& w, const AccessPartTarget& target) {
    const int part = w.accessibilityPartOfTarget(target);
    if (part < 0) return 0;
    const std::uint32_t number = static_cast<std::uint32_t>(part) + 1;
    return partInRange(w, number) ? number : 0;
}

void AccessTreeBuilder::describePartNow(Context& c, const Widget& w, std::uint32_t part, AccessInfo& out) {
    // User code: removals it asks for wait.
    Context::DispatchGuard guard(c);
    resetInfo(out);
    w.describeAccessibilityPart(static_cast<int>(part - 1), out);
}

Rect AccessTreeBuilder::partRect(const Widget& w, std::uint32_t part) {
    return w.accessibilityPartRect(static_cast<int>(part - 1)).intersect(w.bounds());
}

bool AccessTreeBuilder::partHolds(const Widget& w, std::uint32_t part, const Widget& hit) {
    const int wanted = static_cast<int>(part - 1);
    for (const Widget* x = &hit; x && x != &w; x = x->parent_) {
        if (!w.accessibilityHidesChildren()) return false;
        int on = w.accessibilityPartOfChild(*x);
        if (on < 0) continue;
        // A cell is on its row too.
        while (on > wanted) {
            const int holder = w.accessibilityPartParent(on);
            if (holder >= on) break;
            on = holder;
        }
        return on == wanted;
    }
    return true;
}

bool AccessTreeBuilder::partTakesPress(const Widget& w, std::uint32_t part, Vec2 p, PointerType type) {
    return w.accessibilityPartTakesPress(static_cast<int>(part - 1), p, type);
}

void AccessTreeBuilder::revealPart(const Widget& w, std::uint32_t part) {
    // As Widget::scrollIntoView: found again for each ancestor, as the one inside it may have moved it.
    for (Widget* p = w.parent_; p; p = p->parent_) {
        Rect r = partRect(w, part);
        for (const Widget* q = &w; q != p; q = q->parent_) {
            if (q != &w && q->clipsChildren()) r = r.intersect(q->childClipRect());
            if (q->visual_ && !q->renderTransform().isIdentity())
                r = q->renderTransform().matrix(q->bounds_).mapBounds(r);
        }
        p->revealRect(r, RevealAlign::Nearest);
    }
}

// ---- A client that reads only the shown text ----

AccessActions shownTextActions(const AccessInfo& info) {
    AccessActions a = info.actions;
    if (info.editText && *info.editText != (info.value.empty() ? info.name : info.value))
        a.remove(AccessAction::SetText);
    return a;
}

bool requestShownTextEdit(Context& c, AccessNodeId id, AccessArgs args, std::uint64_t partsChange) {
    const AccessTree* const t = c.accessibilityTree();
    std::shared_ptr<AccessPartTarget> target;
    if (!t || !AccessTreeBuilder::mayRequest(*t, id, AccessAction::SetText, partsChange, target)) return false;
    AccessTreeBuilder::postAction(c, id, std::move(target), AccessAction::SetText, std::move(args), true);
    return true;
}

// ---- AccessBinding ----

void AccessBinding::bind(Context& c, AccessNodeId id) {
    AccessTree* t = c.accessibilityTree();
    const AccessNode* n = t ? t->node(id) : nullptr;
    const Widget* w = n ? AccessTreeBuilder::ownerOf(*t, id) : nullptr;
    // The number means what was described only while the parts are as they were then.
    const bool current = w && (id.part == 0 || n->partsChange == AccessTreeBuilder::partsChangeOf(*w));
    if (n && !current && bound_ && id == id_ && n->partsChange == partsChange_) return;
    id_ = id;
    target_.reset();
    listed_ = n ? n->info.actions : AccessActions{};
    bound_ = current;
    if (!current) return;
    partsChange_ = n->partsChange;
    if (id.part > 0) target_ = AccessTreeBuilder::partTarget(*t, id);
}

std::optional<AccessNodeId> AccessBinding::node(Context& c) const {
    const AccessTree* t = c.accessibilityTree();
    const Widget* w = t && bound_ ? AccessTreeBuilder::ownerOf(*t, id_) : nullptr;
    if (!w) return std::nullopt;
    if (id_.part == 0) return id_;
    if (!target_) return AccessTreeBuilder::partInRange(*w, id_.part) ? std::optional(id_) : std::nullopt;
    const std::uint32_t part = AccessTreeBuilder::partOf(*w, *target_);
    return part > 0 ? std::optional(AccessNodeId{id_.widget, part}) : std::nullopt;
}

bool AccessBinding::describe(Context& c, AccessInfo& out) const {
    const std::optional<AccessNodeId> now = node(c);
    if (!now) return false;
    AccessTree* t = c.accessibilityTree();
    if (now->part == 0) {
        const AccessNode* n = t->node(*now);
        if (n) out = n->info;
        return n != nullptr;
    }
    AccessTreeBuilder::describePartNow(c, *AccessTreeBuilder::ownerOf(*t, *now), now->part, out);
    return true;
}

std::optional<AccessActions> AccessBinding::actions(Context& c) const {
    const std::optional<AccessNodeId> now = node(c);
    if (now && now->part == 0) {
        const AccessNode* n = c.accessibilityTree()->node(*now);
        return n ? std::optional(n->info.actions) : std::nullopt;
    }
    AccessInfo info;
    return now && describe(c, info) ? std::optional(info.actions) : std::nullopt;
}

std::optional<AccessNodeId> AccessBinding::owner(Context& c) const {
    const AccessTree* t = c.accessibilityTree();
    if (!t || id_.part == 0 || !AccessTreeBuilder::ownerOf(*t, id_)) return std::nullopt;
    return AccessNodeId{id_.widget, 0};
}

bool AccessBinding::request(Context& c, AccessAction action, AccessArgs args) const {
    const std::shared_ptr<AccessPartTarget> target = target_;
    if (!target) {
        const std::optional<AccessNodeId> now = node(c);
        return now && c.requestAccessibilityAction(*now, action, std::move(args));
    }
    const AccessNodeId id = id_;
    // The node at its number may be another row's, or none yet: described afresh.
    AccessInfo info;
    if (!describe(c, info) || !info.actions.has(action)) return false;
    AccessTreeBuilder::postAction(c, id, target, action, std::move(args));
    return true;
}

// ---- The flush ----

void AccessTreeBuilder::flush(Context& c, AccessTree& t) {
    using Kind = AccessEvent::Kind;
    AccessibilityBridge* bridge = c.accessBridge_;
    t.onDemandCount_ = 0;
    t.events_.clear();
    t.eventTexts_.clear();
    // Announcements made during the last bridge call.
    for (auto& [text, live] : t.lateAnnounced_) {
        if (t.textCount_ == t.texts_.size()) t.texts_.emplace_back();
        t.texts_[t.textCount_] = std::move(text);
        t.announced_.push_back({static_cast<std::uint32_t>(t.textCount_++), live});
    }
    t.lateAnnounced_.clear();
    const bool redraw = c.redrawGeneration_ != t.generation_;
    t.generation_ = c.redrawGeneration_;
    const bool newStrings = t.strings_.get() != &c.strings();
    if (newStrings) t.strings_ = c.sharedStrings();
    for (WindowTree& wt : t.trees_) wt.seen = false;
    t.windowIds_.clear();
    std::optional<AccessNodeId> moved;
    bool focusMoved = false;
    for (Window* w : c.windows()) {
        // A world screen's window hangs under its host's tree (syncAttached reads its flag).
        if (w->kind() == WindowKind::Preview || hostOf(c, *w)) continue;
        WindowTree* found = nullptr;
        for (WindowTree& x : t.trees_)
            if (x.id == w->id()) found = &x;
        if (!found) {
            found = &t.trees_.emplace_back();
            found->id = w->id();
        }
        WindowTree& wt = *found;
        wt.seen = true;
        const bool known = wt.announced;
        bool changed = std::exchange(w->accessibilityChanged_, false);
        if (syncAttached(c, wt, *w)) changed = true;
        const Widget* modalNow = w->modal();
        const Widget* focusNow = w->focusedWidget();
        if (!wt.built || redraw || changed || modalNow != wt.modal || focusNow != wt.focusWidget) {
            bool describedAll = true;
            try {
                build(c, wt, *w);
            } catch (...) {
                // Rethrown by the next update(); the flush goes on for the other windows. The
                // window's tree is empty: the bridge hears its root went, and the next flush
                // builds and announces it afresh.
                c.deferError(std::current_exception());
                describedAll = false;
                wt.pendingValues = 0;
                if (wt.announced) pushEvent(t, event(Kind::TreeChanged, wt.id, AccessNodeId{}));
                wt.announced = false;
            }
            if (describedAll) {
                diff(c, t, wt);
                deliverValues(c, t, wt);
            }
        } else if (wt.pendingValues > 0) {
            deliverValues(c, t, wt);
        }
        // Another table: the bridge has texts of its own from it, which no node shows.
        if (newStrings && known && wt.announced && wt.count > 0) {
            const AccessEvent all = event(Kind::TreeChanged, wt.id, wt.slots[0].node.id);
            if (std::none_of(t.events_.begin(), t.events_.end(), [&all](const AccessEvent& e) {
                    return e.kind == all.kind && e.window == all.window && e.node == all.node;
                }))
                pushEvent(t, all);
        }
        if (!wt.announced && wt.count > 0) {
            pushEvent(t, event(Kind::TreeChanged, wt.id, wt.slots[0].node.id));
            wt.announced = true;
        }
        if (modalNow != wt.modal) {
            wt.modal = modalNow;
            if (known && wt.announced) pushEvent(t, event(Kind::ScreenChanged, wt.id, wt.slots[0].node.id));
        }
        wt.focusWidget = focusNow;
        const std::optional<AccessNodeId> f = focusOf(c, wt, *w);
        if (f != wt.focus) {
            wt.focus = f;
            if (known && wt.announced) pushEvent(t, event(Kind::FocusChanged, wt.id, f.value_or(AccessNodeId{})));
            if (f) {
                moved = f;
                focusMoved = true;
            }
        }
        if (wt.count > 0) t.windowIds_.push_back(wt.id);
    }
    // Windows that went.
    for (const WindowTree& wt : t.trees_)
        if (!wt.seen && wt.announced) pushEvent(t, event(Kind::TreeChanged, wt.id, AccessNodeId{}));
    std::erase_if(t.trees_, [](const WindowTree& wt) { return !wt.seen; });
    // The tree's focus: the node focus last moved to while its window keeps it, else the first
    // window's focused node.
    if (focusMoved) {
        t.focus_ = moved;
    } else if (std::none_of(t.trees_.begin(), t.trees_.end(),
                            [&](const WindowTree& wt) { return wt.focus && wt.focus == t.focus_; })) {
        // Its window lost focus (or went): another window's focused node, else none.
        t.focus_.reset();
        for (const WindowTree& wt : t.trees_)
            if (wt.focus) {
                t.focus_ = wt.focus;
                break;
            }
    }
    // Context::announce: the focused node's window, else the first.
    if (!t.announced_.empty()) {
        WindowId where{};
        if (t.focus_) {
            if (const Slot* s = t.find(*t.focus_)) where = s->node.window;
        } else if (!t.windowIds_.empty()) {
            where = t.windowIds_.front();
        }
        for (const AccessTree::Announced& a : t.announced_)
            pushEvent(t, event(Kind::Announcement, where, AccessNodeId{}, a.live), a.text);
        t.announced_.clear();
    }
    if (!t.events_.empty() && bridge) {
        // The views are made now: texts_ no longer grows during this flush.
        for (std::size_t i = 0; i < t.events_.size(); ++i)
            if (t.eventTexts_[i] != AccessTree::kNoText) t.events_[i].text = t.texts_[t.eventTexts_[i]];
        struct Flushing {
            bool& f;
            ~Flushing() { f = false; }
        } flushing{c.accessFlushing_};
        c.accessFlushing_ = true;
        bridge->accessibilityEvents(t, t.events_);
    }
    t.textCount_ = 0;
    // The one-shot wake for the earliest held value.
    double due = std::numeric_limits<double>::infinity();
    for (const WindowTree& wt : t.trees_) {
        if (wt.pendingValues == 0) continue;
        for (std::size_t i = 0; i < wt.count; ++i)
            if (wt.slots[i].valuePending) due = std::min(due, wt.slots[i].valueSentAt + kValueThrottle);
    }
    if (due != std::numeric_limits<double>::infinity()) {
        if (t.valueTimer_ == TimerId::Invalid || t.valueTimerDue_ != due) {
            if (t.valueTimer_ != TimerId::Invalid) c.cancelTimer(t.valueTimer_);
            AccessTree* tree = &t;
            // It only has to wake the host: the flush of the update it fires in sends the value.
            t.valueTimer_ = c.addTimer(std::max(0.0, due - c.time()), [tree] { tree->valueTimer_ = TimerId::Invalid; });
            t.valueTimerDue_ = due;
        }
    } else if (t.valueTimer_ != TimerId::Invalid) {
        c.cancelTimer(std::exchange(t.valueTimer_, TimerId::Invalid));
    }
}

}  // namespace detail

// ---- Context ----

void Context::setAccessibilityBridge(AccessibilityBridge* b) {
    accessBridge_ = b;
    syncAccessibilityTree();
}

void Context::setScreenReaderActive(bool on) {
    screenReaderActive_ = on;
    syncAccessibilityTree();
}

void Context::syncAccessibilityTree() {
    const bool want = accessBridge_ && screenReaderActive_ && !tearingDown_;
    if (want && !accessTree_) {
        accessTree_ = std::make_unique<AccessTree>(*this);
        // describeAccessibility is user code: removals it requests wait.
        DispatchGuard guard(*this);
        detail::AccessTreeBuilder::populate(*this, *accessTree_);
    } else if (!want && accessTree_ && !accessFlushing_) {
        accessTree_.reset();
    }
}

bool Context::requestAccessibilityAction(AccessNodeId id, AccessAction action, AccessArgs args) {
    if (!accessTree_) return false;
    const AccessTree::Slot* owner = accessTree_->find({id.widget, 0});
    return requestAccessibilityAction(id, action, std::move(args), owner ? owner->node.partsChange : 0);
}

bool Context::requestAccessibilityAction(AccessNodeId id, AccessAction action, AccessArgs args,
                                         std::uint64_t partsChange) {
    std::shared_ptr<detail::AccessPartTarget> target;
    if (!accessTree_ || !detail::AccessTreeBuilder::mayRequest(*accessTree_, id, action, partsChange, target))
        return false;
    detail::AccessTreeBuilder::postAction(*this, id, std::move(target), action, std::move(args));
    return true;
}

void Context::announce(std::string text, AccessLive live) {
    if (!accessTree_) return;
    AccessTree& t = *accessTree_;
    ++t.announcements_;
    if (accessFlushing_) {
        t.lateAnnounced_.emplace_back(std::move(text), live);
        return;
    }
    if (t.textCount_ == t.texts_.size()) t.texts_.emplace_back();
    t.texts_[t.textCount_] = std::move(text);
    t.announced_.push_back({static_cast<std::uint32_t>(t.textCount_++), live});
}

std::string Context::dumpAccessibilityTree(WindowId w) const {
    if (accessTree_ && accessTree_->treeOf(w)) return accessTree_->dump(w);
    for (Window* x : windowPtrs_) {
        if (x->id() != w || x->kind() == WindowKind::Preview) continue;
        AccessTree scratch(const_cast<Context&>(*this));
        detail::AccessTreeBuilder::describeOnce(scratch, *x);
        return scratch.dump(w);
    }
    return {};
}

}  // namespace wb
