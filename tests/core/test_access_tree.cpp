#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using Kind = wb::AccessEvent::Kind;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }

// A slider-like node: role Slider, name "Volume", the value text it is given.
struct ValueProbe : wb::Widget {
    std::string valueText = "0";
    void set(std::string v) {
        valueText = std::move(v);
        invalidatePaint();
    }
    wb::Size measure(wb::Size) override { return {40, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Slider;
        out.name = "Volume";
        out.value = valueText;
    }
};

// A live status node: its name, and a value it is given.
struct LiveProbe : wb::Widget {
    std::string valueText;
    void set(std::string v) {
        valueText = std::move(v);
        invalidatePaint();
    }
    wb::Size measure(wb::Size) override { return {40, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Status;
        out.name = "Saved";
        out.value = valueText;
        out.live = wb::AccessLive::Polite;
    }
};

// A view with two realised rows (parts) that describes any row below 100 on demand.
struct PartsProbe : wb::Widget {
    mutable int describedFifty = 0;
    int activatedPart = -1;
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::List;
        out.name = "Rows";
    }
    int accessibilityPartCount() const override { return 2; }
    int accessibilityPartLimit() const override { return 100; }
    void describeAccessibilityPart(int index, wb::AccessInfo& out) const override {
        if (index == 50) ++describedFifty;
        out.role = wb::AccessRole::ListItem;
        out.name = "Row " + std::to_string(index);
        out.actions.add(wb::AccessAction::Activate);
    }
    wb::Rect accessibilityPartRect(int index) const override {
        return {bounds().x, bounds().y + 10.f * static_cast<float>(index), bounds().w, 10};
    }
    bool performAccessibilityPartAction(int index, wb::AccessAction, const wb::AccessArgs&) override {
        activatedPart = index;
        return true;
    }
    bool accessibilityHidesChildren() const override { return true; }
};

// A tab bar whose parts index a vector with at(): a call past the end throws, so any call with an
// index outside the part contract fails the test.
struct TabsProbe : wb::Widget {
    std::vector<std::string> tabs{"One", "Two", "Three"};
    std::vector<int> activated;
    bool blankLast = false;  // the last tab describes nothing at all
    void shrink() {
        tabs.pop_back();
        invalidatePaint();
    }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::TabList;
        out.name = "Tabs";
    }
    int accessibilityPartCount() const override { return static_cast<int>(tabs.size()); }
    void describeAccessibilityPart(int index, wb::AccessInfo& out) const override {
        const std::string& name = tabs.at(static_cast<std::size_t>(index));
        if (blankLast && static_cast<std::size_t>(index) + 1 == tabs.size()) return;
        out.role = wb::AccessRole::Tab;
        out.name = name;
        out.actions.add(wb::AccessAction::Activate);
    }
    wb::Rect accessibilityPartRect(int index) const override {
        (void)tabs.at(static_cast<std::size_t>(index));
        return {bounds().x + 20.f * static_cast<float>(index), bounds().y, 20, 10};
    }
    bool performAccessibilityPartAction(int index, wb::AccessAction, const wb::AccessArgs&) override {
        (void)tabs.at(static_cast<std::size_t>(index));
        activated.push_back(index);
        return true;
    }
};

// A virtualised view: 2 realised rows (the count), 10 rows in all (the limit). Row 5 describes
// nothing, and is still a row.
struct VirtualProbe : wb::Widget {
    int activatedRow = -1;
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::List;
        out.name = "Virtual";
    }
    int accessibilityPartCount() const override { return 2; }
    int accessibilityPartLimit() const override { return 10; }
    void describeAccessibilityPart(int index, wb::AccessInfo& out) const override {
        REQUIRE(index >= 0);
        REQUIRE(index < 10);
        if (index == 5) return;
        out.role = wb::AccessRole::ListItem;
        out.name = "Row " + std::to_string(index);
        out.actions.add(wb::AccessAction::Activate);
    }
    bool performAccessibilityPartAction(int index, wb::AccessAction, const wb::AccessArgs&) override {
        REQUIRE(index >= 0);
        REQUIRE(index < 10);
        activatedRow = index;
        return true;
    }
};

// A virtualised view whose parts are identified by absolute index: 12 parts in all (the limit),
// the realised ones [first, first + 4). An odd part is a child of the even part before it (a
// row's cell), an even part a child of the view (a row).
struct WindowedProbe : wb::Widget {
    int first = 4;
    void scrollTo(int f) {
        first = f;
        invalidatePaint();
    }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Table;
        out.name = "Windowed";
    }
    int accessibilityFirstPart() const override { return first; }
    int accessibilityPartCount() const override { return 4; }
    int accessibilityPartLimit() const override { return 12; }
    int accessibilityPartParent(int index) const override { return index % 2 == 1 ? index - 1 : -1; }
    void describeAccessibilityPart(int index, wb::AccessInfo& out) const override {
        REQUIRE(index >= 0);
        REQUIRE(index < 12);
        out.role = index % 2 == 1 ? wb::AccessRole::Cell : wb::AccessRole::Row;
        out.name = "Part " + std::to_string(index);
    }
    bool accessibilityHidesChildren() const override { return true; }
};

// A view with parts [1, 3) of 4 whose child widgets are hidden, except where
// accessibilityPartOfChild places them: `toPart` maps a widget to a part (absent: -1).
struct PlacingProbe : wb::Widget {
    std::vector<std::pair<const wb::Widget*, int>> toPart;
    mutable int asked = 0;
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::List;
        out.name = "Placing";
    }
    int accessibilityFirstPart() const override { return 1; }
    int accessibilityPartCount() const override { return 2; }
    int accessibilityPartLimit() const override { return 4; }
    void describeAccessibilityPart(int index, wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::ListItem;
        out.name = "Part " + std::to_string(index);
    }
    bool accessibilityHidesChildren() const override { return true; }
    int accessibilityPartOfChild(const wb::Widget& w) const override {
        ++asked;
        for (const auto& [widget, part] : toPart)
            if (widget == &w) return part;
        return -1;
    }
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    wb::Canvas& canvas = win.root().add<wb::Canvas>();
    wb::test::RecordingAccessBridge bridge;

    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
    }
    // An update and a render (with no renderer: clears needsRedraw).
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.render();
    }
    // Activates, settles and forgets the activation's events.
    void settleActive() {
        activate();
        frame();
        frame();
        bridge.clear();
    }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
    const wb::AccessNode& rootNode() {
        const wb::AccessNode* r = tree().root(win.id());
        REQUIRE(r != nullptr);
        return *r;
    }
    bool inTree(const wb::Widget& w) { return tree().node(idOf(w)) != nullptr; }
};

template <class T>
T& place(wb::Widget& parent, wb::Insets offsets, T& w) {
    w.layout().offsets = offsets;
    (void)parent;
    return w;
}

}  // namespace

