// The Android snapshot and SnapshotAccessOut (access_snapshot.hpp). No OS call.
#include "access_snapshot.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>

#include <widgetbox/context.hpp>

namespace wb::native::detail {

namespace {

int pixelEdge(double v) {
    if (!std::isfinite(v)) return 0;
    const double r = std::round(v);
    if (r >= static_cast<double>(INT_MAX)) return INT_MAX;
    if (r <= static_cast<double>(INT_MIN)) return INT_MIN;
    return static_cast<int>(r);
}

// Whether n is a part of a dialog that only repeats the dialog's name: its title.
bool repeatsDialogName(AccessTree& tree, const AccessNode& n) {
    if (n.info.role != AccessRole::Heading || n.id.part == 0) return false;
    const AccessNode* dialog = tree.node(n.parent);
    return dialog && dialog->info.role == AccessRole::Dialog && dialog->id.widget == n.id.widget &&
           dialog->info.name == n.info.name;
}

}  // namespace

std::array<int, 4> pixelRect(Rect r, float scale) {
    const double s = scale;
    const double x = r.x, y = r.y;
    return {pixelEdge(x * s), pixelEdge(y * s), pixelEdge((x + static_cast<double>(r.w)) * s),
            pixelEdge((y + static_cast<double>(r.h)) * s)};
}

const AccessSnapshotNode* AccessSnapshot::find(int id) const {
    const auto it = std::lower_bound(index.begin(), index.end(), id,
                                     [](const std::pair<int, std::uint32_t>& e, int v) { return e.first < v; });
    if (it == index.end() || it->first != id) return nullptr;
    return &nodes[it->second];
}

int AccessSnapshot::hitTest(int xPx, int yPx) const {
    const auto holds = [xPx, yPx](const AccessSnapshotNode& n) {
        return xPx >= n.rectPx[0] && xPx < n.rectPx[2] && yPx >= n.rectPx[1] && yPx < n.rectPx[3];
    };
    if (nodes.empty() || !holds(nodes[0])) return -1;
    // Preorder: the last node that holds the point is the innermost on top (AccessTree::hitTest).
    for (std::size_t i = nodes.size(); i-- > 0;)
        if (holds(nodes[i])) return nodes[i].id;
    return -1;
}

const std::shared_ptr<const Strings>& englishTable() {
    static const std::shared_ptr<const Strings> table = std::make_shared<const Strings>();
    return table;
}

std::shared_ptr<const AccessSnapshot> buildSnapshot(AccessTree& tree, WindowId w, float dpiScale,
                                                    AccessIdMap& ids, std::shared_ptr<const Strings> strings,
                                                    bool leaveOutDialogTitles) {
    auto snap = std::make_shared<AccessSnapshot>();
    if (strings) snap->strings = std::move(strings);
    ids.beginPass();
    if (const AccessNode* root = tree.root(w)) {
        struct Pending {
            const AccessNode* node;
            int parent;
        };
        std::vector<Pending> stack{{root, kAndroidHostViewId}};
        while (!stack.empty()) {
            const Pending p = stack.back();
            stack.pop_back();
            const AccessNode& n = *p.node;
            AccessSnapshotNode& out = snap->nodes.emplace_back();
            out.id = ids.idFor(n.id);
            out.parent = p.parent;
            out.node = n.id;
            out.partsChange = n.partsChange;
            out.info = n.info;
            if (out.info.range) out.info.range = floatSafeRange(*out.info.range);
            if (n.info.selectionStart >= 0) out.selectionStart16 = utf16Offset(n.info.value, n.info.selectionStart);
            if (n.info.selectionEnd >= 0) out.selectionEnd16 = utf16Offset(n.info.value, n.info.selectionEnd);
            out.rectPx = pixelRect(n.rect, dpiScale);
            const std::size_t firstChild = stack.size();
            for (const AccessNodeId& c : n.children) {
                const AccessNode* child = tree.node(c);
                if (!child) continue;
                if (leaveOutDialogTitles && repeatsDialogName(tree, *child)) {
                    out.titleLeftOut = true;
                    continue;
                }
                out.children.push_back(ids.idFor(c));
                stack.push_back({child, out.id});
            }
            // Reading order: the first child is visited next.
            std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(firstChild), stack.end());
        }
    }
    ids.endPass();
    // Once every node has its id: a label may follow the control it names.
    for (AccessSnapshotNode& n : snap->nodes) {
        if (!n.info.labeledBy) continue;
        const std::optional<int> label = ids.find(*n.info.labeledBy);
        if (label && *label != snap->nodes.front().id) n.labeledBy = *label;
    }
    snap->index.reserve(snap->nodes.size());
    for (std::size_t i = 0; i < snap->nodes.size(); ++i)
        snap->index.emplace_back(snap->nodes[i].id, static_cast<std::uint32_t>(i));
    std::sort(snap->index.begin(), snap->index.end());
    if (const std::optional<AccessNodeId> f = tree.focus())
        if (const std::optional<int> v = ids.find(*f)) snap->focus = *v;
    return snap;
}

