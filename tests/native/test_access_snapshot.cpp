// The Android snapshot (access_snapshot.cpp), the accessibility source (access_source.cpp) and the
// reader state and actions the Platform applies at poll.
#include <doctest/doctest.h>

#include <atomic>
#include <cfloat>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;

namespace {

AccessNodeId idOf(const Widget& w) { return {w.serial(), 0}; }

// A node with a fixed size, role and name, and optionally a range or a text value with a selection;
// its children are placed by their offsets (a Canvas).
struct Probe : Canvas {
    AccessRole accessRole = AccessRole::Group;
    std::string accessName;
    std::string value;
    std::optional<AccessRange> range;
    int selStart = -1, selEnd = -1;
    Size sz{40, 10};
    Probe(AccessRole r, std::string n, Size s) : accessRole(r), accessName(std::move(n)), sz(s) {}
    Size measure(Size) override { return sz; }
    void set(std::string v) {
        value = std::move(v);
        invalidatePaint();
    }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        out.role = accessRole;
        out.name = accessName;
        out.value = value;
        out.range = range;
        out.selectionStart = selStart;
        out.selectionEnd = selEnd;
    }
};

template <class T>
T& at(T& w, float left, float top) {
    w.layout().offsets = {left, top, 0, 0};
    return w;
}

// An AccessOut that keeps every snapshot it would publish, through an AndroidAccessOut.
struct Rig {
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    Canvas& canvas = win.root().add<Canvas>();
    Platform platform{ctx};
    std::shared_ptr<nd::AndroidAccessOut> out = std::make_shared<nd::AndroidAccessOut>();

    Rig() {
        nd::PlatformAccess::addSource(platform, nd::makeAccessSource(ctx, out));
        REQUIRE(platform.accessibility() != nullptr);
        ctx.setAccessibilityBridge(platform.accessibility());
    }
    ~Rig() { ctx.setAccessibilityBridge(nullptr); }
    void activate() {
        nd::PlatformAccess::shared(platform).postScreenReader(true);
        platform.poll();
        REQUIRE(ctx.screenReaderActive());
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    std::shared_ptr<const nd::AccessSnapshot> snap() {
        auto s = out->snapshot(win.id());
        REQUIRE(s != nullptr);
        return s;
    }
};

const nd::AccessSnapshotNode& nodeOf(const nd::AccessSnapshot& s, AccessNodeId id) {
    for (const auto& n : s.nodes)
        if (n.node == id) return n;
    FAIL("node not in the snapshot");
    return s.nodes.front();
}

}  // namespace

TEST_CASE("pixelRect rounds each edge and sanitises") {
    CHECK(nd::pixelRect({10, 20, 40, 10}, 2.0f) == std::array<int, 4>{20, 40, 100, 60});
    CHECK(nd::pixelRect({0.3f, 0.6f, 1.0f, 1.0f}, 1.5f) == std::array<int, 4>{0, 1, 2, 2});
    constexpr float inf = std::numeric_limits<float>::infinity();
    CHECK(nd::pixelRect({inf, 0, 10, 10}, 1.0f) == std::array<int, 4>{0, 0, 0, 10});
    CHECK(nd::pixelRect({1e20f, -1e20f, 0, 0}, 1.0f) ==
          std::array<int, 4>{std::numeric_limits<int>::max(), std::numeric_limits<int>::min(),
                             std::numeric_limits<int>::max(), std::numeric_limits<int>::min()});
}

