// The Android snapshot (access_snapshot.cpp), the accessibility source (access_source.cpp) and the
// reader state and actions the Platform applies at poll.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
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

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/input_binding.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "marked_strings.hpp"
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
    AccessLive live = AccessLive::Off;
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
        out.live = live;
    }
};

template <class T>
T& at(T& w, float left, float top) {
    w.layout().offsets = {left, top, 0, 0};
    return w;
}

// An AccessOut that keeps every snapshot it would publish, through a SnapshotAccessOut.
struct Rig {
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    Canvas& canvas = win.root().add<Canvas>();
    Platform platform{ctx};
    std::shared_ptr<nd::SnapshotAccessOut> out;

    // Android's options by default.
    explicit Rig(nd::SnapshotOptions opts = {.dropLiveAnnouncements = true})
        : out(std::make_shared<nd::SnapshotAccessOut>(opts)) {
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

TEST_CASE("snapshot resolves the label") {
    Rig r;
    // The label follows the slider in the tree; a second control has the same one.
    auto& slider = at(r.canvas.add<Slider>(0.0f, 10.0f, 5.0f), 0, 0);
    auto& label = at(r.canvas.add<Label>("Volume"), 0, 40);
    auto& box = at(r.canvas.add<Checkbox>("Loud"), 0, 80);
    Window& other = r.ctx.createWindow({.title = "Other", .size{200, 100}});
    auto& away = other.root().add<Label>("Elsewhere");
    slider.setLabeledBy(&label);
    box.setLabeledBy(&label);
    r.activate();
    r.frame();

    // What the bridges read of a control: its label's id in the snapshot, and Android's packed one.
    const auto labelOf = [&r](const Widget& w) {
        const auto s = r.snap();
        const nd::AccessSnapshotNode& n = nodeOf(*s, idOf(w));
        const auto packed = nd::androidNode(*s, n.id);
        REQUIRE(packed);
        CHECK(nd::unpackAndroidNode(*packed).labeledBy == n.labeledBy);
        return n.labeledBy;
    };
    const auto nameOf = [&r](const Widget& w) { return nodeOf(*r.snap(), idOf(w)).info.name; };
    const int labelId = nodeOf(*r.snap(), idOf(label)).id;
    CHECK(labelOf(slider) == labelId);
    CHECK(labelOf(box) == labelId);
    CHECK(labelOf(label) == -1);
    CHECK(r.snap()->nodes.front().labeledBy == -1);

    // Hidden from screen readers, or not shown: the name stays, the relation goes.
    label.setAccessibilityHidden(true);
    r.frame();
    CHECK(nameOf(slider) == "Volume");
    CHECK(labelOf(slider) == -1);
    label.setAccessibilityHidden(false);
    r.frame();
    CHECK(labelOf(slider) == nodeOf(*r.snap(), idOf(label)).id);
    label.setVisible(false);
    r.frame();
    CHECK(nameOf(slider) == "Volume");
    CHECK(labelOf(slider) == -1);
    label.setVisible(true);

    // In another window, which has a snapshot of its own.
    slider.setLabeledBy(&away);
    r.frame();
    const auto there = r.out->snapshot(other.id());
    REQUIRE(there);
    nodeOf(*there, idOf(away));
    CHECK(nameOf(slider) == "Elsewhere");
    CHECK(labelOf(slider) == -1);

    // The snapshot's root, which Android shows as the host view.
    r.win.root().setLabel("Everything");
    slider.setLabeledBy(&r.win.root());
    r.frame();
    REQUIRE(r.snap()->nodes.front().node == idOf(r.win.root()));
    REQUIRE(nodeOf(*r.snap(), idOf(slider)).info.labeledBy == idOf(r.win.root()));
    CHECK(nameOf(slider) == "Everything");
    CHECK(labelOf(slider) == -1);

    // The app's own name is not the label's.
    slider.setLabeledBy(&label);
    slider.setAccessibleName("Loudness");
    r.frame();
    CHECK(labelOf(slider) == -1);
    slider.setAccessibleName("");
    r.frame();
    CHECK(labelOf(slider) == nodeOf(*r.snap(), idOf(label)).id);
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
    CHECK(events[0].id == nd::kAndroidHostViewId);  // the new window's root: the host view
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

// FR-I6: a live node is spoken by TalkBack through its liveRegion; its core Announcement would
// speak it a second time, so the Android out drops it. Context::announce's still go through.
TEST_CASE("the Android out drops a live node's announcement and keeps Context::announce") {
    Rig r;
    auto& status = at(r.canvas.add<Probe>(AccessRole::Status, "Status", Size{80, 10}), 0, 0);
    status.live = AccessLive::Polite;
    status.set("Idle");
    int notified = 0;
    r.out->setNotify([&] { ++notified; });
    r.activate();
    r.frame();
    (void)r.out->takeEvents();
    const int before = notified;

    status.set("Saving");
    r.frame();
    const auto events = r.out->takeEvents();
    bool changed = false;
    for (const auto& e : events) {
        CHECK(e.kind != AccessEvent::Kind::Announcement);
        changed = changed || e.kind == AccessEvent::Kind::NodeChanged || e.kind == AccessEvent::Kind::ValueChanged;
    }
    CHECK(changed);  // the content change TalkBack speaks the live region on
    CHECK(notified == before + 1);
    // The node keeps its liveRegion.
    CHECK(nd::unpackAndroidNode(*nd::androidNode(*r.snap(), nodeOf(*r.snap(), idOf(status)).id)).live ==
          AccessLive::Polite);

    // An app announcement has no node: it is queued and spoken.
    r.ctx.announce("Saved");
    r.frame();
    const auto announced = r.out->takeEvents();
    REQUIRE(announced.size() == 1);
    CHECK(announced[0].kind == AccessEvent::Kind::Announcement);
    CHECK(announced[0].text == "Saved");
    CHECK(notified == before + 2);
}

TEST_CASE("snapshot out keeps live announcements unless told to drop them") {
    for (const bool drop : {false, true}) {
        Rig r({.dropLiveAnnouncements = drop});
        auto& status = at(r.canvas.add<Probe>(AccessRole::Status, "Status", Size{80, 10}), 0, 0);
        status.live = AccessLive::Polite;
        status.set("Idle");
        r.out->setNotify([] {});
        r.activate();
        r.frame();
        (void)r.out->takeEvents();

        status.set("Saving");
        r.frame();
        bool announced = false;
        for (const auto& e : r.out->takeEvents()) announced = announced || e.kind == AccessEvent::Kind::Announcement;
        CHECK(announced == !drop);

        // Context::announce's (node {}) is queued either way.
        r.ctx.announce("Saved");
        r.frame();
        const auto app = r.out->takeEvents();
        REQUIRE(app.size() == 1);
        CHECK(app[0].kind == AccessEvent::Kind::Announcement);
        CHECK(app[0].text == "Saved");
    }
}

// Windows and Linux: a new name of the focused node has an event of its own, which the reader speaks.
TEST_CASE("snapshot out drops an announcement of the focused node's new name where told to") {
    using Kind = AccessEvent::Kind;
    for (const bool drop : {false, true}) {
        Rig r({.dropNameAnnouncements = drop});
        auto& a = at(r.canvas.add<Button>("Old"), 0, 0);
        auto& b = at(r.canvas.add<Button>("Other"), 0, 40);
        r.out->setNotify([] {});
        r.activate();
        a.focus();
        r.frame();
        (void)r.out->takeEvents();
        const auto said = [&] {
            r.frame();
            std::vector<std::string> out;
            for (const auto& e : r.out->takeEvents())
                if (e.kind == Kind::Announcement) out.push_back(e.text);
            return out;
        };
        using Said = std::vector<std::string>;
        a.setText("New");
        r.ctx.announce("New");
        CHECK(said() == (drop ? Said{} : Said{"New"}));
        // No new name, another text, or not the focused node's: nothing else says it.
        r.ctx.announce("New");
        CHECK(said() == Said{"New"});
        a.setText("Newer");
        r.ctx.announce("Saved");
        CHECK(said() == Said{"Saved"});
        b.setText("Else");
        r.ctx.announce("Else");
        CHECK(said() == Said{"Else"});
        // The focus moves to it in the same frame: its name is read for the focus, not as a change.
        b.setText("There");
        b.focus();
        r.ctx.announce("There");
        CHECK(said() == Said{"There"});
    }
}

TEST_CASE("a rebinding button is heard once as a capture starts and ends") {
    using Kind = AccessEvent::Kind;
    for (const bool namesSpoken : {false, true})
        for (const bool named : {false, true}) {
            INFO("names spoken ", namesSpoken, ", named ", named);
            Rig r({.dropNameAnnouncements = namesSpoken});
            auto& b = r.canvas.add<KeyBindingButton>(InputBinding{Key::W});
            if (named) b.setAccessibleName("Forward");
            const auto c = b.captured.connect([&](const std::optional<InputBinding>& got) {
                if (got) b.setBinding(got);
            });
            r.out->setNotify([] {});
            r.activate();
            b.focus();
            r.frame();
            (void)r.out->takeEvents();
            std::string name = nodeOf(*r.snap(), idOf(b)).info.name;
            // What a reader says: each announcement, and the focused node's new name where the
            // platform has an event for it that is spoken.
            const auto heard = [&] {
                r.frame();
                std::vector<std::string> out;
                for (const auto& e : r.out->takeEvents()) {
                    if (e.kind == Kind::Announcement) out.push_back(e.text);
                    const std::string& now = nodeOf(*r.snap(), idOf(b)).info.name;
                    if (e.kind != Kind::NodeChanged || now == name) continue;
                    name = now;
                    if (namesSpoken) out.push_back(now);
                }
                return out;
            };
            using Heard = std::vector<std::string>;
            const auto press = [&](Key k) {
                r.ctx.queueEvent(r.win.id(), KeyEvent{k, true, false, {}, k});
                r.ctx.queueEvent(r.win.id(), KeyEvent{k, false, false, {}, k});
            };
            press(Key::Enter);
            CHECK(heard() == Heard{"Press a key or button\u2026"});
            REQUIRE(b.capturing());
            press(Key::S);
            CHECK(heard() == Heard{"S"});
            REQUIRE_FALSE(b.capturing());
            press(Key::Enter);
            (void)heard();
            press(Key::Escape);
            CHECK(heard() == Heard{"S"});
        }
}

TEST_CASE("a dialog's title that is its name is left out where told to") {
    for (const bool leaveOut : {false, true}) {
        Rig r({.leaveOutDialogTitles = leaveOut});
        auto& dialog = r.win.overlay().add<Dialog>("Confirm");
        dialog.add<Label>("Confirm");  // a text of the app's own stays, whatever it says
        dialog.add<Button>("Yes");
        dialog.open();
        r.out->setNotify([] {});
        r.activate();
        r.frame();
        const AccessNodeId title{idOf(dialog).widget, 1};
        const auto s = r.snap();
        const nd::AccessSnapshotNode& box = nodeOf(*s, idOf(dialog));
        const auto shown = std::count_if(s->nodes.begin(), s->nodes.end(),
                                         [&](const nd::AccessSnapshotNode& n) { return n.node == title; });
        CHECK(shown == (leaveOut ? 0 : 1));
        CHECK(box.children.size() == (leaveOut ? 2u : 3u));
        // Every child is a node, and every node its parent's child.
        for (const nd::AccessSnapshotNode& n : s->nodes)
            for (const int c : n.children) {
                REQUIRE(s->find(c) != nullptr);
                CHECK(s->find(c)->parent == n.id);
            }
        // A point on the title is the dialog's where the title is left out.
        const AccessNode* part = r.ctx.accessibilityTree()->node(title);
        REQUIRE(part != nullptr);
        const auto px = nd::pixelRect(part->rect, r.win.dpiScale() * r.ctx.userScale());
        const nd::AccessSnapshotNode* hit = s->find(s->hitTest((px[0] + px[2]) / 2, (px[1] + px[3]) / 2));
        REQUIRE(hit != nullptr);
        CHECK(hit->node == (leaveOut ? idOf(dialog) : title));
    }
}

TEST_CASE("a dialog's title comes and goes with its name, and is told") {
    Rig r({.leaveOutDialogTitles = true});
    auto& dialog = r.win.overlay().add<Dialog>("Confirm");
    dialog.add<Button>("Yes");
    dialog.open();
    r.out->setNotify([] {});
    r.activate();
    r.frame();
    (void)r.out->takeEvents();
    const auto kids = [&] { return nodeOf(*r.snap(), idOf(dialog)).children.size(); };
    const auto told = [&](AccessEvent::Kind kind, int id) {
        int n = 0;
        for (const auto& e : r.out->takeEvents()) n += e.kind == kind && e.id == id ? 1 : 0;
        return n;
    };
    const int box = nodeOf(*r.snap(), idOf(dialog)).id;
    CHECK(kids() == 1);

    // A name of its own: the title says something else, and is there.
    dialog.setAccessibleName("Delete a file");
    r.frame();
    CHECK(kids() == 2);
    const auto s = r.snap();
    const nd::AccessSnapshotNode* first = s->find(nodeOf(*s, idOf(dialog)).children.front());
    REQUIRE(first != nullptr);
    CHECK(first->info.role == AccessRole::Heading);
    CHECK(first->info.name == "Confirm");
    CHECK(told(AccessEvent::Kind::TreeChanged, box) == 1);

    // The same again: gone.
    dialog.setTitle("Delete a file");
    r.frame();
    CHECK(kids() == 1);
    CHECK(told(AccessEvent::Kind::TreeChanged, box) == 1);

    // Both change together: still left out, no children changed, and the title's own change is not
    // told as another node's (the window's).
    dialog.setAccessibleName("");
    r.frame();
    (void)r.out->takeEvents();
    dialog.setTitle("Remove");
    r.frame();
    CHECK(kids() == 1);
    for (const auto& e : r.out->takeEvents()) {
        CHECK(e.id == box);
        CHECK(e.kind == AccessEvent::Kind::NodeChanged);
    }

    // No dialog for a reader any more: its title is there. And back.
    dialog.setAccessibleRole(AccessRole::Group);
    r.frame();
    CHECK(kids() == 2);
    CHECK(told(AccessEvent::Kind::TreeChanged, box) == 1);
    dialog.setAccessibleRole(AccessRole::Dialog);
    r.frame();
    CHECK(kids() == 1);
    CHECK(told(AccessEvent::Kind::TreeChanged, box) == 1);

    // No title any more: the tree's own TreeChanged is not told twice.
    dialog.setTitle("");
    r.frame();
    CHECK(kids() == 1);
    CHECK(told(AccessEvent::Kind::TreeChanged, box) == 1);
}

TEST_CASE("snapshot out lists the windows it published") {
    Rig r;
    Window& second = r.ctx.createWindow({.title = "Second", .size{100, 100}});
    second.root().add<Canvas>().add<Button>("Two");
    r.out->setNotify([] {});
    r.activate();
    r.frame();
    CHECK(r.out->windows().size() == 2);
    REQUIRE(r.out->snapshot(second.id()) != nullptr);
    r.platform.detach(second);
    CHECK(r.out->windows().size() == 1);
    CHECK(r.out->snapshot(second.id()) == nullptr);
}

TEST_CASE("the Platform applies the reader state and actions at poll") {
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    auto& b = win.root().add<Canvas>().add<Button>("OK");
    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    Platform p(ctx);
    // Windows has UI Automation's bridge, macOS NSAccessibility's and Linux AT-SPI's, which
    // addSource replaces below; other desktops have none. (A platform macro: WB_NATIVE_IOS_ACCESS
    // is private to widgetbox_native.)
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IOS)
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__linux__)
    CHECK(p.accessibility() == nullptr);
#endif
    // The smoke hook reads nothing for a null view.
    const nd::AccessElementsProbe probe = nd::accessElementsForTesting(nullptr, "OK");
    CHECK(probe.count == 0);
    CHECK(probe.firstLabel.empty());
    CHECK_FALSE(probe.hasLabel);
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

// A reader's action goes through a snapshot, and is requested by the host later.
TEST_CASE("a snapshot's action on a row is refused once the rows changed") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(std::vector<std::string>{"a", "b", "c"});
    const auto others = std::make_shared<StringListModel>(std::vector<std::string>{"x", "y"});
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 100};
    list.setModel(names);
    list.setEditable(true);
    auto& other = at(f.canvas.add<ListView>(), 0, 120);
    other.layout().preferred = Size{200, 100};
    other.setModel(others);
    f.activate();
    f.frame();
    f.frame();
    nd::Shared& shared = nd::PlatformAccess::shared(f.platform);
    // SetText on row `row`, as Android's performAction maps it against the latest snapshot.
    const auto request = [&](std::uint32_t row, std::string_view text) {
        const auto s = f.snap();
        const auto r = nd::androidActionRequest(*s, nodeOf(*s, {list.serial(), row + 1}).id,
                                                static_cast<int>(nd::android_action::kSetText), -1, -1, text);
        REQUIRE(r);
        return *r;
    };
    const auto post = [&](const nd::AccessRequest& r) {
        shared.postAccessAction(r.node, r.action, r.args, r.partsChange);
    };
    const auto all = [&] {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < names->rowCount(); ++i) out.push_back(names->at(i));
        return out;
    };
    using Names = std::vector<std::string>;

    // An unchanged view: accepted.
    post(request(1, "B"));
    f.platform.poll();
    f.frame();
    CHECK(all() == Names{"a", "B", "c"});
    f.frame();

    // A row inserted and described since: refused, in the queue or not yet in it.
    const nd::AccessRequest held = request(1, "no");
    post(held);
    names->insert(0, "0");
    f.frame();
    REQUIRE(nodeOf(*f.snap(), {list.serial(), 2}).info.name == "a");
    f.platform.poll();
    f.frame();
    CHECK(all() == Names{"0", "a", "B", "c"});
    post(held);
    f.platform.poll();
    f.frame();
    CHECK(all() == Names{"0", "a", "B", "c"});

    // The new snapshot's: accepted; so is one while another view changes.
    post(request(1, "A"));
    others->insert(0, "w");
    f.frame();
    f.platform.poll();
    f.frame();
    CHECK(all() == Names{"0", "A", "B", "c"});

    // The view itself takes its actions whatever its rows did.
    const auto s = f.snap();
    const nd::AccessSnapshotNode& view = nodeOf(*s, idOf(list));
    REQUIRE(view.info.actions.has(AccessAction::Focus));
    shared.postAccessAction(view.node, AccessAction::Focus, {}, view.partsChange);
    names->insert(0, "-");
    f.frame();
    f.platform.poll();
    f.frame();
    CHECK(list.hasFocus());
}