std::optional<AccessRequest> androidActionRequest(const AccessSnapshot& snap, int virtualId, int action, int arg0,
                                                  int arg1, std::string_view text) {
    const AccessSnapshotNode* n = snap.find(virtualId);
    if (!n) return std::nullopt;
    const AccessActions offered = shownTextActions(n->info);
    const std::optional<AccessAction> a = fromAndroidAction(action, offered);
    if (!a || !offered.has(*a)) return std::nullopt;
    AccessRequest r{n->node, *a, {}, n->partsChange};
    if (*a == AccessAction::SetText) r.args.text = std::string(text);
    if (*a == AccessAction::SetSelection) {
        r.args.selectionStart = utf8Offset(n->info.value, arg0);
        r.args.selectionEnd = utf8Offset(n->info.value, arg1);
    }
    return r;
}

namespace {

// AccessStates' flags in declaration order (android_flag's first bits).
constexpr bool AccessStates::*kStateFlags[] = {
    &AccessStates::disabled,   &AccessStates::focusable, &AccessStates::focused,  &AccessStates::checkable,
    &AccessStates::checked,    &AccessStates::mixed,     &AccessStates::selectable, &AccessStates::selected,
    &AccessStates::expandable, &AccessStates::expanded,  &AccessStates::readOnly, &AccessStates::modal,
    &AccessStates::password,   &AccessStates::multiline, &AccessStates::invalid};

bool isRoot(const AccessSnapshot& snap, int virtualId) {
    return !snap.nodes.empty() && snap.nodes.front().id == virtualId;
}

}  // namespace

std::vector<int> packAndroidNode(const AccessSnapshotNode& n) {
    namespace an = android_node;
    namespace af = android_flag;
    std::uint32_t flags = 0;
    for (std::size_t i = 0; i < std::size(kStateFlags); ++i)
        if (n.info.states.*kStateFlags[i]) flags |= 1u << i;
    const AccessRole r = n.info.role;
    if (androidEditableText(r)) flags |= af::kEditableText;
    if (r == AccessRole::Image) flags |= af::kImage;
    if (r == AccessRole::ColumnHeader || r == AccessRole::Heading) flags |= af::kHeader;
    if (n.info.range) flags |= af::kRange;
    std::vector<int> p(an::kSize, 0);
    p[an::kParent] = n.parent;
    p[an::kRole] = static_cast<int>(r);
    p[an::kFlags] = static_cast<int>(flags);
    p[an::kActions] = static_cast<int>(androidActions(shownTextActions(n.info)));
    p[an::kLeft] = n.rectPx[0];
    p[an::kTop] = n.rectPx[1];
    p[an::kRight] = n.rectPx[2];
    p[an::kBottom] = n.rectPx[3];
    p[an::kRowCount] = n.info.rowCount;
    p[an::kColumnCount] = n.info.columnCount;
    p[an::kRowIndex] = n.info.rowIndex;
    p[an::kColumnIndex] = n.info.columnIndex;
    p[an::kSelectionStart] = n.selectionStart16;
    p[an::kSelectionEnd] = n.selectionEnd16;
    p[an::kLive] = static_cast<int>(n.info.live);
    p[an::kLabeledBy] = n.labeledBy;
    return p;
}