TEST_CASE("a snapshot holds the window's nodes with pixel rects") {
    Rig r;
    r.win.setDpiScale(2.0f);
    auto& panel = at(r.canvas.add<Probe>(AccessRole::Group, "Panel", Size{200, 100}), 10, 20);
    auto& inner = panel.add<Probe>(AccessRole::Slider, "Volume", Size{40, 10});
    inner.range = AccessRange{-std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), 3, 1};
    // "a" U+00E9 U+1F600 "b": byte offsets 0 1 3 7 8; UTF-16 0 1 2 4 5. The anchor follows the caret.
    auto& field = at(r.canvas.add<Probe>(AccessRole::TextField, "Name", Size{100, 20}), 250, 200);
    field.value = "a\xC3\xA9\xF0\x9F\x98\x80" "b";
    field.selStart = 7;
    field.selEnd = 1;
    r.activate();
    r.frame();

    const auto s = r.snap();
    AccessTree& tree = *r.ctx.accessibilityTree();
    const AccessNode* root = tree.root(r.win.id());
    REQUIRE(root != nullptr);
    REQUIRE(s->nodes.size() == 4);  // the window, the panel, the slider, the field

    // Preorder, ids positive and distinct, parents and children consistent.
    const nd::AccessSnapshotNode& rootNode = s->nodes[0];
    CHECK(rootNode.node == root->id);
    CHECK(rootNode.parent == nd::kAndroidHostViewId);
    CHECK(rootNode.info.role == AccessRole::Window);
    CHECK(rootNode.info.name == "Main");
    CHECK(rootNode.rectPx == std::array<int, 4>{0, 0, 800, 600});
    for (const auto& n : s->nodes) {
        CHECK(n.id > 0);
        CHECK(s->find(n.id) == &n);
        for (int c : n.children) {
            REQUIRE(s->find(c) != nullptr);
            CHECK(s->find(c)->parent == n.id);
        }
    }
    CHECK(s->find(0) == nullptr);
    CHECK(s->find(-1) == nullptr);

    const auto& p = nodeOf(*s, idOf(panel));
    const auto& v = nodeOf(*s, idOf(inner));
    const auto& f = nodeOf(*s, idOf(field));
    CHECK(rootNode.children == std::vector<int>{p.id, f.id});
    CHECK(p.children == std::vector<int>{v.id});
    CHECK(&s->nodes[1] == &p);
    CHECK(&s->nodes[2] == &v);
    CHECK(&s->nodes[3] == &f);

    // Pixel rects: the tree's window-unit rects times dpiScale.
    const AccessNode* pn = tree.node(idOf(panel));
    REQUIRE(pn != nullptr);
    CHECK(p.rectPx == nd::pixelRect(pn->rect, 2.0f));
    CHECK(p.rectPx == std::array<int, 4>{20, 40, 420, 240});
    CHECK(f.rectPx == std::array<int, 4>{500, 400, 700, 440});

    // The unbounded range is float-safe; the selection in UTF-16, anchor first.
    REQUIRE(v.info.range.has_value());
    CHECK(v.info.range->min == -static_cast<double>(FLT_MAX));
    CHECK(v.info.range->max == static_cast<double>(FLT_MAX));
    CHECK(v.info.range->now == 3);
    CHECK(f.info.selectionStart == 7);
    CHECK(f.info.selectionEnd == 1);
    CHECK(f.selectionStart16 == 4);
    CHECK(f.selectionEnd16 == 1);
    CHECK(v.selectionStart16 == -1);
    CHECK(s->focus == -1);

    // With a user scale, pixels are units times dpiScale times userScale.
    r.ctx.setUserScale(1.5f);
    r.frame();
    r.frame();
    const auto s2 = r.snap();
    const AccessNode* pn2 = r.ctx.accessibilityTree()->node(idOf(panel));
    REQUIRE(pn2 != nullptr);
    CHECK(nodeOf(*s2, idOf(panel)).rectPx == nd::pixelRect(pn2->rect, 3.0f));
    CHECK(nodeOf(*s2, idOf(panel)).id == p.id);  // stable
    // The old snapshot is unchanged and still alive.
    CHECK(s->nodes.size() == 4);
}

TEST_CASE("a snapshot hit test returns the innermost node") {
    Rig r;
    auto& panel = at(r.canvas.add<Probe>(AccessRole::Group, "Panel", Size{200, 100}), 10, 20);
    auto& inner = at(panel.add<Probe>(AccessRole::Button, "Inner", Size{40, 10}), 5, 5);
    auto& later = at(r.canvas.add<Probe>(AccessRole::Button, "Over", Size{50, 50}), 150, 100);
    r.activate();
    r.frame();
    const auto s = r.snap();
    const AccessNode* in = r.ctx.accessibilityTree()->node(idOf(inner));
    REQUIRE(in != nullptr);
    const int ix = static_cast<int>(in->rect.x) + 1, iy = static_cast<int>(in->rect.y) + 1;
    CHECK(s->hitTest(ix, iy) == nodeOf(*s, idOf(inner)).id);
    // In the panel, outside the inner node.
    CHECK(s->hitTest(200, 30) == nodeOf(*s, idOf(panel)).id);
    // Where a later sibling overlaps the panel: the later one, drawn above.
    CHECK(s->hitTest(160, 110) == nodeOf(*s, idOf(later)).id);
    // In the window only.
    CHECK(s->hitTest(390, 290) == s->nodes[0].id);
    // Outside the root, and edges: right and bottom are exclusive.
    CHECK(s->hitTest(-1, 5) == -1);
    CHECK(s->hitTest(400, 5) == -1);
    CHECK(s->hitTest(0, 0) == s->nodes[0].id);
    CHECK(nd::AccessSnapshot{}.hitTest(0, 0) == -1);
}