TEST_CASE("no bridge means no tree and no work") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    f.frame();
    f.frame();
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK(f.ctx.accessibilityBridge() == nullptr);
    f.ctx.announce("dropped");
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Activate));
    f.frame(0.1);
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("an inactive bridge means no tree") {
    Fixture f;
    f.canvas.add<wb::Button>("OK");
    f.ctx.setAccessibilityBridge(&f.bridge);
    CHECK(f.ctx.accessibilityBridge() == &f.bridge);
    CHECK_FALSE(f.ctx.screenReaderActive());
    f.frame();
    f.frame(0.1);
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK(f.bridge.calls == 0);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    // A reader without a bridge: no tree either.
    f.ctx.setAccessibilityBridge(nullptr);
    f.ctx.setScreenReaderActive(true);
    f.frame();
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK(f.bridge.calls == 0);
}

TEST_CASE("activating builds the tree with one root per shown window") {
    Fixture f;
    auto& second = f.ctx.createWindow({.title = "Second", .size{200, 100}});
    auto& hidden = f.ctx.createWindow({.title = "Hidden", .size{200, 100}});
    hidden.root().setVisible(false);
    auto& preview = f.ctx.createWindow({.title = "Preview", .size{50, 20}, .kind = wb::WindowKind::Preview});
    f.frame();
    f.activate();
    wb::AccessTree& t = f.tree();
    REQUIRE(t.windows().size() == 2);
    CHECK(t.windows()[0] == f.win.id());
    CHECK(t.windows()[1] == second.id());
    CHECK(t.root(hidden.id()) == nullptr);
    CHECK(t.root(preview.id()) == nullptr);
    const wb::AccessNode& r = f.rootNode();
    CHECK(r.info.role == wb::AccessRole::Window);
    CHECK(r.info.name == "Main");
    CHECK(r.parent == wb::AccessNodeId{});
    CHECK(r.window == f.win.id());
    CHECK(r.id == idOf(f.win.root()));
    CHECK(t.root(second.id())->info.name == "Second");
    // The first flush tells the bridge of each root.
    f.frame();
    CHECK(f.bridge.calls == 1);
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(f.win.root())) == 1);
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(second.root())) == 1);
    CHECK(f.bridge.events.size() == 2);
    // Showing the hidden root later adds it; destroying a window removes it.
    f.bridge.clear();
    hidden.root().setVisible(true);
    f.frame();
    CHECK(t.windows().size() == 3);
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(hidden.root())) == 1);
    f.bridge.clear();
    const wb::WindowId gone = second.id();
    f.ctx.destroyWindow(second);
    f.frame();
    CHECK(t.windows().size() == 2);
    CHECK(t.root(gone) == nullptr);
    REQUIRE(f.bridge.events.size() == 1);
    CHECK(f.bridge.events[0].kind == Kind::TreeChanged);
    CHECK(f.bridge.events[0].window == gone);
    CHECK(f.bridge.events[0].node == wb::AccessNodeId{});
}

TEST_CASE("turning the reader off frees the tree") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    f.settleActive();
    CHECK(f.ctx.accessibilityTree() != nullptr);
    f.ctx.setScreenReaderActive(false);
    CHECK(f.ctx.accessibilityTree() == nullptr);
    b.setLabel("changed");
    f.ctx.announce("dropped");
    f.frame();
    CHECK(f.bridge.calls == 0);
    // Removing the bridge frees it too; activating again builds it afresh.
    f.ctx.setScreenReaderActive(true);
    CHECK(f.ctx.accessibilityTree() != nullptr);
    f.ctx.setAccessibilityBridge(nullptr);
    CHECK(f.ctx.accessibilityTree() == nullptr);
    f.frame();
    CHECK(f.bridge.calls == 0);
    // Turned off from inside the bridge's call: freed when the call returns.
    f.ctx.setAccessibilityBridge(&f.bridge);
    f.bridge.onEvents = [&](wb::AccessTree& t, std::span<const wb::AccessEvent>) {
        f.ctx.setScreenReaderActive(false);
        CHECK(t.root(f.win.id()) != nullptr);  // still valid during the call
    };
    f.frame();
    CHECK(f.bridge.calls == 1);
    CHECK(f.ctx.accessibilityTree() == nullptr);
}

TEST_CASE("hidden invisible and pending-removal widgets are absent") {
    Fixture f;
    auto& shown = f.canvas.add<wb::Button>("Shown");
    auto& invisible = f.canvas.add<wb::Button>("Invisible");
    invisible.setVisible(false);
    auto& group = f.canvas.add<wb::Canvas>();
    group.setAccessibleName("Group");
    auto& inGroup = group.add<wb::Button>("Inside");
    group.setAccessibilityHidden(true);
    auto& flat = f.canvas.add<wb::Button>("Flat");
    flat.setRenderTransform({.scale{0, 0}});  // not drawn
    auto& going = f.canvas.add<wb::Button>("Going");
    f.frame();
    {
        // Activated while a removal waits (a handler's): the widget is left out.
        wb::Context::DispatchGuard guard(f.ctx);
        going.remove();
        CHECK(wb::TestAccess::removalPending(f.ctx, going));
        f.activate();
        CHECK(f.inTree(shown));
        CHECK_FALSE(f.inTree(going));
        // A temporary dump during the dispatch leaves it out too.
        CHECK(f.ctx.dumpAccessibilityTree(f.win.id()).find("Button") != std::string::npos);
    }
    CHECK(f.inTree(shown));
    CHECK_FALSE(f.inTree(invisible));
    CHECK_FALSE(f.inTree(group));
    CHECK_FALSE(f.inTree(inGroup));
    CHECK_FALSE(f.inTree(flat));
    REQUIRE(f.rootNode().children.size() == 1);
    CHECK(f.rootNode().children[0] == idOf(shown));
    // Unhiding brings the subtree back.
    group.setAccessibilityHidden(false);
    f.frame();
    CHECK(f.inTree(group));
    CHECK(f.inTree(inGroup));
    CHECK(f.tree().node(idOf(inGroup))->parent == idOf(group));
}

TEST_CASE("an unnamed generic container is collapsed into its parent") {
    Fixture f;
    auto& col = f.canvas.add<wb::Column>();
    auto& a = col.add<wb::Button>("A");
    col.add<wb::Spacer>();
    auto& inner = col.add<wb::Canvas>();
    auto& b = inner.add<wb::Button>("B");
    auto& named = f.canvas.add<wb::Canvas>();
    named.setAccessibleName("Named");
    auto& c = named.add<wb::Button>("C");
    f.frame();
    f.activate();
    const wb::AccessNode& r = f.rootNode();
    REQUIRE(r.children.size() == 3);
    CHECK(r.children[0] == idOf(a));
    CHECK(r.children[1] == idOf(b));
    CHECK(r.children[2] == idOf(named));
    CHECK_FALSE(f.inTree(f.canvas));
    CHECK_FALSE(f.inTree(col));
    CHECK_FALSE(f.inTree(inner));
    CHECK(f.tree().node(idOf(b))->parent == r.id);
    const wb::AccessNode* n = f.tree().node(idOf(named));
    REQUIRE(n != nullptr);
    CHECK(n->info.role == wb::AccessRole::Generic);
    REQUIRE(n->children.size() == 1);
    CHECK(n->children[0] == idOf(c));
}