TEST_CASE("Android sets the text of a row only where that is the text it shows") {
    // Shows name + kind and edits the name.
    struct Shown : ListModel {
        std::string name = "Play", kind = "  (Button)";
        std::size_t rowCount() const override { return 1; }
        std::string text(std::size_t, std::size_t) const override { return name + kind; }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> editText(std::size_t, std::size_t) const override { return name; }
        std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string text) override {
            name = std::move(text);
            rowsChanged.emit(0, 1);
            return std::nullopt;
        }
    };
    Rig f;
    const auto model = std::make_shared<Shown>();
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 100};
    list.setModel(model);
    list.setEditable(true);
    f.activate();
    f.frame();
    f.frame();
    nd::Shared& shared = nd::PlatformAccess::shared(f.platform);
    const auto row = [&](const std::shared_ptr<const nd::AccessSnapshot>& s) -> const nd::AccessSnapshotNode& {
        return nodeOf(*s, {list.serial(), 1});
    };
    const auto request = [&](std::string_view text) {
        const auto s = f.snap();
        return nd::androidActionRequest(*s, row(s).id, static_cast<int>(nd::android_action::kSetText), -1, -1, text);
    };
    const auto offered = [&] {
        const auto s = f.snap();
        const auto bits = static_cast<std::uint32_t>(nd::packAndroidNode(row(s))[nd::android_node::kActions]);
        CHECK((bits & nd::android_action::kClick) != 0);  // the rest stays
        return (bits & nd::android_action::kSetText) != 0;
    };
    const auto show = [&](std::string kind) {
        model->kind = std::move(kind);
        model->rowsChanged.emit(0, 1);
        f.frame();
    };
    const auto run = [&] {
        f.platform.poll();
        f.frame();
    };

    // The node's text is "Play  (Button)", and so is all a client can send back changed.
    CHECK_FALSE(offered());
    CHECK_FALSE(request("Play  (Button)x"));
    CHECK(row(f.snap()).info.actions.has(AccessAction::SetText));  // the core's description has both
    CHECK(row(f.snap()).info.editText == "Play");

    // Shown as it is edited: as any row.
    show("");
    CHECK(offered());
    std::optional<nd::AccessRequest> r = request("Start");
    REQUIRE(r);
    shared.postAccessAction(r->node, r->action, r->args, r->partsChange);
    run();
    CHECK(model->name == "Start");
    f.frame();

    // Asked while it did, and the row shows more by the time the host takes it: refused, whether
    // it waited in the queue or comes from the old snapshot.
    r = request("Startx");
    REQUIRE(r);
    shared.postAccessAction(r->node, r->action, r->args, r->partsChange);
    show("  (Button)");
    run();
    CHECK(model->name == "Start");
    shared.postAccessAction(r->node, r->action, r->args, r->partsChange);
    run();
    CHECK(model->name == "Start");
    // Another action of that row is taken, and a client that reads the edit text may set it (UIA).
    int activated = 0;
    list.activated.connect([&](ItemKey) { ++activated; });
    shared.postAccessAction(r->node, AccessAction::Activate, {}, r->partsChange);
    nd::Shared::callWake(shared.queueAccessAction(r->node, AccessAction::SetText, {"Stop", 0, 0}, r->partsChange));
    run();
    CHECK(activated == 1);
    CHECK(model->name == "Stop");
}