TEST_CASE("vanished nodes lose their ids and focus is reported") {
    Rig r;
    auto& a = at(r.canvas.add<Button>("A"), 0, 0);
    auto& b = at(r.canvas.add<Button>("B"), 0, 50);
    r.activate();
    r.frame();
    const auto s1 = r.snap();
    const int idA = nodeOf(*s1, idOf(a)).id;
    const int idB = nodeOf(*s1, idOf(b)).id;
    CHECK(s1->focus == -1);

    b.focus();
    r.frame();
    const auto s2 = r.snap();
    CHECK(s2->focus == idB);
    CHECK(nodeOf(*s2, idOf(a)).id == idA);

    a.remove(Transition::Immediate);
    r.frame();
    r.frame();
    const auto s3 = r.snap();
    CHECK(s3->find(idA) == nullptr);
    CHECK(nodeOf(*s3, idOf(b)).id == idB);
    // A new node never gets the vanished id back while... it is a new id altogether.
    auto& c = at(r.canvas.add<Button>("C"), 0, 100);
    r.frame();
    const auto s4 = r.snap();
    const int idC = nodeOf(*s4, idOf(c)).id;
    CHECK(idC != idB);
    CHECK(idC > 0);
}

TEST_CASE("the Android out queues events with virtual ids and notifies") {
    Rig r;
    auto& b = at(r.canvas.add<Button>("OK"), 0, 0);
    int notified = 0;
    r.out->setNotify([&] { ++notified; });
    r.activate();
    r.frame();
    CHECK(notified == 1);
    auto events = r.out->takeEvents();
    REQUIRE_FALSE(events.empty());
    const auto s = r.snap();
    CHECK(events[0].kind == AccessEvent::Kind::TreeChanged);
    CHECK(events[0].window == r.win.id());
    CHECK(events[0].id == s->nodes[0].id);
    CHECK(r.out->takeEvents().empty());

    b.focus();
    r.ctx.announce("Saved \xC3\xA9");
    r.frame();
    CHECK(notified == 2);
    events = r.out->takeEvents();
    bool focus = false, announced = false;
    for (const auto& e : events) {
        if (e.kind == AccessEvent::Kind::FocusChanged) {
            focus = true;
            CHECK(e.id == nodeOf(*r.snap(), idOf(b)).id);
        }
        if (e.kind == AccessEvent::Kind::Announcement) {
            announced = true;
            CHECK(e.text == "Saved \xC3\xA9");
            CHECK(e.live == AccessLive::Polite);
        }
    }
    CHECK(focus);
    CHECK(announced);

    // A still frame: no call, nothing queued.
    r.frame();
    CHECK(notified == 2);

    // Without a notify hook nothing is queued.
    r.out->setNotify(nullptr);
    b.setText("Changed");
    r.frame();
    CHECK(r.out->takeEvents().empty());
    CHECK(nodeOf(*r.snap(), idOf(b)).info.name == "Changed");

    // Detached: the window's snapshot is dropped.
    r.platform.detach(r.win);
    CHECK(r.out->snapshot(r.win.id()) == nullptr);
}