TEST_CASE("nodes outside the modal region are not in the tree") {
    Fixture f;
    auto& behind = f.canvas.add<wb::Button>("Behind");
    auto& dlg = f.win.overlay().add<wb::Dialog>("Confirm");
    auto& ok = dlg.addButton("OK", wb::Dialog::Accepted, true);
    f.settleActive();
    CHECK(f.inTree(behind));
    CHECK_FALSE(f.inTree(dlg));  // a closed dialog is hidden
    dlg.open();
    f.frame();
    CHECK(f.bridge.count(Kind::ScreenChanged) == 1);
    CHECK(f.bridge.last(Kind::ScreenChanged)->node == f.rootNode().id);
    CHECK_FALSE(f.inTree(behind));
    CHECK(f.inTree(dlg));
    CHECK(f.inTree(ok));
    CHECK(f.tree().node(idOf(dlg))->info.role == wb::AccessRole::Dialog);
    REQUIRE(f.rootNode().children.size() == 1);
    CHECK(f.rootNode().children[0] == idOf(dlg));
    f.bridge.clear();
    dlg.close(wb::Dialog::Rejected);
    f.frame();
    CHECK(f.bridge.count(Kind::ScreenChanged) == 1);
    CHECK(f.inTree(behind));
    CHECK_FALSE(f.inTree(dlg));
}

TEST_CASE("a label text change emits one NodeChanged") {
    Fixture f;
    auto& l = place(f.canvas, {10, 10, 110, 30}, f.canvas.add<wb::Label>("Hello"));
    l.setLabel("Hello");
    f.settleActive();
    CHECK(f.tree().node(idOf(l))->info.name == "Hello");
    l.setLabel("World");
    f.frame();
    CHECK(f.bridge.calls == 1);
    REQUIRE(f.bridge.events.size() == 1);
    CHECK(f.bridge.events[0].kind == Kind::NodeChanged);
    CHECK(f.bridge.events[0].node == idOf(l));
    CHECK(f.bridge.events[0].window == f.win.id());
    CHECK(f.tree().node(idOf(l))->info.name == "World");
}

TEST_CASE("new texts of the library tell the bridge once for each window, also when no node changed") {
    Fixture f;
    auto& l = place(f.canvas, {10, 10, 110, 30}, f.canvas.add<wb::Label>("Hello"));
    wb::Window& second = f.ctx.createWindow({.title = "Second", .size{200, 100}});
    f.settleActive();
    // Also when the texts are the same: the app put another table in place.
    f.ctx.setStrings(wb::Strings{});
    f.frame();
    CHECK(f.bridge.calls == 1);
    REQUIRE(f.bridge.events.size() == 2);
    for (const auto& e : f.bridge.events) CHECK(e.kind == Kind::TreeChanged);
    CHECK(f.bridge.events[0].node == f.rootNode().id);
    CHECK(f.bridge.events[1].window == second.id());
    f.frame();
    CHECK(f.bridge.calls == 1);

    // One for the root when its children changed too.
    f.bridge.clear();
    f.ctx.setStrings(wb::Strings{});
    f.canvas.add<wb::Label>("More");
    f.win.root().add<wb::Label>("At the top");
    f.frame();
    int roots = 0;
    for (const auto& e : f.bridge.events) roots += e.kind == Kind::TreeChanged && e.node == f.rootNode().id;
    CHECK(roots == 1);

    // A region says nothing the bridge says.
    f.bridge.clear();
    wb::Region german;
    german.decimalSeparator = ",";
    f.ctx.setRegion(german);
    f.frame();
    CHECK(f.bridge.events.empty());
    CHECK(f.inTree(l));
}

TEST_CASE("a value-only change emits ValueChanged") {
    Fixture f;
    auto& v = place(f.canvas, {10, 10, 50, 20}, f.canvas.add<ValueProbe>());
    f.settleActive();
    v.set("5");
    f.frame();
    REQUIRE(f.bridge.events.size() == 1);
    CHECK(f.bridge.events[0].kind == Kind::ValueChanged);
    CHECK(f.bridge.events[0].node == idOf(v));
    CHECK(f.tree().node(idOf(v))->info.value == "5");
}

TEST_CASE("adding a child emits TreeChanged for the parent") {
    Fixture f;
    auto& box = f.canvas.add<wb::Canvas>();
    box.setAccessibleName("Box");
    auto& first = box.add<wb::Button>("First");
    f.settleActive();
    auto& second = box.add<wb::Button>("Second");
    f.frame();
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(box)) == 1);
    const wb::AccessNode* n = f.tree().node(idOf(box));
    REQUIRE(n != nullptr);
    REQUIRE(n->children.size() == 2);
    CHECK(n->children[0] == idOf(first));
    CHECK(n->children[1] == idOf(second));
    // Removing it again: TreeChanged once more.
    f.bridge.clear();
    second.remove();
    f.frame();
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(box)) == 1);
    CHECK(f.tree().node(idOf(box))->children.size() == 1);
}

TEST_CASE("focus moves emit FocusChanged") {
    Fixture f;
    auto& a = place(f.canvas, {0, 0, 50, 20}, f.canvas.add<wb::Button>("A"));
    auto& b = place(f.canvas, {0, 30, 50, 50}, f.canvas.add<wb::Button>("B"));
    f.settleActive();
    CHECK_FALSE(f.tree().focus().has_value());
    a.focus();
    f.frame();
    CHECK(f.bridge.count(Kind::FocusChanged) == 1);
    CHECK(f.bridge.last(Kind::FocusChanged)->node == idOf(a));
    CHECK(f.tree().focus() == idOf(a));
    b.focus();
    f.frame();
    CHECK(f.bridge.count(Kind::FocusChanged) == 2);
    CHECK(f.bridge.last(Kind::FocusChanged)->node == idOf(b));
    CHECK(f.tree().focus() == idOf(b));
    f.win.clearFocus();
    f.frame();
    CHECK(f.bridge.count(Kind::FocusChanged) == 3);
    CHECK(f.bridge.last(Kind::FocusChanged)->node == wb::AccessNodeId{});
    CHECK_FALSE(f.tree().focus().has_value());
}