TEST_CASE("a shown text is not saved over a row that came to show more since it was described") {
    // Shows name + kind and edits the name.
    struct Shown : ListModel {
        std::string name = "Play", kind;
        std::function<void()> inEditText;
        std::size_t rowCount() const override { return 2; }
        std::string text(std::size_t row, std::size_t) const override { return row == 0 ? name + kind : "other"; }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> editText(std::size_t row, std::size_t) const override {
            if (inEditText) inEditText();
            return row == 0 ? name : "other";
        }
        std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
            REQUIRE(row == 0);
            name = std::move(text);
            rowsChanged.emit(0, 1);
            return std::nullopt;
        }
    };
    Rig f;
    const auto model = std::make_shared<Shown>();
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 100};
    list.setModel(model);
    list.setEditable(true);
    f.activate();
    f.frame();
    f.frame();
    nd::Shared& shared = nd::PlatformAccess::shared(f.platform);
    const auto post = [&](std::string_view text, bool byShownText) {
        const auto s = f.snap();
        const nd::AccessSnapshotNode& row = nodeOf(*s, {list.serial(), 1});
        nd::Shared::callWake(shared.queueAccessAction(row.node, AccessAction::SetText, {std::string(text), 0, 0},
                                                      row.partsChange, byShownText));
    };
    const auto show = [&](std::string kind) {
        model->kind = std::move(kind);
        model->rowsChanged.emit(0, 1);
    };
    SUBCASE("before the host takes it") {
        post("Playx", true);
        show("  (Button)");
        f.platform.poll();
        f.frame();
        CHECK(model->name == "Play");
    }
    SUBCASE("before it runs") {
        post("Playx", true);
        f.platform.poll();
        show("  (Button)");
        f.frame();
        CHECK(model->name == "Play");
    }
    SUBCASE("by a job that runs before it") {
        post("Playx", true);
        f.ctx.post([&] { show("  (Button)"); });
        f.platform.poll();
        f.frame();
        CHECK(model->name == "Play");
    }
    SUBCASE("a row that shows what is edited by now takes it") {
        show("  (Button)");
        f.frame();
        show("");
        f.frame();
        post("Start", true);
        model->name = "Pla";  // renamed, still shown as edited
        model->rowsChanged.emit(0, 1);
        f.platform.poll();
        f.frame();
        CHECK(model->name == "Start");
    }
    SUBCASE("a client that reads the edit text may set it") {
        post("Start", false);
        show("  (Button)");
        f.platform.poll();
        f.frame();
        CHECK(model->name == "Start");
    }
    SUBCASE("the check removes the view") {
        post("Start", true);
        f.platform.poll();
        model->inEditText = [&] {
            model->inEditText = nullptr;
            list.remove(Transition::Immediate);
        };
        f.frame();
        f.frame();
        CHECK(model->name == "Play");
        CHECK(f.canvas.children().empty());
    }
}