TEST_CASE("the Platform applies the reader state and actions at poll") {
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    auto& b = win.root().add<Canvas>().add<Button>("OK");
    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    Platform p(ctx);
    // Linux has no bridge of its own.
#if !defined(__ANDROID__) && !defined(WB_NATIVE_IOS_ACCESS)
    CHECK(p.accessibility() == nullptr);
#endif
    struct Counting : nd::AccessOut {
        int calls = 0;
        void accessibilityEvents(Context&, AccessTree&, std::span<const AccessEvent>) override { ++calls; }
    };
    auto out = std::make_shared<Counting>();
    nd::PlatformAccess::addSource(p, nd::makeAccessSource(ctx, out));
    ctx.setAccessibilityBridge(p.accessibility());
    int wakes = 0;
    p.setWake([&] { ++wakes; });
    nd::Shared& shared = nd::PlatformAccess::shared(p);

    // The report: one wake, applied at poll, deduplicated.
    shared.postScreenReader(true);
    shared.postScreenReader(true);
    CHECK(wakes == 1);
    CHECK_FALSE(ctx.screenReaderActive());
    CHECK(p.poll());
    CHECK(ctx.screenReaderActive());
    CHECK_FALSE(p.poll());
    ctx.update(0);
    CHECK(out->calls == 1);

    // An action: applied at poll, run by the next update.
    shared.postAccessAction(idOf(b), AccessAction::Activate, {});
    CHECK(wakes == 2);
    CHECK(p.poll());
    ctx.update(0);
    CHECK(clicks == 1);

    // The force holds the state active while the report says off; lifting it applies the report.
    nd::forceScreenReaderForTesting(p, true);
    shared.postScreenReader(false);
    p.poll();
    CHECK(ctx.screenReaderActive());
    nd::forceScreenReaderForTesting(p, false);
    CHECK(p.poll());
    CHECK_FALSE(ctx.screenReaderActive());
    nd::forceScreenReaderForTesting(p, true);
    CHECK(p.poll());
    CHECK(ctx.screenReaderActive());
    nd::forceScreenReaderForTesting(p, false);
    p.poll();
    CHECK_FALSE(ctx.screenReaderActive());

    // An action for a node not in the tree (no reader now) is dropped.
    shared.postAccessAction(idOf(b), AccessAction::Activate, {});
    p.poll();
    ctx.update(0);
    CHECK(clicks == 1);
    p.setWake(nullptr);
    ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("snapshots are published and read across threads") {
    Rig r;
    auto& label = at(r.canvas.add<Probe>(AccessRole::Slider, "Level", Size{100, 20}), 5, 5);
    label.set("0");
    r.activate();
    r.frame();
    std::atomic<bool> done{false};
    std::atomic<int> reads{0};
    std::atomic<int> bad{0};
    const WindowId w = r.win.id();
    std::thread reader([&] {
        while (!done.load(std::memory_order_acquire)) {
            const auto s = r.out->snapshot(w);
            if (!s) continue;
            // Walk it as the Java provider would: every child resolves, and the hit test agrees.
            for (const auto& n : s->nodes)
                for (int c : n.children)
                    if (!s->find(c)) bad.fetch_add(1);
            if (s->nodes.size() != 2) bad.fetch_add(1);
            if (s->hitTest(10, 10) != s->nodes.back().id) bad.fetch_add(1);
            reads.fetch_add(1);
            (void)r.out->takeEvents();
        }
    });
    r.out->setNotify([] {});
    for (int i = 1; i <= 300; ++i) {
        label.set(std::to_string(i));
        r.ctx.update(1.0);  // past the value throttle: each frame publishes
        r.ctx.render();
    }
    // Counted, not timed: the reader has seen at least one snapshot before stopping.
    while (reads.load() == 0) std::this_thread::yield();
    done.store(true, std::memory_order_release);
    reader.join();
    CHECK(bad.load() == 0);
    CHECK(nodeOf(*r.snap(), idOf(label)).info.value == "300");
}

namespace {

// A snapshot built by hand (pure): a window root (1) with a slider (2), a scroll area (3), a field
// (4) and a label (5).
nd::AccessSnapshot handSnapshot() {
    nd::AccessSnapshot s;
    auto add = [&s](int id, int parent, AccessRole role, std::initializer_list<AccessAction> actions) -> auto& {
        auto& n = s.nodes.emplace_back();
        n.id = id;
        n.parent = parent;
        n.node = {static_cast<std::uint64_t>(100 + id), 0};
        n.info.role = role;
        for (AccessAction a : actions) n.info.actions.add(a);
        return n;
    };
    add(1, nd::kAndroidHostViewId, AccessRole::Window, {}).children = {2, 3, 4, 5};
    add(2, 1, AccessRole::Slider, {AccessAction::Increment, AccessAction::Decrement});
    add(3, 1, AccessRole::ScrollArea, {AccessAction::ScrollForward, AccessAction::ScrollBackward});
    // "a" U+00E9 U+1F600 "b": byte offsets 0 1 3 7 8; UTF-16 0 1 2 4 5.
    add(4, 1, AccessRole::TextField, {AccessAction::SetText, AccessAction::SetSelection, AccessAction::Activate})
        .info.value = "a\xC3\xA9\xF0\x9F\x98\x80" "b";
    add(5, 1, AccessRole::Text, {});
    for (std::size_t i = 0; i < s.nodes.size(); ++i) s.index.emplace_back(s.nodes[i].id, static_cast<std::uint32_t>(i));
    return s;
}

}  // namespace

TEST_CASE("an Android action resolves against the node's own actions") {
    namespace aa = nd::android_action;
    const nd::AccessSnapshot s = handSnapshot();
    const auto request = [&s](int id, std::uint32_t action, int a0 = -1, int a1 = -1, std::string_view text = {}) {
        return nd::androidActionRequest(s, id, static_cast<int>(action), a0, a1, text);
    };
    // Unknown ids: none in the snapshot, the host, 0.
    CHECK_FALSE(request(99, aa::kClick));
    CHECK_FALSE(request(nd::kAndroidHostViewId, aa::kClick));
    CHECK_FALSE(request(0, aa::kClick));
    // An action the node does not list, and one with no AccessAction.
    CHECK_FALSE(request(2, aa::kClick));
    CHECK_FALSE(request(5, aa::kScrollForward));
    CHECK_FALSE(request(5, aa::kScrollBackward));
    CHECK_FALSE(request(4, aa::kAccessibilityFocus));
    CHECK_FALSE(request(4, 0x4000));  // ACTION_COPY

    // A scroll is an increment on a slider and a scroll on a scroll area.
    auto r = request(2, aa::kScrollForward);
    REQUIRE(r);
    CHECK(r->node == AccessNodeId{102, 0});
    CHECK(r->action == AccessAction::Increment);
    r = request(2, aa::kScrollBackward);
    REQUIRE(r);
    CHECK(r->action == AccessAction::Decrement);
    r = request(3, aa::kScrollForward);
    REQUIRE(r);
    CHECK(r->action == AccessAction::ScrollForward);
    CHECK(r->node == AccessNodeId{103, 0});
    r = request(3, aa::kScrollBackward);
    REQUIRE(r);
    CHECK(r->action == AccessAction::ScrollBackward);

    // SetText carries the text; a click carries nothing.
    r = request(4, aa::kSetText, 7, 8, "na\xC3\xAFve");
    REQUIRE(r);
    CHECK(r->action == AccessAction::SetText);
    CHECK(r->args.text == "na\xC3\xAFve");
    r = request(4, aa::kClick, 1, 2, "ignored");
    REQUIRE(r);
    CHECK(r->action == AccessAction::Activate);
    CHECK(r->args.text.empty());

    // SetSelection: UTF-16 offsets into the snapshot's value become UTF-8 bytes; the anchor may
    // follow the caret; inside the surrogate pair is the code point's start; negative stays -1.
    r = request(4, aa::kSetSelection, 4, 1);
    REQUIRE(r);
    CHECK(r->action == AccessAction::SetSelection);
    CHECK(r->args.selectionStart == 7);
    CHECK(r->args.selectionEnd == 1);
    r = request(4, aa::kSetSelection, 2, 5);
    REQUIRE(r);
    CHECK(r->args.selectionStart == 3);
    CHECK(r->args.selectionEnd == 8);
    r = request(4, aa::kSetSelection, 3, 99);
    REQUIRE(r);
    CHECK(r->args.selectionStart == 3);
    CHECK(r->args.selectionEnd == 8);
    r = request(4, aa::kSetSelection, -1, -1);
    REQUIRE(r);
    CHECK(r->args.selectionStart == -1);
    CHECK(r->args.selectionEnd == -1);
}

TEST_CASE("the Android out takes its notify hook at construction") {
    int notified = 0;
    auto out = std::make_shared<nd::AndroidAccessOut>([&notified] { ++notified; });
    Context ctx;
    Window& win = ctx.createWindow({.title = "Other", .size{100, 100}});
    win.root().add<Canvas>().add<Button>("OK");
    Platform p(ctx);
    nd::PlatformAccess::addSource(p, nd::makeAccessSource(ctx, out));
    ctx.setAccessibilityBridge(p.accessibility());
    nd::PlatformAccess::shared(p).postScreenReader(true);
    p.poll();
    ctx.update(0);
    CHECK(notified == 1);
    CHECK_FALSE(out->takeEvents().empty());
    ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("a destroyed Platform leaves the JNI side no Android out") {
    Context ctx;
    std::shared_ptr<nd::Shared> shared;
    {
        Platform p(ctx);
        shared = nd::PlatformAccess::sharedPtr(p);
        // Linux makes none; register one as the Android Platform's constructor does.
        shared->setAndroidAccess(std::make_shared<nd::AndroidAccessOut>());
        CHECK(shared->androidAccess() != nullptr);
    }
    // A JNI native holding the Shared after the Platform went reads nothing.
    CHECK(shared->androidAccess() == nullptr);
}