TEST_CASE("an idle window flushes nothing and needs no redraw") {
    Fixture f;
    place(f.canvas, {10, 10, 110, 40}, f.canvas.add<wb::Button>("OK"));
    place(f.canvas, {10, 50, 60, 60}, f.canvas.add<ValueProbe>());
    f.settleActive();
    for (int i = 0; i < 5; ++i) f.frame(0.1);
    CHECK(f.bridge.calls == 0);
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("value changes inside 0.5 s are coalesced into one event") {
    Fixture f;
    auto& v = place(f.canvas, {10, 10, 50, 20}, f.canvas.add<ValueProbe>());
    f.settleActive();
    // The first change goes at once and opens the throttle window.
    v.set("first");
    f.frame();
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);
    f.bridge.clear();
    // Ten changes over the next 0.4 s are held...
    for (int i = 1; i <= 10; ++i) {
        v.set(std::to_string(i));
        f.frame(0.04);
    }
    CHECK(f.bridge.count(Kind::ValueChanged) == 0);
    // ...and sent once when the window ends, with the last value.
    f.frame(0.1);
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);
    CHECK(f.bridge.count(Kind::NodeChanged) == 0);
    CHECK(f.tree().node(idOf(v))->info.value == "10");
    f.frame(1);
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);
}

TEST_CASE("a throttled value change is delivered after the window though the app is idle") {
    Fixture f;
    auto& v = place(f.canvas, {10, 10, 50, 20}, f.canvas.add<ValueProbe>());
    f.settleActive();
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    v.set("1");
    f.frame();
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    v.set("2");
    f.frame(0.1);
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);  // held
    REQUIRE(f.ctx.timeUntilNextTimer().has_value());
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(0.4));
    CHECK_FALSE(f.ctx.needsRedraw());
    // The host sleeps until the timer and updates once, with nothing else changing.
    f.frame(*f.ctx.timeUntilNextTimer());
    CHECK(f.bridge.count(Kind::ValueChanged) == 2);
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("a live node announces on creation and on change") {
    Fixture f;
    f.settleActive();
    auto& live = place(f.canvas, {10, 10, 50, 20}, f.canvas.add<LiveProbe>());
    f.frame();
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "Saved");
    CHECK(f.bridge.last(Kind::Announcement)->live == wb::AccessLive::Polite);
    CHECK(f.bridge.last(Kind::Announcement)->node == idOf(live));
    f.bridge.clear();
    live.set("3 files");
    f.frame();
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "Saved. 3 files");
    CHECK(f.bridge.count(Kind::ValueChanged) == 1);
}

TEST_CASE("announce queues one Announcement") {
    Fixture f;
    f.settleActive();
    f.ctx.announce("Hello");
    CHECK(f.bridge.calls == 0);
    f.frame();
    REQUIRE(f.bridge.events.size() == 1);
    CHECK(f.bridge.events[0].kind == Kind::Announcement);
    CHECK(f.bridge.events[0].text == "Hello");
    CHECK(f.bridge.events[0].live == wb::AccessLive::Polite);
    CHECK(f.bridge.events[0].window == f.win.id());
    f.bridge.clear();
    f.ctx.announce("Now", wb::AccessLive::Assertive);
    f.frame();
    f.frame();
    REQUIRE(f.bridge.events.size() == 1);
    CHECK(f.bridge.events[0].live == wb::AccessLive::Assertive);
    // Announced from inside the bridge's call: sent by the next flush.
    f.bridge.clear();
    f.bridge.onEvents = [&](wb::AccessTree&, std::span<const wb::AccessEvent>) {
        if (f.bridge.calls == 1) f.ctx.announce("Later");
    };
    f.ctx.announce("First");
    f.frame();
    CHECK(f.bridge.events.size() == 1);
    f.frame();
    REQUIRE(f.bridge.events.size() == 2);
    CHECK(f.bridge.events[1].text == "Later");
}

TEST_CASE("requestAccessibilityAction rejects unknown nodes and unlisted actions") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    f.frame();
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Activate));  // no tree
    f.settleActive();
    CHECK_FALSE(f.ctx.requestAccessibilityAction({}, wb::AccessAction::Activate));
    CHECK_FALSE(f.ctx.requestAccessibilityAction({b.serial(), 7}, wb::AccessAction::Activate));
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(f.canvas), wb::AccessAction::Activate));
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Increment));
    CHECK(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Activate));
}

TEST_CASE("an action runs in the next update inside a DispatchGuard") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    int clicks = 0;
    bool dispatching = false;
    b.clicked.connect([&] {
        ++clicks;
        dispatching = f.ctx.dispatching();
    });
    int wakes = 0;
    f.ctx.setWakeHook([&] { ++wakes; });
    f.settleActive();
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Activate));
    CHECK(clicks == 0);
    CHECK(wakes == 1);
    f.frame();
    CHECK(clicks == 1);
    CHECK(dispatching);
    f.frame();
    CHECK(clicks == 1);
    // Focus through the tree: FocusChanged follows in the same update.
    f.bridge.clear();
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Focus));
    f.frame();
    CHECK(b.hasFocus());
    CHECK(f.bridge.last(Kind::FocusChanged) != nullptr);
    CHECK(f.tree().focus() == idOf(b));
    f.ctx.setWakeHook({});
}

TEST_CASE("an action on a widget destroyed before the update is a no-op") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    auto& c = f.canvas.add<wb::Button>("Other");
    int otherClicks = 0;
    c.clicked.connect([&] { ++otherClicks; });
    f.settleActive();
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(b), wb::AccessAction::Activate));
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(c), wb::AccessAction::Activate));
    b.remove();
    f.frame();
    CHECK(clicks == 0);
    CHECK(otherClicks == 1);
    // Freed tree: the queued action does nothing.
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(c), wb::AccessAction::Activate));
    f.ctx.setScreenReaderActive(false);
    f.frame();
    CHECK(otherClicks == 1);
}

TEST_CASE("an action whose handler destroys its widget is safe") {
    Fixture f;
    auto& b = f.canvas.add<wb::Button>("OK");
    const wb::AccessNodeId id = idOf(b);
    int clicks = 0;
    b.clicked.connect([&] {
        ++clicks;
        b.remove();
    });
    f.settleActive();
    REQUIRE(f.ctx.requestAccessibilityAction(id, wb::AccessAction::Activate));
    REQUIRE(f.ctx.requestAccessibilityAction(id, wb::AccessAction::Activate));  // runs after
    f.frame();
    CHECK(clicks == 1);
    CHECK(f.tree().node(id) == nullptr);
    CHECK(f.bridge.count(Kind::TreeChanged, f.rootNode().id) == 1);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(id, wb::AccessAction::Activate));
    f.frame();
}

TEST_CASE("hitTest returns the innermost node") {
    Fixture f;
    auto& box = place(f.canvas, {10, 10, 210, 210}, f.canvas.add<wb::Canvas>());
    box.setAccessibleName("Box");
    auto& b = place(box, {10, 10, 110, 60}, box.add<wb::Button>("In"));
    f.frame();
    f.activate();
    wb::AccessTree& t = f.tree();
    CHECK(f.tree().node(idOf(b))->rect == wb::Rect{20, 20, 100, 50});
    CHECK(t.hitTest(f.win.id(), {30, 30}) == idOf(b));
    CHECK(t.hitTest(f.win.id(), {150, 150}) == idOf(box));
    CHECK(t.hitTest(f.win.id(), {5, 5}) == f.rootNode().id);
    CHECK_FALSE(t.hitTest(f.win.id(), {-1, -1}).has_value());
    CHECK_FALSE(t.hitTest(wb::WindowId{999}, {30, 30}).has_value());
}