TEST_CASE("a snapshot is renewed when only the rows' identity changed") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(std::vector<std::string>{"same", "same", "same"});
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 100};
    list.setModel(names);
    list.setEditable(true);
    f.activate();
    f.frame();
    f.frame();
    const auto before = f.snap();
    names->move(0, 1, 2);  // reads the same
    f.frame();
    const auto s = f.snap();
    const nd::AccessSnapshotNode& row = nodeOf(*s, {list.serial(), 2});
    CHECK(row.partsChange != nodeOf(*before, {list.serial(), 2}).partsChange);
    nd::PlatformAccess::shared(f.platform).postAccessAction(row.node, AccessAction::SetText, {"new", 0, 0},
                                                            row.partsChange);
    f.platform.poll();
    f.frame();
    CHECK(names->at(1) == "new");
    // Nothing changed: the snapshot stays.
    f.frame();
    const auto kept = f.snap();
    list.invalidatePaint();
    f.frame();
    CHECK(f.snap() == kept);
}

// What the elements of macOS and iOS ask, on a list whose rows change.
TEST_CASE("an element's actions reach the row that was read") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(std::vector<std::string>{"a", "b"});
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 60};
    list.setModel(names);
    auto& ok = at(f.canvas.add<Button>("OK"), 0, 100);
    int clicks = 0, activated = 0;
    ItemKey key = 0;
    ok.clicked.connect([&] { ++clicks; });
    list.activated.connect([&](ItemKey k) {
        key = k;
        ++activated;
    });
    auto& label = at(f.canvas.add<Label>("text"), 0, 140);
    f.activate();
    f.frame();
    f.frame();
    const auto bound = [&](AccessNodeId id) {
        wb::detail::AccessBinding b;
        b.bind(f.ctx, id);
        return b;
    };
    const auto row = bound({list.serial(), 2}), button = bound(idOf(ok)), text = bound(idOf(label));
    for (int i = 0; i < 40; ++i) {  // a live list
        names->insert(0, "new");
        names->insert(names->rowCount(), "last");
        if (i % 2 == 0) f.frame();
    }
    CHECK(nd::pressElement(f.ctx, row) == nd::ElementPress::Posted);
    f.frame();
    CHECK(activated == 1);
    CHECK(key == 41);
    // A scroll of the row reaches the list.
    list.setScrollOffset({0, 0});
    f.frame();
    f.frame();
    const float before = list.scrollOffset().y;
    CHECK(nd::requestElementUp(f.ctx, row, AccessAction::ScrollForward));
    f.frame();
    f.frame();
    CHECK(list.scrollOffset().y > before);
    CHECK_FALSE(nd::requestElementUp(f.ctx, row, AccessAction::Dismiss));
    names->remove(41);
    CHECK(nd::pressElement(f.ctx, row) == nd::ElementPress::Gone);
    CHECK(nd::requestElementUp(f.ctx, row, AccessAction::ScrollForward));  // the list is still there
    CHECK(nd::elementActions(f.ctx, row).empty());
    f.frame();
    CHECK(activated == 1);
    // Widgets.
    CHECK(nd::pressElement(f.ctx, button) == nd::ElementPress::Posted);
    f.frame();
    CHECK(clicks == 1);
    CHECK(nd::pressElement(f.ctx, text) == nd::ElementPress::NoAction);
}