AndroidNodeFields unpackAndroidNode(std::span<const int> packed) {
    namespace an = android_node;
    namespace af = android_flag;
    AndroidNodeFields f;
    if (packed.size() < static_cast<std::size_t>(an::kSize)) return f;
    const auto flags = static_cast<std::uint32_t>(packed[an::kFlags]);
    f.parent = packed[an::kParent];
    f.role = static_cast<AccessRole>(packed[an::kRole]);
    for (std::size_t i = 0; i < std::size(kStateFlags); ++i) f.states.*kStateFlags[i] = (flags & (1u << i)) != 0;
    f.editableText = (flags & af::kEditableText) != 0;
    f.image = (flags & af::kImage) != 0;
    f.header = (flags & af::kHeader) != 0;
    f.range = (flags & af::kRange) != 0;
    f.actions = static_cast<std::uint32_t>(packed[an::kActions]);
    f.rectPx = {packed[an::kLeft], packed[an::kTop], packed[an::kRight], packed[an::kBottom]};
    f.rowCount = packed[an::kRowCount];
    f.columnCount = packed[an::kColumnCount];
    f.rowIndex = packed[an::kRowIndex];
    f.columnIndex = packed[an::kColumnIndex];
    f.selectionStart16 = packed[an::kSelectionStart];
    f.selectionEnd16 = packed[an::kSelectionEnd];
    f.live = static_cast<AccessLive>(packed[an::kLive]);
    f.labeledBy = packed[an::kLabeledBy];
    return f;
}

std::optional<std::vector<int>> androidNode(const AccessSnapshot& snap, int virtualId) {
    const AccessSnapshotNode* n = snap.find(virtualId);
    if (!n || isRoot(snap, virtualId)) return std::nullopt;
    std::vector<int> p = packAndroidNode(*n);
    if (isRoot(snap, n->parent)) p[android_node::kParent] = kAndroidHostViewId;
    if (snap.focus == virtualId)
        p[android_node::kFlags] = static_cast<int>(static_cast<std::uint32_t>(p[android_node::kFlags]) | android_flag::kFocused);
    return p;
}

std::optional<std::vector<int>> androidChildren(const AccessSnapshot& snap, int virtualId) {
    if (virtualId == kAndroidHostViewId)
        return snap.nodes.empty() ? std::vector<int>{} : snap.nodes.front().children;
    const AccessSnapshotNode* n = snap.find(virtualId);
    if (!n || isRoot(snap, virtualId)) return std::nullopt;
    return n->children;
}

int androidHit(const AccessSnapshot& snap, int xPx, int yPx) {
    const int id = snap.hitTest(xPx, yPx);
    return isRoot(snap, id) ? kAndroidHostViewId : id;
}

int androidFocus(const AccessSnapshot& snap) {
    return snap.focus < 0 || isRoot(snap, snap.focus) ? kAndroidHostViewId : snap.focus;
}