TEST_CASE("a transformed widget's rect is mapped to the window") {
    Fixture f;
    auto& b = place(f.canvas, {10, 10, 110, 60}, f.canvas.add<wb::Button>("Moved"));
    f.settleActive();
    CHECK(f.tree().node(idOf(b))->rect == wb::Rect{10, 10, 100, 50});
    b.setRenderTransform({.translate{50, 5}});
    f.frame();
    CHECK(f.tree().node(idOf(b))->rect == wb::Rect{60, 15, 100, 50});
    CHECK(f.tree().node(idOf(b))->rect == b.mapRectToWindow(b.bounds()));
    CHECK(f.bridge.count(Kind::NodeChanged, idOf(b)) == 1);
    CHECK(f.tree().hitTest(f.win.id(), {155, 20}) == idOf(b));
}

// I3: a node's rect is clipped by its scrolling ancestors. A button scrolled up out of a
// ScrollArea lies over the toolbar above it; with its full rect, touch exploration would speak
// (and activate) the hidden button instead of the toolbar's.
TEST_CASE("a node scrolled out of a ScrollArea is clipped and stays in the tree") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& tools = col.add<wb::Row>();
    tools.setAccessibleRole(wb::AccessRole::Toolbar);
    tools.setAccessibleName("Tools");
    auto& save = tools.add<wb::Button>("Save");
    auto& area = col.add<wb::ScrollArea>();
    area.layout().stretch = 1;
    std::vector<wb::Button*> items;
    for (int i = 0; i < 30; ++i) items.push_back(&area.add<wb::Button>("Item " + std::to_string(i)));
    wb::test::RecordingAccessBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    ctx.update(0);
    ctx.render();
    REQUIRE(ctx.accessibilityTree() != nullptr);
    const wb::Rect areaBox = area.mapRectToWindow(area.bounds());
    REQUIRE(areaBox.y > save.bounds().y);
    // Scrolled so the first items pass under the toolbar.
    area.setScrollOffset({0, 200});
    ctx.update(0);
    ctx.render();
    wb::AccessTree& t = *ctx.accessibilityTree();
    const wb::Button& first = *items.front();
    REQUIRE(first.mapRectToWindow(first.bounds()).y + first.bounds().h <= areaBox.y);  // above the area
    const wb::AccessNode* hidden = t.node(idOf(first));
    REQUIRE(hidden != nullptr);  // still reachable by swipe
    CHECK(hidden->rect.empty());
    CHECK(hidden->info.actions.has(wb::AccessAction::Activate));
    // Touch on the toolbar's button finds it, never the item scrolled beneath.
    const wb::Rect saveRect = t.node(idOf(save))->rect;
    CHECK(saveRect == save.mapRectToWindow(save.bounds()));
    CHECK(t.hitTest(win.id(), saveRect.center()) == idOf(save));
    // Every item's rect lies inside the area's; a partly shown one is cut at its edge.
    bool partial = false;
    for (const wb::Button* b : items) {
        const wb::AccessNode* n = t.node(idOf(*b));
        REQUIRE(n != nullptr);
        if (n->rect.empty()) continue;
        CHECK(n->rect.intersect(areaBox) == n->rect);
        const wb::Rect full = b->mapRectToWindow(b->bounds());
        if (!(n->rect == full)) partial = true;
    }
    CHECK(partial);
    // A shown item's hit test is its own.
    const wb::Button* shown = nullptr;
    for (const wb::Button* b : items)
        if (const wb::AccessNode* n = t.node(idOf(*b)); n && n->rect == b->mapRectToWindow(b->bounds())) {
            shown = b;
            break;
        }
    REQUIRE(shown != nullptr);
    CHECK(t.hitTest(win.id(), t.node(idOf(*shown))->rect.center()) == idOf(*shown));
    ctx.setAccessibilityBridge(nullptr);
}

// M1: the tree's rules hold when a posted action runs, not only when it was asked for.
TEST_CASE("an action whose widget left the modal region or was hidden before the update is a no-op") {
    Fixture f;
    auto& behind = f.canvas.add<wb::Button>("Behind");
    auto& other = f.canvas.add<wb::Button>("Other");
    int clicks = 0, otherClicks = 0;
    behind.clicked.connect([&] { ++clicks; });
    other.clicked.connect([&] { ++otherClicks; });
    auto& dlg = f.win.overlay().add<wb::Dialog>("Confirm");
    dlg.addButton("OK", wb::Dialog::Accepted, true);
    f.settleActive();
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(behind), wb::AccessAction::Activate));
    dlg.open();  // a modal opens between the request and the update
    f.frame();
    CHECK(clicks == 0);
    dlg.close(wb::Dialog::Rejected);
    f.frame();
    f.frame();
    // Hidden between the request and the update.
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(other), wb::AccessAction::Activate));
    other.setVisible(false);
    f.frame();
    CHECK(otherClicks == 0);
    // Shown and outside any modal: it acts.
    other.setVisible(true);
    f.frame();
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(behind), wb::AccessAction::Activate));
    f.frame();
    CHECK(clicks == 1);
}

TEST_CASE("node describes an on-demand part and keeps it until the next flush") {
    Fixture f;
    auto& v = place(f.canvas, {0, 0, 100, 100}, f.canvas.add<PartsProbe>());
    v.add<wb::Button>("Skipped");  // accessibilityHidesChildren
    f.settleActive();
    const wb::AccessNode* view = f.tree().node(idOf(v));
    REQUIRE(view != nullptr);
    REQUIRE(view->children.size() == 2);
    CHECK(view->children[0] == wb::AccessNodeId{v.serial(), 1});
    CHECK(view->children[1] == wb::AccessNodeId{v.serial(), 2});
    const wb::AccessNode* row1 = f.tree().node({v.serial(), 2});
    REQUIRE(row1 != nullptr);
    CHECK(row1->info.name == "Row 1");
    CHECK(row1->rect == wb::Rect{0, 10, 100, 10});
    const wb::AccessNode* fifty = f.tree().node({v.serial(), 51});
    REQUIRE(fifty != nullptr);
    CHECK(fifty->info.name == "Row 50");
    CHECK(fifty->parent == idOf(v));
    CHECK(fifty->window == f.win.id());
    CHECK(v.describedFifty == 1);
    CHECK(f.tree().node({v.serial(), 51}) == fifty);  // kept
    CHECK(v.describedFifty == 1);
    CHECK(f.tree().node({v.serial(), 201}) == nullptr);  // past the view's part limit
    // An action on it is accepted and reaches the part.
    REQUIRE(f.ctx.requestAccessibilityAction({v.serial(), 51}, wb::AccessAction::Activate));
    f.frame();
    CHECK(v.activatedPart == 50);
    // After the flush it is described again.
    CHECK(f.tree().node({v.serial(), 51}) != nullptr);
    CHECK(v.describedFifty == 2);
}