TEST_CASE("an element's custom actions stay with what they were listed for") {
    Rig f;
    auto store = std::make_shared<TreeStore>();
    const ItemKey a = store->add(kRootItem, "a"), b = store->add(kRootItem, "b");
    store->add(a, "a1");
    store->add(b, "b1");
    auto& tree = at(f.canvas.add<TreeView>(), 0, 0);
    tree.layout().preferred = Size{200, 200};
    tree.setModel(store);
    f.activate();
    f.frame();
    f.frame();
    wb::detail::AccessBinding row;
    row.bind(f.ctx, {tree.serial(), 2});
    const std::vector<nd::ElementAction> actions = nd::elementActions(f.ctx, row);
    REQUIRE_FALSE(actions.empty());
    REQUIRE(actions[0].action == AccessAction::Expand);
    CHECK(actions[0].name == "Expand");
    tree.expand(a);  // b is the third row now
    f.frame();
    CHECK(actions[0].target.request(f.ctx, actions[0].action));
    f.frame();
    CHECK(tree.isExpanded(b));
    // Its own actions now.
    const std::vector<nd::ElementAction> now = nd::elementActions(f.ctx, row);
    REQUIRE_FALSE(now.empty());
    CHECK(now[0].action == AccessAction::Collapse);
}

namespace {

// A list whose rows can be dismissed themselves.
struct ClosableRows : ListView {
protected:
    void describeAccessibilityPart(int index, AccessInfo& out) const override {
        ListView::describeAccessibilityPart(index, out);
        out.actions.add(AccessAction::Dismiss);
    }
};

std::vector<std::string> manyNames() { return std::vector<std::string>(40, "name"); }

wb::detail::AccessBinding boundTo(Context& c, AccessNodeId id) {
    wb::detail::AccessBinding b;
    b.bind(c, id);
    REQUIRE(b.node(c) == id);
    return b;
}

}  // namespace

TEST_CASE("an element whose row is gone still scrolls its list") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(manyNames());
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 60};
    list.setModel(names);
    int activated = 0;
    list.activated.connect([&](ItemKey) { ++activated; });
    f.activate();
    f.frame();
    f.frame();
    const auto row = boundTo(f.ctx, {list.serial(), 2});
    SUBCASE("a reset") { names->setRows(manyNames()); }
    SUBCASE("a reset, described") {
        names->setRows(manyNames());
        f.frame();
        f.frame();
    }
    SUBCASE("the row was dropped") { names->remove(0, 2); }
    SUBCASE("the row was dropped, described") {
        names->remove(0, 2);
        f.frame();
        f.frame();
    }
    CHECK_FALSE(row.node(f.ctx));
    const float before = list.scrollOffset().y;
    CHECK(nd::requestElementUp(f.ctx, row, AccessAction::ScrollForward));
    f.frame();
    f.frame();
    const float after = list.scrollOffset().y;
    CHECK(after > before);
    CHECK(nd::requestElementUp(f.ctx, row, AccessAction::ScrollBackward));
    f.frame();
    f.frame();
    CHECK(list.scrollOffset().y < after);
    // The row's own actions reach nothing: not the row at its number, not the list.
    CHECK(nd::pressElement(f.ctx, row) == nd::ElementPress::Gone);
    CHECK_FALSE(nd::requestElementUp(f.ctx, row, AccessAction::Activate));
    CHECK_FALSE(row.request(f.ctx, AccessAction::Activate));
    f.frame();
    CHECK(activated == 0);
}

TEST_CASE("an element whose row is gone still escapes from the dialog around its list") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(manyNames());
    auto& dialog = f.win.overlay().add<Dialog>("Pick");
    ListView* list = nullptr;
    bool closable = false;
    SUBCASE("plain rows") { list = &dialog.add<ListView>(); }
    SUBCASE("rows with a Dismiss of their own") {
        list = &dialog.add<ClosableRows>();
        closable = true;
    }
    list->layout().preferred = Size{200, 60};
    list->setModel(names);
    dialog.open();
    f.activate();
    f.frame();
    f.frame();
    const auto row = boundTo(f.ctx, {list->serial(), 2});
    names->setRows(manyNames());
    f.frame();
    f.frame();
    REQUIRE_FALSE(row.node(f.ctx));
    // What was asked of the row is not asked of the dialog instead.
    CHECK(nd::requestElementUp(f.ctx, row, AccessAction::Dismiss) == !closable);
    f.frame();
    CHECK(dialog.isOpen() == closable);
}

TEST_CASE("an element whose row is gone keeps the custom actions of the containers above") {
    Rig f;
    auto store = std::make_shared<TreeStore>();
    const ItemKey a = store->add(kRootItem, "a"), b = store->add(kRootItem, "b");
    store->add(a, "a1");
    store->add(b, "b1");
    auto& menu = f.win.overlay().add<Menu>();
    menu.addAction("Sort", [] {});
    auto& tree = at(f.canvas.add<TreeView>(), 0, 0);
    tree.layout().preferred = Size{200, 200};
    tree.setAccessibleName("Files");
    tree.setModel(store);
    tree.setContextMenu(&menu);
    f.activate();
    f.frame();
    f.frame();
    const auto row = boundTo(f.ctx, {tree.serial(), 1});
    REQUIRE(nd::elementActions(f.ctx, row).size() == 2);  // Expand, and the tree's menu
    store->remove(a);  // b has its number now, and can be expanded too
    SUBCASE("before the update") {}
    SUBCASE("described") {
        f.frame();
        f.frame();
    }
    const std::vector<nd::ElementAction> now = nd::elementActions(f.ctx, row);
    REQUIRE(now.size() == 1);
    CHECK(now[0].action == AccessAction::ShowMenu);
    CHECK(now[0].name == "Files: Menu");
    CHECK_FALSE(nd::requestElementUp(f.ctx, row, AccessAction::Expand));
    CHECK(now[0].target.request(f.ctx, now[0].action));
    f.frame();
    CHECK(menu.isOpen());
    CHECK_FALSE(tree.isExpanded(b));
}