void SnapshotAccessOut::accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) {
    std::vector<std::pair<WindowId, AccessNodeId>> retitled;  // dialogs whose title came or went with a name
    std::vector<std::string> renamed;  // the focused nodes' names, where new and dropNameAnnouncements
    bool rebuild = false;
    for (const AccessEvent& e : events) rebuild = rebuild || e.kind != AccessEvent::Kind::Announcement;
    if (rebuild) {
        std::vector<std::pair<WindowId, std::shared_ptr<const AccessSnapshot>>> built;
        const std::span<const WindowId> live = tree.windows();
        for (const WindowId w : live) {
            float scale = ctx.userScale();
            for (Window* win : ctx.windows())
                if (win->id() == w) scale *= win->dpiScale();
            built.emplace_back(w, buildSnapshot(tree, w, scale, ids_[w], ctx.sharedStrings(),
                                                opts_.leaveOutDialogTitles));
            const bool compare = opts_.leaveOutDialogTitles || opts_.dropNameAnnouncements;
            const std::shared_ptr<const AccessSnapshot> old = compare ? snapshot(w) : nullptr;
            if (!old) continue;
            // A node that the focus came to now is read for that, as it is.
            const AccessSnapshot& now = *built.back().second;
            if (opts_.dropNameAnnouncements && now.focus == old->focus)
                if (const AccessSnapshotNode *n = now.find(now.focus), *was = old->find(old->focus);
                    n && was && n->node == was->node && n->info.name != was->info.name)
                    renamed.push_back(n->info.name);
            if (!opts_.leaveOutDialogTitles) continue;
            for (const AccessSnapshotNode& n : built.back().second->nodes) {
                const AccessSnapshotNode* was = old->find(n.id);
                if (!was || was->node != n.node || was->titleLeftOut == n.titleLeftOut) continue;
                const bool told = std::any_of(events.begin(), events.end(), [&n](const AccessEvent& e) {
                    return e.kind == AccessEvent::Kind::TreeChanged && e.node == n.node;
                });
                if (!told) retitled.emplace_back(w, n.node);
            }
        }
        std::erase_if(ids_, [&](const auto& entry) {
            return std::find(live.begin(), live.end(), entry.first) == live.end();
        });
        std::lock_guard lock(mutex_);
        std::erase_if(published_, [&](const auto& entry) {
            return std::find(live.begin(), live.end(), entry.first) == live.end();
        });
        for (auto& [w, snap] : built) published_[w] = std::move(snap);
    }
    if (!notify_ || events.empty()) return;
    // Under mutex_ (published_). A window's root is no virtual view (the host view stands for
    // it), so an event naming a root names the host: -1.
    const auto rootOf = [this](WindowId w) {
        const auto it = published_.find(w);
        return it != published_.end() && it->second && !it->second->nodes.empty() ? it->second->nodes.front().id
                                                                                 : kAndroidHostViewId;
    };
    const auto virtualId = [this, &rootOf](WindowId w, AccessNodeId node) {
        if (node == AccessNodeId{}) return kAndroidHostViewId;
        if (const auto it = ids_.find(w); it != ids_.end())
            if (const std::optional<int> v = it->second.find(node)) return *v == rootOf(w) ? kAndroidHostViewId : *v;
        // A world screen's node hangs under its host window's tree.
        for (const auto& entry : ids_)
            if (const std::optional<int> v = entry.second.find(node))
                return *v == rootOf(entry.first) ? kAndroidHostViewId : *v;
        return kAndroidHostViewId;
    };
    bool queued = false;
    {
        std::lock_guard lock(mutex_);
        for (const auto& [w, dialog] : retitled) {
            events_.push_back({AccessEvent::Kind::TreeChanged, w, virtualId(w, dialog), {}, AccessLive::Off});
            queued = true;
        }
        for (const AccessEvent& e : events) {
            // A title that is left out is no node, and its change not the window's (virtualId's -1).
            if (opts_.leaveOutDialogTitles &&
                (e.kind == AccessEvent::Kind::NodeChanged || e.kind == AccessEvent::Kind::ValueChanged))
                if (const AccessNode* n = tree.node(e.node); n && repeatsDialogName(tree, *n)) continue;
            // A live node's announcement, where the platform speaks the node's live region itself
            // (TalkBack: its liveRegion and the content change), is dropped, never spoken twice.
            // Context::announce's (node {}) are kept.
            if (opts_.dropLiveAnnouncements && e.kind == AccessEvent::Kind::Announcement && e.node != AccessNodeId{})
                continue;
            if (e.kind == AccessEvent::Kind::Announcement && e.node == AccessNodeId{} &&
                std::find(renamed.begin(), renamed.end(), e.text) != renamed.end())
                continue;
            events_.push_back({e.kind, e.window, virtualId(e.window, e.node), std::string(e.text), e.live});
            queued = true;
        }
    }
    if (queued) notify_();
}

void SnapshotAccessOut::detach(WindowId window) {
    ids_.erase(window);
    std::lock_guard lock(mutex_);
    published_.erase(window);
}

std::shared_ptr<const AccessSnapshot> SnapshotAccessOut::snapshot(WindowId window) const {
    std::lock_guard lock(mutex_);
    const auto it = published_.find(window);
    return it == published_.end() ? nullptr : it->second;
}

std::vector<SnapshotEvent> SnapshotAccessOut::takeEvents() {
    std::lock_guard lock(mutex_);
    return std::exchange(events_, {});
}

std::vector<WindowId> SnapshotAccessOut::windows() const {
    std::lock_guard lock(mutex_);
    std::vector<WindowId> out;
    out.reserve(published_.size());
    for (const auto& entry : published_) out.push_back(entry.first);
    return out;
}

std::shared_ptr<SnapshotAccessOut> makeAndroidSnapshotOut(std::function<void()> notify) {
    return std::make_shared<SnapshotAccessOut>(SnapshotOptions{.dropLiveAnnouncements = true}, std::move(notify));
}

void SnapshotAccessOut::setNotify(std::function<void()> notify) {
    notify_ = std::move(notify);
    if (!notify_) {
        std::lock_guard lock(mutex_);
        events_.clear();
    }
}

}  // namespace wb::native::detail