TEST_CASE("dumpAccessibilityTree works with no bridge") {
    Fixture f;
    auto& ok = f.canvas.add<wb::Button>("OK");
    ok.setAccessibleName("OK");
    auto& v = f.canvas.add<ValueProbe>();
    v.set("7");
    f.frame();
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK(f.ctx.dumpAccessibilityTree(f.win.id()) ==
          "Window \"Main\"\n"
          "  Button \"OK\" [focusable]\n"
          "  Slider \"Volume\" value=\"7\"\n");
    CHECK(f.ctx.accessibilityTree() == nullptr);
    CHECK(f.ctx.dumpAccessibilityTree(wb::WindowId{999}).empty());
    // With a tree active it dumps that tree.
    f.activate();
    CHECK(f.ctx.dumpAccessibilityTree(f.win.id()) ==
          "Window \"Main\"\n"
          "  Button \"OK\" [focusable]\n"
          "  Slider \"Volume\" value=\"7\"\n");
}

namespace {
// A widget that sets WidgetState::Invalid itself, with no reason.
struct InvalidProbe : wb::Widget {
    void mark(bool on) { setInvalidState(on); }
};
wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}
}  // namespace

TEST_CASE("an invalid reason or the Invalid state reports AccessStates::invalid") {
    Fixture f;
    auto& ok = f.canvas.add<wb::Button>("OK");
    auto& probe = f.canvas.add<InvalidProbe>();
    f.frame();
    CHECK_FALSE(describe(ok).states.invalid);
    ok.setInvalidReason("Not now");
    CHECK(describe(ok).states.invalid);
    CHECK(describe(ok).description == "Not now");
    CHECK_FALSE(describe(probe).states.invalid);
    probe.mark(true);
    CHECK(describe(probe).states.invalid);
    // The snapshot carries it, and the dump names it.
    f.activate();
    f.frame();
    CHECK(f.ctx.dumpAccessibilityTree(f.win.id()).find("Button \"OK\" [focusable invalid]") != std::string::npos);
    ok.setInvalidReason({});
    probe.mark(false);
    f.frame();
    CHECK_FALSE(describe(ok).states.invalid);
    CHECK_FALSE(describe(probe).states.invalid);
    CHECK(f.ctx.dumpAccessibilityTree(f.win.id()).find("invalid") == std::string::npos);
}

TEST_CASE("node rejects a part index at or past the limit") {
    Fixture f;
    auto& tabs = place(f.canvas, {0, 0, 60, 10}, f.canvas.add<TabsProbe>());
    tabs.blankLast = true;
    f.settleActive();
    const wb::AccessNode* view = f.tree().node(idOf(tabs));
    REQUIRE(view != nullptr);
    CHECK(view->children.size() == 3);
    CHECK(f.tree().node({tabs.serial(), 1})->info.name == "One");
    // A real part whose description is all default is still a part.
    const wb::AccessNode* blank = f.tree().node({tabs.serial(), 3});
    REQUIRE(blank != nullptr);
    CHECK(blank->info.role == wb::AccessRole::Generic);
    // Past the limit: no node, no call (at() would throw).
    CHECK(f.tree().node({tabs.serial(), 4}) == nullptr);
    CHECK(f.tree().node({tabs.serial(), 1000}) == nullptr);
    CHECK_FALSE(f.ctx.requestAccessibilityAction({tabs.serial(), 4}, wb::AccessAction::Activate));
    // After the parts shrank, the stale id is refused even before the next flush.
    tabs.shrink();
    CHECK_FALSE(f.ctx.requestAccessibilityAction({tabs.serial(), 3}, wb::AccessAction::Activate));
    f.frame();
    CHECK(f.tree().node({tabs.serial(), 3}) == nullptr);
    CHECK(f.tree().node(idOf(tabs))->children.size() == 2);
    CHECK(tabs.activated.empty());
}

TEST_CASE("an action on a part removed before the update is a no-op") {
    Fixture f;
    auto& tabs = place(f.canvas, {0, 0, 60, 10}, f.canvas.add<TabsProbe>());
    f.settleActive();
    REQUIRE(f.ctx.requestAccessibilityAction({tabs.serial(), 3}, wb::AccessAction::Activate));
    REQUIRE(f.ctx.requestAccessibilityAction({tabs.serial(), 2}, wb::AccessAction::Activate));
    tabs.shrink();  // part 3 (index 2) is gone by the time the actions run
    f.frame();
    REQUIRE(tabs.activated.size() == 1);
    CHECK(tabs.activated[0] == 1);
}

TEST_CASE("a view raising its part limit exposes off-screen parts on demand") {
    Fixture f;
    auto& v = place(f.canvas, {0, 0, 100, 100}, f.canvas.add<VirtualProbe>());
    f.settleActive();
    const wb::AccessNode* view = f.tree().node(idOf(v));
    REQUIRE(view != nullptr);
    CHECK(view->children.size() == 2);  // only the realised rows are in the tree
    const wb::AccessNode* row7 = f.tree().node({v.serial(), 8});
    REQUIRE(row7 != nullptr);
    CHECK(row7->info.name == "Row 7");
    CHECK(row7->parent == idOf(v));
    // Row 5 describes nothing and is still a row; row 10 is past the limit.
    const wb::AccessNode* row5 = f.tree().node({v.serial(), 6});
    REQUIRE(row5 != nullptr);
    CHECK(row5->info.name.empty());
    CHECK(f.tree().node({v.serial(), 11}) == nullptr);
    REQUIRE(f.ctx.requestAccessibilityAction({v.serial(), 8}, wb::AccessAction::Activate));
    CHECK_FALSE(f.ctx.requestAccessibilityAction({v.serial(), 11}, wb::AccessAction::Activate));
    f.frame();
    CHECK(v.activatedRow == 7);
}