TEST_CASE("an element whose row is gone never reaches a row around its list") {
    Rig f;
    const auto inner = std::make_shared<StringListModel>(manyNames());
    auto& outer = at(f.canvas.add<ListView>(), 0, 0);
    outer.layout().preferred = Size{200, 200};
    outer.setRowHeight(80);
    outer.setDelegate({.create = [](ViewItem& item) -> Widget& { return item.add<ListView>(); }, .bind = {}});
    outer.setModel(std::make_shared<StringListModel>(std::vector<std::string>{"one", "two"}));
    int activated = 0;
    outer.activated.connect([&](ItemKey) { ++activated; });
    f.activate();
    f.frame();
    f.frame();
    ViewItem* item = outer.itemAt(0);
    REQUIRE(item != nullptr);
    auto* list = dynamic_cast<ListView*>(item->content());
    REQUIRE(list != nullptr);
    list->setModel(inner);
    f.frame();
    f.frame();
    const auto row = boundTo(f.ctx, {list->serial(), 1});
    inner->setRows({});
    f.frame();
    f.frame();
    CHECK_FALSE(nd::requestElementUp(f.ctx, row, AccessAction::Activate));
    // Made when the row was gone already: nothing is known of its own actions.
    wb::detail::AccessBinding unread;
    unread.bind(f.ctx, {list->serial(), 1});
    CHECK_FALSE(nd::requestElementUp(f.ctx, unread, AccessAction::Activate));
    f.frame();
    CHECK(activated == 0);
}

TEST_CASE("an element whose list is gone reaches nothing") {
    Rig f;
    const auto names = std::make_shared<StringListModel>(manyNames());
    auto& dialog = f.win.overlay().add<Dialog>("Pick");
    auto& list = dialog.add<ListView>();
    list.layout().preferred = Size{200, 60};
    list.setModel(names);
    dialog.open();
    f.activate();
    f.frame();
    f.frame();
    const auto row = boundTo(f.ctx, {list.serial(), 2}), whole = boundTo(f.ctx, idOf(list));
    SUBCASE("removed") { list.remove(Transition::Immediate); }
    SUBCASE("removed after its row") {
        names->setRows({});
        list.remove(Transition::Immediate);
    }
    SUBCASE("hidden") { list.setVisible(false); }
    f.frame();
    f.frame();
    for (const auto* element : {&row, &whole}) {
        CHECK_FALSE(nd::requestElementUp(f.ctx, *element, AccessAction::ScrollForward));
        CHECK_FALSE(nd::requestElementUp(f.ctx, *element, AccessAction::Dismiss));
        CHECK(nd::elementActions(f.ctx, *element).empty());
        CHECK(nd::pressElement(f.ctx, *element) == nd::ElementPress::Gone);
    }
    f.frame();
    CHECK(dialog.isOpen());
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

TEST_CASE("an Android click on a focus-only node focuses it") {
    namespace aa = nd::android_action;
    nd::AccessSnapshot s;
    auto& root = s.nodes.emplace_back();
    root.id = 1;
    root.children = {2};
    auto& field = s.nodes.emplace_back();
    field.id = 2;
    field.parent = 1;
    field.node = {102, 0};
    field.info.role = AccessRole::TextField;
    field.info.actions.add(AccessAction::Focus);
    field.info.actions.add(AccessAction::SetText);
    for (std::size_t i = 0; i < s.nodes.size(); ++i) s.index.emplace_back(s.nodes[i].id, static_cast<std::uint32_t>(i));
    const auto r = nd::androidActionRequest(s, 2, static_cast<int>(aa::kClick), -1, -1, {});
    REQUIRE(r);
    CHECK(r->node == AccessNodeId{102, 0});
    CHECK(r->action == AccessAction::Focus);
    // A node with neither refuses the click.
    s.nodes[1].info.actions = {};
    CHECK_FALSE(nd::androidActionRequest(s, 2, static_cast<int>(aa::kClick), -1, -1, {}));
}

TEST_CASE("the Android out takes its notify hook at construction") {
    int notified = 0;
    auto out = nd::makeAndroidSnapshotOut([&notified] { ++notified; });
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
        shared->setAndroidAccess(nd::makeAndroidSnapshotOut({}));
        CHECK(shared->androidAccess() != nullptr);
    }
    // A JNI native holding the Shared after the Platform went reads nothing.
    CHECK(shared->androidAccess() == nullptr);
}

TEST_CASE("a11yNode packing round-trips through the pure packer") {
    namespace aa = nd::android_action;
    nd::AccessSnapshotNode n;
    n.id = 7;
    n.parent = 3;
    n.info.role = AccessRole::TextField;
    n.info.states.focusable = true;
    n.info.states.focused = true;
    n.info.states.password = true;
    n.info.states.readOnly = true;
    n.info.states.multiline = true;
    n.info.states.invalid = true;
    n.info.actions.add(AccessAction::Activate);
    n.info.actions.add(AccessAction::SetText);
    n.info.actions.add(AccessAction::SetSelection);
    n.info.live = AccessLive::Assertive;
    n.info.rowCount = 4;
    n.info.columnCount = -1;
    n.info.rowIndex = 2;
    n.info.columnIndex = 0;
    n.rectPx = {-5, 10, 300, 2000000000};
    n.selectionStart16 = 4;
    n.selectionEnd16 = 1;
    n.labeledBy = 9;

    const std::vector<int> packed = nd::packAndroidNode(n);
    REQUIRE(packed.size() == static_cast<std::size_t>(nd::android_node::kSize));
    CHECK(packed[nd::android_node::kParent] == 3);
    // WidgetBoxAccessibility.F_INVALID's bit.
    CHECK((static_cast<std::uint32_t>(packed[nd::android_node::kFlags]) & nd::android_flag::kInvalid) != 0u);
    CHECK(nd::android_flag::kInvalid == 1u << 14);
    CHECK(packed[nd::android_node::kActions] == static_cast<int>(aa::kClick | aa::kSetText | aa::kSetSelection));
    const nd::AndroidNodeFields f = nd::unpackAndroidNode(packed);
    CHECK(f.parent == 3);
    CHECK(f.role == AccessRole::TextField);
    CHECK(f.states == n.info.states);
    CHECK(f.editableText);
    CHECK_FALSE(f.image);
    CHECK_FALSE(f.header);
    CHECK_FALSE(f.range);
    CHECK(f.actions == (aa::kClick | aa::kSetText | aa::kSetSelection));
    CHECK(f.rectPx == n.rectPx);
    CHECK(f.rowCount == 4);
    CHECK(f.columnCount == -1);
    CHECK(f.rowIndex == 2);
    CHECK(f.columnIndex == 0);
    CHECK(f.selectionStart16 == 4);
    CHECK(f.selectionEnd16 == 1);
    CHECK(f.live == AccessLive::Assertive);
    // WidgetBoxAccessibility.N_LABELED_BY's index.
    CHECK(nd::android_node::kLabeledBy == 15);
    CHECK(packed[nd::android_node::kLabeledBy] == 9);
    CHECK(f.labeledBy == 9);

    // Every state flag on its own survives, and none leaks into another.
    bool AccessStates::*const flags[] = {&AccessStates::disabled, &AccessStates::focusable, &AccessStates::focused,
                                         &AccessStates::checkable, &AccessStates::checked, &AccessStates::mixed,
                                         &AccessStates::selectable, &AccessStates::selected, &AccessStates::expandable,
                                         &AccessStates::expanded, &AccessStates::readOnly, &AccessStates::modal,
                                         &AccessStates::password, &AccessStates::multiline,
                                         &AccessStates::invalid};
    for (bool AccessStates::*flag : flags) {
        nd::AccessSnapshotNode one;
        one.info.states.*flag = true;
        CHECK(nd::unpackAndroidNode(nd::packAndroidNode(one)).states == one.info.states);
    }
    // The derived flags: an image, a header, a range; the slider is not editable text.
    nd::AccessSnapshotNode img;
    img.info.role = AccessRole::Image;
    CHECK(nd::unpackAndroidNode(nd::packAndroidNode(img)).image);
    nd::AccessSnapshotNode header;
    header.info.role = AccessRole::ColumnHeader;
    CHECK(nd::unpackAndroidNode(nd::packAndroidNode(header)).header);
    header.info.role = AccessRole::Heading;
    CHECK(nd::unpackAndroidNode(nd::packAndroidNode(header)).header);
    CHECK(nd::unpackAndroidNode(nd::packAndroidNode(header)).role == AccessRole::Heading);
    header.info.role = AccessRole::Link;
    CHECK_FALSE(nd::unpackAndroidNode(nd::packAndroidNode(header)).header);
    nd::AccessSnapshotNode slider;
    slider.info.role = AccessRole::Slider;
    slider.info.range = AccessRange{0, 100, 50, 1};
    slider.info.actions.add(AccessAction::Increment);
    const nd::AndroidNodeFields sf = nd::unpackAndroidNode(nd::packAndroidNode(slider));
    CHECK(sf.range);
    CHECK_FALSE(sf.editableText);
    CHECK(sf.actions == aa::kScrollForward);
    CHECK(sf.live == AccessLive::Off);
    CHECK(sf.selectionStart16 == -1);
    CHECK(sf.labeledBy == -1);
    // A short array unpacks to the defaults (the JNI side never makes one; Java checks the size).
    CHECK(nd::unpackAndroidNode(std::vector<int>{1, 2}).parent == nd::kAndroidHostViewId);
}

