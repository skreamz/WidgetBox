// The Android snapshot and AndroidAccessOut (access_snapshot.hpp). No OS call.
#include "access_snapshot.hpp"

#include <algorithm>
#include <climits>
#include <cmath>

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

std::shared_ptr<const AccessSnapshot> buildSnapshot(AccessTree& tree, WindowId w, float dpiScale,
                                                    AccessIdMap& ids) {
    auto snap = std::make_shared<AccessSnapshot>();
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
            out.info = n.info;
            if (out.info.range) out.info.range = floatSafeRange(*out.info.range);
            if (n.info.selectionStart >= 0) out.selectionStart16 = utf16Offset(n.info.value, n.info.selectionStart);
            if (n.info.selectionEnd >= 0) out.selectionEnd16 = utf16Offset(n.info.value, n.info.selectionEnd);
            out.rectPx = pixelRect(n.rect, dpiScale);
            const std::size_t firstChild = stack.size();
            for (const AccessNodeId& c : n.children) {
                const AccessNode* child = tree.node(c);
                if (!child) continue;
                out.children.push_back(ids.idFor(c));
                stack.push_back({child, out.id});
            }
            // Reading order: the first child is visited next.
            std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(firstChild), stack.end());
        }
    }
    ids.endPass();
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
    const std::optional<AccessAction> a = fromAndroidAction(action, n->info.actions);
    if (!a || !n->info.actions.has(*a)) return std::nullopt;
    AccessRequest r{n->node, *a, {}};
    if (*a == AccessAction::SetText) r.args.text = std::string(text);
    if (*a == AccessAction::SetSelection) {
        r.args.selectionStart = utf8Offset(n->info.value, arg0);
        r.args.selectionEnd = utf8Offset(n->info.value, arg1);
    }
    return r;
}

void AndroidAccessOut::accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) {
    bool rebuild = false;
    for (const AccessEvent& e : events) rebuild = rebuild || e.kind != AccessEvent::Kind::Announcement;
    if (rebuild) {
        std::vector<std::pair<WindowId, std::shared_ptr<const AccessSnapshot>>> built;
        const std::span<const WindowId> live = tree.windows();
        for (const WindowId w : live) {
            float scale = ctx.userScale();
            for (Window* win : ctx.windows())
                if (win->id() == w) scale *= win->dpiScale();
            built.emplace_back(w, buildSnapshot(tree, w, scale, ids_[w]));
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
    const auto virtualId = [this](WindowId w, AccessNodeId node) {
        if (node == AccessNodeId{}) return kAndroidHostViewId;
        if (const auto it = ids_.find(w); it != ids_.end())
            if (const std::optional<int> v = it->second.find(node)) return *v;
        // A world screen's node hangs under its host window's tree.
        for (const auto& entry : ids_)
            if (const std::optional<int> v = entry.second.find(node)) return *v;
        return kAndroidHostViewId;
    };
    {
        std::lock_guard lock(mutex_);
        for (const AccessEvent& e : events)
            events_.push_back({e.kind, e.window, virtualId(e.window, e.node), std::string(e.text), e.live});
    }
    notify_();
}

void AndroidAccessOut::detach(WindowId window) {
    ids_.erase(window);
    std::lock_guard lock(mutex_);
    published_.erase(window);
}

std::shared_ptr<const AccessSnapshot> AndroidAccessOut::snapshot(WindowId window) const {
    std::lock_guard lock(mutex_);
    const auto it = published_.find(window);
    return it == published_.end() ? nullptr : it->second;
}

std::vector<AndroidAccessEvent> AndroidAccessOut::takeEvents() {
    std::lock_guard lock(mutex_);
    return std::exchange(events_, {});
}

void AndroidAccessOut::setNotify(std::function<void()> notify) {
    notify_ = std::move(notify);
    if (!notify_) {
        std::lock_guard lock(mutex_);
        events_.clear();
    }
}

}  // namespace wb::native::detail