TEST_CASE("the built parts start at the first part and keep their absolute ids") {
    Fixture f;
    auto& v = place(f.canvas, {0, 0, 100, 100}, f.canvas.add<WindowedProbe>());
    f.settleActive();
    const wb::AccessNode* view = f.tree().node(idOf(v));
    REQUIRE(view != nullptr);
    // Parts 4..7 are built: rows 4 and 6 are the view's children, cells 5 and 7 their rows'.
    REQUIRE(view->children.size() == 2);
    CHECK(view->children[0] == wb::AccessNodeId{v.serial(), 5});
    CHECK(view->children[1] == wb::AccessNodeId{v.serial(), 7});
    const wb::AccessNode* row = f.tree().node({v.serial(), 5});
    REQUIRE(row != nullptr);
    CHECK(row->info.name == "Part 4");
    CHECK(row->parent == idOf(v));
    REQUIRE(row->children.size() == 1);
    CHECK(row->children[0] == wb::AccessNodeId{v.serial(), 6});
    const wb::AccessNode* cell = f.tree().node({v.serial(), 6});
    REQUIRE(cell != nullptr);
    CHECK(cell->info.name == "Part 5");
    CHECK(cell->parent == wb::AccessNodeId{v.serial(), 5});
    // Parts before the first are not built, but are described on demand under their parent.
    const wb::AccessNode* early = f.tree().node({v.serial(), 2});
    REQUIRE(early != nullptr);
    CHECK(early->info.name == "Part 1");
    CHECK(early->parent == wb::AccessNodeId{v.serial(), 1});
    CHECK(f.tree().node({v.serial(), 13}) == nullptr);  // past the limit
    CHECK(f.tree().dump(f.win.id()) ==
          "Window \"Main\"\n"
          "  Table \"Windowed\"\n"
          "    Row \"Part 4\"\n"
          "      Cell \"Part 5\"\n"
          "    Row \"Part 6\"\n"
          "      Cell \"Part 7\"\n");

    // Scrolling moves the window: a part keeps its id, and the view's children change.
    v.scrollTo(6);
    f.frame();
    view = f.tree().node(idOf(v));
    REQUIRE(view != nullptr);
    REQUIRE(view->children.size() == 2);
    CHECK(view->children[0] == wb::AccessNodeId{v.serial(), 7});
    CHECK(view->children[1] == wb::AccessNodeId{v.serial(), 9});
    CHECK(f.bridge.count(Kind::TreeChanged, idOf(v)) >= 1);

    // A first part near the limit builds only the parts below it; a part whose parent part is
    // not built joins the view.
    v.scrollTo(9);
    f.frame();
    view = f.tree().node(idOf(v));
    REQUIRE(view != nullptr);
    REQUIRE(view->children.size() == 2);
    CHECK(view->children[0] == wb::AccessNodeId{v.serial(), 10});  // part 9, parent 8 not built
    CHECK(view->children[1] == wb::AccessNodeId{v.serial(), 11});
    CHECK(f.tree().node({v.serial(), 10})->parent == idOf(v));
    REQUIRE(f.tree().node({v.serial(), 11})->children.size() == 1);
    // Past the limit, or negative: nothing is built, and nothing out of range is described.
    v.scrollTo(40);
    f.frame();
    CHECK(f.tree().node(idOf(v))->children.empty());
    v.scrollTo(-3);
    f.frame();
    REQUIRE(f.tree().node(idOf(v))->children.size() == 2);
    CHECK(f.tree().node(idOf(v))->children[0] == wb::AccessNodeId{v.serial(), 1});
}

TEST_CASE("hidden children join the part accessibilityPartOfChild names") {
    Fixture f;
    auto& v = place(f.canvas, {0, 0, 100, 100}, f.canvas.add<PlacingProbe>());
    auto& a = v.add<wb::Button>("A");          // part 1: under part node 2
    auto& wrap = v.add<wb::Column>();          // -1: walked through
    auto& b = wrap.add<wb::Button>("B");       // part 2: under part node 3
    auto& unbuilt = v.add<wb::Button>("C");    // part 0 is not built: left out
    auto& hidden = v.add<wb::Button>("D");     // hidden: never asked
    hidden.setVisible(false);
    auto& skipped = v.add<wb::Button>("E");    // -1 with no children: nothing
    v.toPart = {{&a, 1}, {&b, 2}, {&unbuilt, 0}, {&hidden, 1}};
    f.settleActive();
    const wb::AccessNode& view = *f.tree().node(idOf(v));
    REQUIRE(view.children.size() == 2);
    const wb::AccessNode* p1 = f.tree().node({v.serial(), 2});
    REQUIRE(p1 != nullptr);
    REQUIRE(p1->children.size() == 1);
    CHECK(p1->children[0] == idOf(a));
    CHECK(f.tree().node(idOf(a))->parent == wb::AccessNodeId{v.serial(), 2});
    CHECK(f.tree().node(idOf(a))->info.role == wb::AccessRole::Button);
    const wb::AccessNode* p2 = f.tree().node({v.serial(), 3});
    REQUIRE(p2 != nullptr);
    REQUIRE(p2->children.size() == 1);
    CHECK(p2->children[0] == idOf(b));
    CHECK_FALSE(f.inTree(wrap));
    CHECK_FALSE(f.inTree(unbuilt));
    CHECK_FALSE(f.inTree(hidden));
    CHECK_FALSE(f.inTree(skipped));
    // A placed widget's action runs as its own.
    int clicks = 0;
    a.onClick([&] { ++clicks; });
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(a), wb::AccessAction::Activate));
    f.frame();
    CHECK(clicks == 1);
    CHECK(f.tree().dump(f.win.id()) ==
          "Window \"Main\"\n"
          "  List \"Placing\"\n"
          "    ListItem \"Part 1\"\n"
          "      Button \"A\" [focusable]\n"
          "    ListItem \"Part 2\"\n"
          "      Button \"B\" [focusable]\n");
}

namespace {

// Offers ScrollForward, and says that it goes on to the left only when it is told to.
struct PagerProbe : wb::Widget {
    bool fromRight = false;
    wb::Size measure(wb::Size) override { return {40, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::ScrollArea;
        out.name = "Pager";
        out.actions.add(wb::AccessAction::ScrollForward);
        if (fromRight) out.scrollsFromRight = true;
    }
};

}  // namespace

TEST_CASE("a node that takes the slot of a sideways area does not keep that it goes on to the left") {
    for (const bool parts : {false, true}) {  // a widget in its place, or the parts of one
        CAPTURE(parts);
        Fixture f;
        f.ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft);
        std::vector<wb::ScrollArea*> areas;
        for (int i = 0; i < 4; ++i) {
            const float y = 40.f * static_cast<float>(i);
            auto& area = place(f.canvas, {10, y, 110, y + 30}, f.canvas.add<wb::ScrollArea>());
            area.setDirections(true, false);
            area.add<wb::Panel>().layout().preferred = wb::Size{900, 20};
            areas.push_back(&area);
        }
        f.settleActive();
        for (const wb::ScrollArea* a : areas) CHECK(f.tree().node(idOf(*a))->info.scrollsFromRight);
        for (wb::ScrollArea* a : areas) a->remove(wb::Transition::Immediate);
        std::vector<wb::Widget*> now;
        if (parts) now.push_back(&place(f.canvas, {10, 0, 110, 100}, f.canvas.add<PartsProbe>()));
        else
            for (int i = 0; i < 4; ++i) {
                const float y = 40.f * static_cast<float>(i);
                now.push_back(&place(f.canvas, {10, y, 110, y + 30}, f.canvas.add<PagerProbe>()));
            }
        // The trees of two builds take turns.
        for (int build = 0; build < 4; ++build) {
            CAPTURE(build);
            for (wb::Widget* w : now) w->invalidatePaint();
            f.frame();
            for (const wb::Widget* w : now) {
                CHECK_FALSE(f.tree().node(idOf(*w))->info.scrollsFromRight);
                for (std::uint32_t part = 1; parts && part <= 2; ++part)
                    CHECK_FALSE(f.tree().node({w->serial(), part})->info.scrollsFromRight);
            }
        }
    }
}