TEST_CASE("the JNI reads of a snapshot: the host stands for the root") {
    nd::AccessSnapshot s = handSnapshot();
    s.nodes[0].rectPx = {0, 0, 400, 300};
    s.nodes[1].rectPx = {10, 10, 110, 30};
    s.nodes[4].rectPx = {10, 40, 110, 60};
    s.focus = 4;
    // The host's children are the root's; the root itself is not a virtual view.
    CHECK(nd::androidChildren(s, nd::kAndroidHostViewId) == std::vector<int>{2, 3, 4, 5});
    CHECK_FALSE(nd::androidChildren(s, 1));
    CHECK(nd::androidChildren(s, 2) == std::vector<int>{});
    CHECK_FALSE(nd::androidChildren(s, 99));
    CHECK_FALSE(nd::androidNode(s, 1));
    CHECK_FALSE(nd::androidNode(s, 99));
    CHECK_FALSE(nd::androidNode(s, nd::kAndroidHostViewId));
    // A child of the root has the host as its parent; the focused node says so.
    const auto field = nd::androidNode(s, 4);
    REQUIRE(field);
    const nd::AndroidNodeFields f = nd::unpackAndroidNode(*field);
    CHECK(f.parent == nd::kAndroidHostViewId);
    CHECK(f.states.focused);
    CHECK(f.editableText);
    const auto slider = nd::androidNode(s, 2);
    REQUIRE(slider);
    CHECK_FALSE(nd::unpackAndroidNode(*slider).states.focused);
    // Hit test: a node, the root (the host: -1) and outside (-1).
    CHECK(nd::androidHit(s, 20, 20) == 2);
    CHECK(nd::androidHit(s, 300, 200) == nd::kAndroidHostViewId);
    CHECK(nd::androidHit(s, 500, 500) == nd::kAndroidHostViewId);
    // Input focus: the snapshot's, the host's -1 for none or the root.
    CHECK(nd::androidFocus(s) == 4);
    s.focus = 1;
    CHECK(nd::androidFocus(s) == nd::kAndroidHostViewId);
    s.focus = -1;
    CHECK(nd::androidFocus(s) == nd::kAndroidHostViewId);
    // An empty snapshot (the window lost its root).
    const nd::AccessSnapshot empty;
    CHECK(nd::androidChildren(empty, nd::kAndroidHostViewId) == std::vector<int>{});
    CHECK(nd::androidHit(empty, 0, 0) == nd::kAndroidHostViewId);
}

TEST_CASE("events naming a window root name the host view") {
    Rig r;
    auto& b = at(r.canvas.add<Button>("OK"), 0, 0);
    r.out->setNotify([] {});
    r.activate();
    r.frame();
    // A new window: TreeChanged of its root, which is no virtual view.
    auto events = r.out->takeEvents();
    const auto s = r.snap();
    bool rootTree = false;
    for (const auto& e : events) {
        CAPTURE(static_cast<int>(e.kind));
        CHECK(e.id != s->nodes[0].id);
        if (e.kind == AccessEvent::Kind::TreeChanged && e.id == nd::kAndroidHostViewId) rootTree = true;
    }
    CHECK(rootTree);

    // A change of the root's children: a new button joins the root (the Canvas is no node).
    auto& added = at(r.canvas.add<Button>("New"), 0, 40);
    r.frame();
    events = r.out->takeEvents();
    const auto s2 = r.snap();
    REQUIRE(s2->nodes[0].id == s->nodes[0].id);
    CHECK(std::find(s2->nodes[0].children.begin(), s2->nodes[0].children.end(), nodeOf(*s2, idOf(added)).id) !=
          s2->nodes[0].children.end());
    REQUIRE_FALSE(events.empty());
    rootTree = false;
    for (const auto& e : events) {
        CHECK(e.id != s2->nodes[0].id);
        if (e.kind == AccessEvent::Kind::TreeChanged && e.id == nd::kAndroidHostViewId) rootTree = true;
    }
    CHECK(rootTree);

    // A node that is not a root keeps its own id.
    b.setText("Renamed");
    r.frame();
    events = r.out->takeEvents();
    bool own = false;
    for (const auto& e : events) {
        CHECK(e.id != s2->nodes[0].id);
        own = own || e.id == nodeOf(*r.snap(), idOf(b)).id;
    }
    CHECK(own);

    // An announcement only (no rebuild) still maps against the published snapshot.
    r.ctx.announce("Hi");
    r.frame();
    events = r.out->takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].id == nd::kAndroidHostViewId);
}

TEST_CASE("a snapshot keeps the texts it was built with") {
    CHECK(nd::AccessSnapshot{}.strings != nullptr);
    Rig r;
    at(r.canvas.add<Button>("OK"), 0, 0);
    r.activate();
    r.frame();
    const std::shared_ptr<const nd::AccessSnapshot> english = r.snap();
    CHECK(english->strings == r.ctx.sharedStrings());
    CHECK(english->strings->get(StringId::AccessActionEdit) == "Edit");

    r.ctx.setStrings(markedStrings());
    // Until the flush the published one stands, whole and in English.
    CHECK(r.snap() == english);
    r.frame();
    const std::shared_ptr<const nd::AccessSnapshot> marked = r.snap();
    REQUIRE(marked != english);
    CHECK(marked->strings == r.ctx.sharedStrings());
    CHECK(marked->strings->get(StringId::AccessActionEdit) == "<Edit>");
    CHECK(english->strings->get(StringId::AccessActionEdit) == "Edit");
}

TEST_CASE("a new language alone tells a running reader to ask again") {
    using K = AccessEvent::Kind;
    Rig r;
    // Nothing in this window says a text of the library: every node stays equal.
    at(r.canvas.add<Probe>(AccessRole::Cell, "A1", Size{40, 10}), 0, 0);
    int notified = 0;
    r.out->setNotify([&] { ++notified; });
    r.activate();
    r.frame();
    (void)r.out->takeEvents();
    const std::shared_ptr<const nd::AccessSnapshot> before = r.snap();
    notified = 0;

    r.ctx.setStrings(markedStrings());
    r.frame();
    CHECK(notified == 1);
    const std::vector<nd::SnapshotEvent> events = r.out->takeEvents();
    REQUIRE(events.size() == 1);
    // On Android the content change of the host view, which drops what the reader kept of it; on the
    // others a change of the window's structure or layout.
    CHECK(events[0].kind == K::TreeChanged);
    CHECK(events[0].id == nd::kAndroidHostViewId);
    const std::shared_ptr<const nd::AccessSnapshot> after = r.snap();
    REQUIRE(after->nodes.size() == before->nodes.size());
    for (std::size_t i = 0; i < after->nodes.size(); ++i) {
        CHECK(after->nodes[i].id == before->nodes[i].id);
        CHECK(after->nodes[i].info == before->nodes[i].info);
    }

    // Once: a still frame says nothing.
    r.frame();
    CHECK(notified == 1);
    CHECK(r.out->takeEvents().empty());
}

namespace {

// A row with a menu.
struct MenuProbe : Widget {
    Size measure(Size) override { return {40, 10}; }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        out.role = AccessRole::ListItem;
        out.name = "Row";
        out.actions.add(AccessAction::ShowMenu);
    }
};

}  // namespace

TEST_CASE("an element's custom actions are named in the app's language now") {
    Rig r;
    auto& list = at(r.canvas.add<Probe>(AccessRole::List, "Files", Size{100, 100}), 0, 0);
    auto& row = list.add<MenuProbe>();
    r.activate();
    r.frame();
    wb::detail::AccessBinding element;
    element.bind(r.ctx, idOf(row));
    std::vector<nd::ElementAction> actions = nd::elementActions(r.ctx, element);
    REQUIRE(actions.size() == 1);
    CHECK(actions[0].name == "Menu");
    r.ctx.setStrings(markedStrings());
    r.frame();
    actions = nd::elementActions(r.ctx, element);
    REQUIRE(actions.size() == 1);
    CHECK(actions[0].name == "<Menu>");
}

TEST_CASE("a sideways swipe on an area laid out right to left goes the way that the finger does") {
    namespace is = nd::ios_scroll;
    for (const bool rtl : {false, true}) {
        CAPTURE(rtl);
        Rig f;
        f.ctx.setLayoutDirection(rtl ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight);
        // A strip that pages sideways inside an area that pages down.
        auto& page = at(f.canvas.add<ScrollArea>(), 0, 0);
        page.layout().preferred = Size{200, 150};
        auto& strip = page.add<ScrollArea>();
        strip.setDirections(true, false);
        strip.layout().preferred = Size{200, 50};
        auto& row = strip.add<Row>();
        auto& first = row.add<Button>("first");
        first.layout().preferred = Size{900, 40};
        auto& below = page.add<Button>("below");
        below.layout().preferred = Size{100, 900};
        f.activate();
        f.frame();
        f.frame();
        const auto bound = [&](AccessNodeId id) {
            wb::detail::AccessBinding b;
            b.bind(f.ctx, id);
            return b;
        };
        const auto inStrip = bound(idOf(first)), inPage = bound(idOf(below));
        const auto swipe = [&](const wb::detail::AccessBinding& on, int direction) {
            const bool asked = nd::scrollElement(f.ctx, on, direction);
            f.frame();
            f.frame();
            return asked;
        };
        const int onwards = rtl ? is::kRight : is::kLeft, back = rtl ? is::kLeft : is::kRight;
        CHECK(swipe(inStrip, onwards));
        const float x = strip.scrollOffset().x;
        CHECK(x > 0);
        CHECK(page.scrollOffset().y == 0);
        CHECK(swipe(inStrip, back));
        CHECK(strip.scrollOffset().x < x);
        CHECK(swipe(inStrip, is::kNext));  // reading order in both
        CHECK(strip.scrollOffset().x == x);
        CHECK(swipe(inStrip, is::kPrevious));
        // At its start the strip does not take the swipe back, and the area around it is one that pages
        // down: there a swipe to the left goes on in both directions.
        CHECK(strip.scrollOffset().x == 0);
        CHECK(swipe(inStrip, is::kLeft));
        CHECK((page.scrollOffset().y > 0) == rtl);
        CHECK((strip.scrollOffset().x > 0) == !rtl);
        CHECK(swipe(inPage, is::kRight) == rtl);
        CHECK(swipe(inPage, is::kLeft));
        CHECK(page.scrollOffset().y > 0);
        CHECK(swipe(inPage, is::kRight));
        CHECK(page.scrollOffset().y == 0);
        CHECK(swipe(inPage, is::kDown));
        CHECK(page.scrollOffset().y > 0);
        CHECK(swipe(inPage, is::kUp));
        CHECK_FALSE(swipe(inPage, 0));
        CHECK_FALSE(swipe(inPage, 7));
    }
}

TEST_CASE("a swipe on a row that is gone still scrolls its list") {
    namespace is = nd::ios_scroll;
    Rig f;
    f.ctx.setLayoutDirection(LayoutDirection::RightToLeft);
    std::vector<std::string> names;
    for (int i = 0; i < 40; ++i) names.push_back("row " + std::to_string(i));
    const auto model = std::make_shared<StringListModel>(names);
    auto& list = at(f.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 60};
    list.setModel(model);
    f.activate();
    f.frame();
    f.frame();
    wb::detail::AccessBinding row;
    row.bind(f.ctx, {list.serial(), 2});
    model->remove(1);
    CHECK(nd::scrollElement(f.ctx, row, is::kLeft));  // it pages down
    f.frame();
    f.frame();
    CHECK(list.scrollOffset().y > 0);
}