TEST_CASE("a node that only goes on to the other side emits one NodeChanged") {
    Fixture f;
    auto& pager = place(f.canvas, {10, 10, 110, 30}, f.canvas.add<PagerProbe>());
    f.settleActive();
    for (const bool fromRight : {true, false}) {
        f.bridge.clear();
        pager.fromRight = fromRight;
        pager.invalidatePaint();
        f.frame();
        REQUIRE(f.bridge.events.size() == 1);
        CHECK(f.bridge.events[0].kind == Kind::NodeChanged);
        CHECK(f.bridge.events[0].node == idOf(pager));
        CHECK(f.tree().node(idOf(pager))->info.scrollsFromRight == fromRight);
    }
}

namespace {

// A row of a tree that is a widget: role TreeItem, at a depth of 3.
struct DepthProbe : wb::Widget {
    wb::AccessRole own = wb::AccessRole::TreeItem;
    wb::Size measure(wb::Size) override { return {40, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        out.role = own;
        out.name = "Branch";
        out.level = 3;
    }
};

wb::AccessInfo described(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

}  // namespace

TEST_CASE("Heading and Link are at the end of AccessRole and have names") {
    CHECK(static_cast<int>(wb::AccessRole::Heading) == static_cast<int>(wb::AccessRole::Switch) + 1);
    CHECK(static_cast<int>(wb::AccessRole::Link) == static_cast<int>(wb::AccessRole::Heading) + 1);
    CHECK(wb::accessRoleName(wb::AccessRole::Heading) == "Heading");
    CHECK(wb::accessRoleName(wb::AccessRole::Link) == "Link");
}

TEST_CASE("setAccessibleHeading gives the role and a level from 1 to 9, and 0 clears both") {
    wb::Label l("Settings");
    CHECK(described(l).level == -1);
    l.setAccessibleHeading(2);
    CHECK(described(l).role == wb::AccessRole::Heading);
    CHECK(described(l).level == 2);
    CHECK(described(l).name == "Settings");
    l.setAccessibleHeading(12);
    CHECK(described(l).level == 9);
    for (const int none : {0, -3}) {
        CAPTURE(none);
        l.setAccessibleHeading(1);
        REQUIRE(described(l).level == 1);
        l.setAccessibleHeading(none);
        CHECK(described(l).role == wb::AccessRole::Text);
        CHECK(described(l).level == -1);
    }
    // A Button keeps what it does.
    wb::Button b("Advanced");
    const wb::AccessActions actions = described(b).actions;
    b.setAccessibleHeading(3);
    CHECK(described(b).role == wb::AccessRole::Heading);
    CHECK(described(b).actions == actions);
}

TEST_CASE("a role the app set wins over the heading") {
    wb::Label l("Settings");
    l.setAccessibleRole(wb::AccessRole::Button);
    l.setAccessibleHeading(2);
    CHECK(described(l).role == wb::AccessRole::Button);
    CHECK(described(l).level == -1);
    l.setAccessibleRole(std::nullopt);
    CHECK(described(l).role == wb::AccessRole::Heading);
    CHECK(described(l).level == 2);
    l.setAccessibleRole(wb::AccessRole::Link);  // set after it
    CHECK(described(l).role == wb::AccessRole::Link);
    CHECK(described(l).level == -1);
    // The same role: the level counts.
    l.setAccessibleRole(wb::AccessRole::Heading);
    CHECK(described(l).level == 2);
    l.setAccessibleHeading(0);
    CHECK(described(l).role == wb::AccessRole::Heading);
    CHECK(described(l).level == -1);
}

TEST_CASE("a tree item's depth and a heading's level are never taken for each other") {
    DepthProbe p;
    CHECK(described(p).level == 3);
    p.setAccessibleHeading(1);
    CHECK(described(p).role == wb::AccessRole::Heading);
    CHECK(described(p).level == 1);
    p.setAccessibleHeading(0);
    CHECK(described(p).role == wb::AccessRole::TreeItem);
    CHECK(described(p).level == 3);
    p.setAccessibleHeading(1);
    p.setAccessibleRole(wb::AccessRole::TreeItem);
    CHECK(described(p).level == 3);
    p.setAccessibleHeading(0);
    p.setAccessibleRole(wb::AccessRole::Heading);
    CHECK(described(p).level == -1);
    // The other way round: a widget that is a heading by itself.
    p.setAccessibleRole(std::nullopt);
    p.own = wb::AccessRole::Heading;
    CHECK(described(p).level == 3);
    p.setAccessibleRole(wb::AccessRole::TreeItem);
    CHECK(described(p).level == -1);
}

TEST_CASE("a link offers Activate when the widget takes activation") {
    wb::Button b("Read more");
    b.setAccessibleRole(wb::AccessRole::Link);
    CHECK(described(b).role == wb::AccessRole::Link);
    CHECK(described(b).actions.has(wb::AccessAction::Activate));
    wb::Label l("Read more");
    l.setAccessibleRole(wb::AccessRole::Link);
    CHECK(described(l).role == wb::AccessRole::Link);
    CHECK_FALSE(described(l).actions.has(wb::AccessAction::Activate));
}

TEST_CASE("a heading set while a reader runs reaches the bridge, with no announcement") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "Main", .size{200, 100}});
    auto& col = win.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("Settings");
    wb::test::RecordingAccessBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    const auto frame = [&] {
        ctx.update(0.016);
        ctx.render();
    };
    for (int i = 0; i < 3; ++i) frame();
    bridge.clear();
    l.setAccessibleHeading(2);
    frame();
    CHECK(bridge.count(Kind::NodeChanged, idOf(l)) == 1);
    CHECK(bridge.count(Kind::Announcement) == 0);
    REQUIRE(ctx.accessibilityTree()->node(idOf(l)) != nullptr);
    CHECK(ctx.accessibilityTree()->node(idOf(l))->info.level == 2);
    bridge.clear();
    l.setAccessibleHeading(2);
    frame();
    CHECK(bridge.events.empty());
    // Hidden: no node. Shown again: still a heading.
    l.setVisible(false);
    frame();
    CHECK(ctx.accessibilityTree()->node(idOf(l)) == nullptr);
    l.setVisible(true);
    frame();
    REQUIRE(ctx.accessibilityTree()->node(idOf(l)) != nullptr);
    CHECK(ctx.accessibilityTree()->node(idOf(l))->info.role == wb::AccessRole::Heading);
    ctx.setAccessibilityBridge(nullptr);
}
