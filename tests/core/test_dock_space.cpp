#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::DockStack;
using wb::PointerAction;
using wb::PointerType;

void down(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0});
    c.update(0);
}
void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p, 0, 0});
    c.update(0);
}
void up(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0, 0});
    c.update(0);
}

// Every widget of a subtree, pre-order.
template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    if (auto* t = dynamic_cast<T*>(const_cast<wb::Widget*>(&w))) out.push_back(t);
    for (const auto& c : w.children()) collect(*c, out);
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

// The splitters a DockSpace built (tagged "dock"), visible ones only.
std::vector<wb::Splitter*> dockSplitters(const DockSpace& s) {
    std::vector<wb::Splitter*> out;
    for (wb::Splitter* sp : all<wb::Splitter>(s))
        if (sp->tag() == "dock" && sp->visible()) out.push_back(sp);
    return out;
}

DockStack* stackOfPanel(const DockPanel& p) { return dynamic_cast<DockStack*>(p.parent()); }

// A 1000 x 700 window (MonoTestFont, the default provider) with a DockSpace filling the root.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    DockSpace& space;
    int layoutChanges = 0;
    std::vector<DockPanel*> actives;

    Fixture() : win(ctx.createWindow({.size = {1000, 700}})), space(win.root().add<DockSpace>()) {
        space.onLayoutChanged([this] { ++layoutChanges; }).onActivePanelChanged([this](DockPanel* p) {
            actives.push_back(p);
        });
        ctx.update(0);
    }
};

// Every registered panel is where the layout says: in the built stack of its node when it is in
// the main tree (and, while a panel is maximised, in that panel's stack), parked otherwise; every
// built stack shows a node of the layout.
bool consistent(const DockSpace& s) {
    const wb::DockLayout& l = s.dockLayout();
    std::optional<wb::DockNodeId> maxStack;
    if (!l.maximized.empty())
        if (const auto m = wb::findDockPanel(l, l.maximized)) maxStack = m->stack;
    for (DockPanel* p : s.panels()) {
        const auto loc = wb::findDockPanel(l, p->id());
        const bool shown = loc && loc->floatIndex < 0 && (!maxStack || *maxStack == loc->stack);
        DockStack* st = stackOfPanel(*p);
        if (shown != (st != nullptr)) return false;
        if (st && (st->node() != loc->stack || st->indexOfPage(*p) == wb::Widget::npos)) return false;
        if (!shown && p->visibleBounds().w != 0) return false;
    }
    for (DockStack* st : s.stacks()) {
        const wb::DockNode* n = wb::findDockNode(l, st->node());
        if (st->pageCount() > 0 && (!n || n->kind != wb::DockNode::Kind::Tabs)) return false;
    }
    return true;
}

// A panel with a minimum size.
class MinPanel : public DockPanel {
public:
    MinPanel(std::string id, std::string title, wb::Size min) : DockPanel(std::move(id), std::move(title)) {
        layout().minSize = min;
    }
};

}  // namespace

TEST_CASE("addPanel docks into one stack by default and the first panel is current") {
    Fixture f;
    DockPanel& a = f.space.addPanel("scene", "Scene");
    DockPanel& b = f.space.addPanel("game", "Game");
    f.ctx.update(0);
    CHECK(a.id() == "scene");
    CHECK(a.title() == "Scene");
    CHECK(a.dockSpace() == &f.space);
    CHECK(a.isOpen());
    CHECK_FALSE(a.isFloating());
    CHECK(f.space.panel("scene") == &a);
    CHECK(f.space.panel("game") == &b);
    CHECK(f.space.panel("nope") == nullptr);
    CHECK(f.space.panels() == std::vector<DockPanel*>{&a, &b});
    REQUIRE(f.space.stacks().size() == 1);
    DockStack* s = f.space.stacks().front();
    CHECK(s->pageCount() == 2);
    CHECK(s->currentPanel() == &a);
    CHECK(s->bar().tab(0).text == "Scene");
    CHECK(s->bar().tab(1).text == "Game");
    CHECK(s->bar().tab(0).closable);
    CHECK(stackOfPanel(b) == s);
    CHECK(f.space.space() == &f.space);
    CHECK(f.space.stackOf(s->node()) == s);
    CHECK(f.space.stackAt({500, 350}) == s);
    CHECK(s->typeName() == "DockStack");
    CHECK(s->role() == wb::Role::DockStack);
    CHECK(a.typeName() == "DockPanel");
    CHECK(a.role() == wb::Role::DockPanel);
    CHECK(f.space.typeName() == "DockSpace");
    CHECK(f.space.role() == wb::Role::DockArea);
    CHECK(f.layoutChanges == 1);  // once for both additions
    CHECK_THROWS_AS(f.space.addPanel("scene", "Again"), std::logic_error);
    // The stack fills the space.
    CHECK(s->bounds().w == doctest::Approx(1000));
    CHECK(s->bounds().h == doctest::Approx(700));
    // A title change updates its tab.
    b.setTitle("Game view");
    CHECK(s->bar().tab(1).text == "Game view");
    b.setClosable(false);
    CHECK_FALSE(s->bar().tab(1).closable);
}

TEST_CASE("addPanel with a side splits relative to another panel") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& inspector = f.space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f});
    f.ctx.update(0);
    const auto splits = dockSplitters(f.space);
    REQUIRE(splits.size() == 1);
    wb::Splitter& sp = *splits.front();
    CHECK(sp.orientation() == wb::Orientation::Horizontal);
    CHECK(f.space.stacks().size() == 2);
    REQUIRE(sp.children().size() == 2);
    CHECK(dynamic_cast<DockStack*>(sp.children()[0].get()) == stackOfPanel(scene));
    CHECK(dynamic_cast<DockStack*>(sp.children()[1].get()) == stackOfPanel(inspector));
    const float room = 1000 - sp.handleThickness();
    CHECK(std::abs(stackOfPanel(inspector)->bounds().w - 0.25f * room) <= 0.5f);
    CHECK(std::abs(stackOfPanel(scene)->bounds().w - 0.75f * room) <= 0.5f);
    // An unknown relativeTo falls back to the default placement.
    DockPanel& other = f.space.addPanel("other", "Other", {"missing", DockSide::Center});
    CHECK(stackOfPanel(other) != nullptr);
}

TEST_CASE("dockPanel moves a panel between stacks and keeps its widget") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    wb::Label& label = b.add<wb::Label>("content");
    f.ctx.update(0);
    REQUIRE(f.space.stacks().size() == 2);
    REQUIRE(dockSplitters(f.space).size() == 1);
    f.layoutChanges = 0;
    CHECK(f.space.dockPanel(b, a, DockSide::Center));
    f.ctx.update(0);
    CHECK(f.space.panel("b") == &b);
    REQUIRE(b.children().size() == 1);
    CHECK(b.children().front().get() == &label);
    CHECK(f.space.stacks().size() == 1);
    CHECK(dockSplitters(f.space).empty());
    CHECK(stackOfPanel(a) == stackOfPanel(b));
    CHECK(stackOfPanel(b)->currentPanel() == &b);
    CHECK(f.layoutChanges == 1);
    // Refused: its own single-panel stack, an unregistered panel.
    CHECK(f.space.dockPanel(b, a, DockSide::Left));
    f.ctx.update(0);
    CHECK_FALSE(f.space.dockPanel(b, b, DockSide::Right));
    CHECK(f.space.dockPanelAtEdge(a, DockSide::Bottom, 0.25f));
    f.ctx.update(0);
    const auto splits = dockSplitters(f.space);
    REQUIRE(!splits.empty());
    CHECK(splits.front()->orientation() == wb::Orientation::Vertical);
    CHECK(f.space.dockLayout().main.kind == wb::DockNode::Kind::Split);
}

TEST_CASE("a focused widget inside a re-docked panel keeps focus and the panel stays active") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    auto& field = b.add<wb::TextField>();
    a.add<wb::TextField>();
    f.ctx.update(0);
    field.focus();
    f.ctx.update(0);
    REQUIRE(field.hasFocus());
    CHECK(f.space.activePanel() == &b);
    REQUIRE(!f.actives.empty());
    CHECK(f.actives.back() == &b);
    CHECK(stackOfPanel(b)->bar().tag() == "active");
    CHECK(stackOfPanel(a)->bar().tag().empty());
    f.actives.clear();
    REQUIRE(f.space.dockPanel(b, a, DockSide::Bottom));
    f.ctx.update(0);
    CHECK(field.hasFocus());
    CHECK(f.space.activePanel() == &b);
    CHECK(f.actives.empty());
    REQUIRE(f.space.dockPanel(b, a, DockSide::Center));
    f.ctx.update(0);
    CHECK(field.hasFocus());
    CHECK(f.space.activePanel() == &b);
    CHECK(f.actives.empty());
    CHECK(stackOfPanel(b)->bar().tag() == "active");
    // activate() focuses the first focusable descendant of another panel.
    a.activate();
    f.ctx.update(0);
    CHECK(f.space.activePanel() == &a);
    CHECK_FALSE(field.hasFocus());
    REQUIRE(f.actives.size() == 1);
    CHECK(f.actives.back() == &a);
}

TEST_CASE("closePanel parks the panel hidden and showPanel puts it back where it was") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B");
    DockPanel& c = f.space.addPanel("c", "C");
    f.space.addPanel("d", "D", {"a", DockSide::Left});
    f.ctx.update(0);
    DockStack* s = stackOfPanel(b);
    const wb::DockNodeId node = s->node();
    REQUIRE(s->indexOfPage(b) == 1);
    std::vector<std::string> events;
    b.onClosed([&] { events.push_back("closed"); }).onOpened([&] { events.push_back("opened"); });
    CHECK(f.space.closePanel(b));
    f.ctx.update(0);
    CHECK_FALSE(b.isOpen());
    CHECK(f.space.panel("b") == &b);
    CHECK(b.dockSpace() == &f.space);
    CHECK(stackOfPanel(b) == nullptr);
    CHECK(b.parent() != nullptr);
    CHECK_FALSE(b.parent()->visible());
    CHECK(b.visibleBounds().w == 0);
    CHECK(s->pageCount() == 2);
    CHECK(f.space.dockLayout().closed == std::vector<std::string>{"b"});
    CHECK(events == std::vector<std::string>{"closed"});
    CHECK_FALSE(f.space.closePanel(b));  // already closed
    CHECK(f.space.showPanel(b));
    f.ctx.update(0);
    CHECK(b.isOpen());
    CHECK(stackOfPanel(b) == s);
    CHECK(s->node() == node);
    CHECK(s->indexOfPage(b) == 1);
    CHECK(events == std::vector<std::string>{"closed", "opened"});
    // close() and the tab's close button do the same.
    CHECK(c.close());
    f.ctx.update(0);
    CHECK_FALSE(c.isOpen());
    CHECK(f.space.showPanel(c));
    f.ctx.update(0);
    REQUIRE(stackOfPanel(c) == s);
    const std::size_t ci = s->indexOfPage(c);
    s->bar().closeRequested.emit(ci);
    f.ctx.update(0);
    CHECK_FALSE(c.isOpen());
    // A closed panel whose stack is gone comes back beside a neighbour.
    CHECK(f.space.closePanel(a));
    CHECK(f.space.closePanel(b));
    f.ctx.update(0);
    CHECK(f.space.stacks().size() == 1);
    CHECK(f.space.showPanel(b));
    f.ctx.update(0);
    CHECK(b.isOpen());
    CHECK(stackOfPanel(b) != nullptr);
}

TEST_CASE("setCanClose false keeps the panel open") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    int asked = 0;
    bool allow = false;
    a.setCanClose([&] {
        ++asked;
        return allow;
    });
    CHECK_FALSE(a.close());
    CHECK_FALSE(f.space.closePanel(a));
    f.ctx.update(0);
    CHECK(asked == 2);
    CHECK(a.isOpen());
    CHECK(stackOfPanel(a) != nullptr);
    allow = true;
    CHECK(a.close());
    CHECK_FALSE(a.isOpen());
}

TEST_CASE("setMaximized shows only that panel's stack and restore brings the splitter sizes back") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right, 0.3f});
    DockPanel& c = f.space.addPanel("c", "C", {"b", DockSide::Bottom, 0.4f});
    f.ctx.update(0);
    std::vector<std::vector<float>> before;
    for (wb::Splitter* sp : dockSplitters(f.space)) before.push_back(sp->sizes());
    REQUIRE(before.size() == 2);
    f.layoutChanges = 0;
    f.space.setMaximized(&b);
    f.ctx.update(0);
    CHECK(f.space.maximized() == &b);
    CHECK(f.space.dockLayout().maximized == "b");
    CHECK(f.layoutChanges == 1);
    REQUIRE(f.space.stacks().size() == 1);
    CHECK(stackOfPanel(b) == f.space.stacks().front());
    CHECK(stackOfPanel(b)->bounds().w == doctest::Approx(1000));
    CHECK(dockSplitters(f.space).empty());
    CHECK(stackOfPanel(a) == nullptr);
    CHECK(a.visibleBounds().w == 0);
    CHECK(a.isOpen());  // parked by the maximise, not closed
    CHECK(c.isOpen());
    f.space.setMaximized(nullptr);
    f.ctx.update(0);
    CHECK(f.space.maximized() == nullptr);
    CHECK(f.space.stacks().size() == 3);
    const auto splits = dockSplitters(f.space);
    REQUIRE(splits.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto now = splits[i]->sizes();
        REQUIRE(now.size() == before[i].size());
        for (std::size_t j = 0; j < now.size(); ++j) CHECK(std::abs(now[j] - before[i][j]) <= 0.5f);
    }
    // A double click on a tab toggles it.
    DockStack* s = stackOfPanel(c);
    REQUIRE(s);
    s->bar().tabDoubleClicked.emit(s->indexOfPage(c));
    f.ctx.update(0);
    CHECK(f.space.maximized() == &c);
    stackOfPanel(c)->bar().tabDoubleClicked.emit(0);
    f.ctx.update(0);
    CHECK(f.space.maximized() == nullptr);
}

TEST_CASE("dragging a dock splitter updates the weights and emits layoutChanged once") {
    Fixture f;
    f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right, 0.5f});
    f.ctx.update(0);
    REQUIRE(dockSplitters(f.space).size() == 1);
    wb::Splitter& sp = *dockSplitters(f.space).front();
    const float hx = stackOfPanel(b)->bounds().x - sp.handleThickness() * 0.5f;
    f.layoutChanges = 0;
    down(f.ctx, f.win, {hx, 300});
    move(f.ctx, f.win, {hx - 50, 300});
    move(f.ctx, f.win, {hx - 100, 300});
    CHECK(f.layoutChanges == 0);
    up(f.ctx, f.win, {hx - 100, 300});
    f.ctx.update(0);
    CHECK(f.layoutChanges == 1);
    const auto& w = f.space.dockLayout().main.weights;
    REQUIRE(w.size() == 2);
    const float room = 1000 - sp.handleThickness();
    CHECK(w[0] == doctest::Approx((room * 0.5f - 100) / room).epsilon(0.001));
    CHECK(w[1] == doctest::Approx((room * 0.5f + 100) / room).epsilon(0.001));
    f.ctx.update(0);
    CHECK(f.layoutChanges == 1);
}

TEST_CASE("a window too small for the minimums keeps the saved weights") {
    Fixture f;
    // The split is built while the window is too small: the DockSpace's own setSizes is laid out
    // clamped, and the sizesChanged that follows must not overwrite the weights (P16).
    f.win.resize({150, 300});
    f.ctx.update(0);
    f.space.addPanel<MinPanel>("a", "A", {}, wb::Size{100, 50});
    f.space.addPanel<MinPanel>("b", "B", {"a", DockSide::Right, 0.2f}, wb::Size{100, 50});
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(dockSplitters(f.space).size() == 1);
    const std::vector<float> weights = f.space.dockLayout().main.weights;
    REQUIRE(weights.size() == 2);
    CHECK(weights[0] == doctest::Approx(0.8f));
    CHECK(weights[1] == doctest::Approx(0.2f));
    const auto small = dockSplitters(f.space).front()->sizes();
    REQUIRE(small.size() == 2);
    CHECK(small[0] == doctest::Approx(small[1]));  // both minimums, scaled down
    f.layoutChanges = 0;
    f.win.resize({1000, 700});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.dockLayout().main.weights == weights);
    CHECK(f.layoutChanges == 0);
    const float room = 1000 - dockSplitters(f.space).front()->handleThickness();
    const auto sizes = dockSplitters(f.space).front()->sizes();
    REQUIRE(sizes.size() == 2);
    CHECK(std::abs(sizes[0] - 0.8f * room) <= 0.5f);
    CHECK(std::abs(sizes[1] - 0.2f * room) <= 0.5f);
    // Shrinking and growing again (no sizesChanged) and a splitter rebuilt while too small
    // (maximise and restore) keep them too.
    f.win.resize({150, 300});
    f.ctx.update(0);
    f.space.setMaximized(f.space.panel("a"));
    f.ctx.update(0);
    f.space.setMaximized(nullptr);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.dockLayout().main.weights == weights);
    f.win.resize({1000, 700});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.space.dockLayout().main.weights == weights);
    const auto again = dockSplitters(f.space).front()->sizes();
    REQUIRE(again.size() == 2);
    CHECK(std::abs(again[0] - sizes[0]) <= 0.5f);
    CHECK(std::abs(again[1] - sizes[1]) <= 0.5f);
}

TEST_CASE("moving a panel to a non-dock parent unregisters it") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {1000, 700}});
    auto& col = win.root().add<wb::Column>();
    auto& space = col.add<DockSpace>();
    space.layout().stretch = 1;
    auto& other = col.add<wb::Panel>();
    DockPanel& a = space.addPanel("a", "A");
    DockPanel& b = space.addPanel("b", "B", {"a", DockSide::Right});
    ctx.update(0);
    REQUIRE(b.moveTo(other));
    ctx.update(0);
    CHECK(space.panel("b") == nullptr);
    CHECK(b.dockSpace() == nullptr);
    CHECK_FALSE(wb::findDockPanel(space.dockLayout(), "b"));
    CHECK(space.stacks().size() == 1);
    CHECK(b.parent() == &other);
    CHECK(space.panel("a") == &a);
    // The id is free again.
    DockPanel& b2 = space.addPanel("b", "B2");
    CHECK(space.panel("b") == &b2);
}

TEST_CASE("a stack's minimum is its panels' largest minimum plus the tab bar") {
    Fixture f;
    f.space.addPanel<MinPanel>("a", "A", {}, wb::Size{120, 80});
    DockPanel& b = f.space.addPanel<MinPanel>("b", "B", {}, wb::Size{200, 40});
    f.ctx.update(0);
    DockStack* s = stackOfPanel(b);
    REQUIRE(s);
    const float barH = s->bar().bounds().h;
    CHECK(barH > 0);
    CHECK(s->layout().minSize.w == doctest::Approx(200));
    CHECK(s->layout().minSize.h == doctest::Approx(80 + barH));
}

TEST_CASE("a window narrower than the stacks' minimums gives each its minimum scaled down") {
    Fixture f;
    f.space.addPanel<MinPanel>("a", "A", {}, wb::Size{300, 50});
    f.space.addPanel<MinPanel>("b", "B", {"a", DockSide::Right}, wb::Size{300, 50});
    f.space.addPanel<MinPanel>("c", "C", {"b", DockSide::Right}, wb::Size{300, 50});
    f.ctx.update(0);
    f.win.resize({450, 300});
    f.ctx.update(0);
    const auto stacks = f.space.stacks();
    REQUIRE(stacks.size() == 3);
    float total = 0;
    for (DockStack* s : stacks) {
        CHECK(s->bounds().w >= 0);
        CHECK(s->bounds().h >= 0);
        total += s->bounds().w;
    }
    // Each gets its minimum (300) scaled down to the room: (450 - two handles) / 3.
    const float handle = dockSplitters(f.space).front()->handleThickness();
    const float each = (450 - 2 * handle) / 3;
    for (DockStack* s : stacks) CHECK(std::abs(s->bounds().w - each) <= 0.5f);
    CHECK(total <= 450.5f);
    f.win.resize({10, 10});
    f.ctx.update(0);
    for (DockStack* s : f.space.stacks()) {
        CHECK(s->bounds().w >= 0);
        CHECK(s->bounds().h >= 0);
    }
}

TEST_CASE("removing a panel widget drops it from the layout") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    DockPanel& c = f.space.addPanel("c", "C");
    f.ctx.update(0);
    b.remove();
    f.ctx.update(0);
    CHECK(f.space.panel("b") == nullptr);
    CHECK_FALSE(wb::findDockPanel(f.space.dockLayout(), "b"));
    CHECK(f.space.stacks().size() == 1);
    CHECK(dockSplitters(f.space).empty());
    CHECK(f.space.panels() == std::vector<DockPanel*>{&a, &c});
    // A closed (parked) panel removed by user code goes too.
    REQUIRE(f.space.closePanel(c));
    c.remove();
    f.ctx.update(0);
    CHECK(f.space.panel("c") == nullptr);
    CHECK(f.space.dockLayout().closed.empty());
}

TEST_CASE("a docking change reuses the untouched stacks and splitters") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    DockPanel& c = f.space.addPanel("c", "C", {"b", DockSide::Bottom});
    DockPanel& d = f.space.addPanel("d", "D", {"a", DockSide::Bottom});
    f.ctx.update(0);
    const auto stacksBefore = f.space.stacks();
    const auto splitsBefore = dockSplitters(f.space);
    REQUIRE(stacksBefore.size() == 4);
    REQUIRE(splitsBefore.size() == 3);
    int destroyed = 0;
    for (DockStack* s : stacksBefore) s->destroyed.connect([&] { ++destroyed; });
    for (wb::Splitter* s : splitsBefore) s->destroyed.connect([&] { ++destroyed; });
    DockStack* sa = stackOfPanel(a);
    DockStack* sb = stackOfPanel(b);
    DockStack* sc = stackOfPanel(c);
    // Tab d into a's stack: d's stack and the split holding a and d go; the rest stays.
    wb::Splitter* aSplit = dynamic_cast<wb::Splitter*>(sa->parent());
    REQUIRE(aSplit);
    wb::Splitter* bSplit = dynamic_cast<wb::Splitter*>(sb->parent());
    wb::Splitter* top = dynamic_cast<wb::Splitter*>(aSplit->parent());
    REQUIRE(f.space.dockPanel(d, a, DockSide::Center));
    f.ctx.update(0);
    CHECK(destroyed == 2);
    CHECK(stackOfPanel(a) == sa);
    CHECK(stackOfPanel(d) == sa);
    CHECK(stackOfPanel(b) == sb);
    CHECK(stackOfPanel(c) == sc);
    CHECK(dynamic_cast<wb::Splitter*>(sb->parent()) == bSplit);
    CHECK(sa->parent() == top);
    CHECK(bSplit->parent() == top);
    CHECK(f.space.stacks().size() == 3);
    CHECK(dockSplitters(f.space).size() == 2);
}

TEST_CASE("an empty DockSpace shows its empty stack") {
    Fixture f;
    REQUIRE(f.space.stacks().size() == 1);
    DockStack* s = f.space.stacks().front();
    CHECK(s->pageCount() == 0);
    CHECK(s->currentPanel() == nullptr);
    CHECK(s->bounds().w == doctest::Approx(1000));
    CHECK(f.space.activePanel() == nullptr);
    DockPanel& a = f.space.addPanel("a", "A");
    f.ctx.update(0);
    CHECK(stackOfPanel(a) == s);  // the empty stack takes the first panel
    REQUIRE(f.space.closePanel(a));
    f.ctx.update(0);
    REQUIRE(f.space.stacks().size() == 1);
    CHECK(f.space.stacks().front()->pageCount() == 0);
    // Placeholders: an id in the model with no panel builds nothing, and addPanel lands there.
    REQUIRE(f.space.showPanel(a));
    f.space.addPanel("b", "B", {"a", DockSide::Right});
    f.ctx.update(0);
    f.space.forgetPanel("a");  // registered: ignored
    CHECK(f.space.panel("a") == &a);
}

TEST_CASE("removing the DockSpace from a layoutChanged handler is safe") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {1000, 700}});
    auto& holder = win.root().add<wb::Column>();
    auto& space = holder.add<DockSpace>();
    DockPanel& a = space.addPanel("a", "A");
    a.add<wb::TextField>().focus();
    space.addPanel("b", "B", {"a", DockSide::Right});
    space.onLayoutChanged([&] { space.remove(); });
    space.onActivePanelChanged([](DockPanel*) {});
    ctx.update(0);
    CHECK(holder.children().empty());
    ctx.update(0);
}

TEST_CASE("a layout change from a layoutChanged handler is reported at the next update") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B");
    f.ctx.update(0);
    f.layoutChanges = 0;
    bool once = true;
    f.space.onLayoutChanged([&] {
        if (std::exchange(once, false)) f.space.dockPanel(b, a, DockSide::Right);
    });
    f.space.setMaximized(&a);
    f.ctx.update(0);
    CHECK(f.layoutChanges == 1);  // the handler's dock waits for the next update
    REQUIRE(f.space.dockLayout().main.kind == wb::DockNode::Kind::Split);  // applied at once
    f.ctx.update(0);
    CHECK(f.layoutChanges == 2);
    f.ctx.update(0);
    CHECK(f.layoutChanges == 2);
    CHECK(consistent(f.space));
}

TEST_CASE("a blur handler that changes the layout during a rebuild is applied safely") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    DockPanel& c = f.space.addPanel("c", "C", {"b", DockSide::Bottom});
    DockPanel& e = f.space.addPanel("e", "E", {"a", DockSide::Center});  // after a: a stays current
    e.add<wb::TextField>();
    auto& field = a.add<wb::TextField>();
    f.ctx.update(0);
    REQUIRE(stackOfPanel(a)->currentPanel() == &a);
    field.focus();
    f.ctx.update(0);
    REQUIRE(field.hasFocus());
    bool once = true;
    std::function<void()> action;
    field.blurred.connect([&] {
        if (std::exchange(once, false) && action) action();
    });
    SUBCASE("addPanel") {
        action = [&] { f.space.addPanel("x", "X", {"b", DockSide::Center}); };
        f.space.setMaximized(&b);  // parks a: its field blurs mid-rebuild
        f.ctx.update(0);
        f.ctx.update(0);
        REQUIRE(f.space.panel("x"));
        CHECK(f.space.panel("x")->isOpen());
        CHECK(stackOfPanel(*f.space.panel("x")) == stackOfPanel(b));
    }
    SUBCASE("closePanel") {
        action = [&] { f.space.closePanel(c); };
        f.space.setMaximized(&b);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK_FALSE(c.isOpen());
        f.space.setMaximized(nullptr);
        f.ctx.update(0);
        CHECK(f.space.stacks().size() == 2);
    }
    SUBCASE("dockPanel") {
        action = [&] { f.space.dockPanel(c, b, DockSide::Center); };
        f.space.setMaximized(&b);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(stackOfPanel(c) == stackOfPanel(b));
    }
    SUBCASE("a tab made current over the focused panel, the handler docking and adding") {
        // c becomes current in a's stack: a hides mid-rebuild (placing the panels) and its field
        // blurs; the handler's operations replace the layout the rebuild is walking.
        action = [&] {
            f.space.addPanel("x", "X", {"a", DockSide::Center});
            f.space.dockPanel(b, a, DockSide::Bottom);
        };
        REQUIRE(f.space.dockPanel(c, a, DockSide::Center));
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(stackOfPanel(c) == stackOfPanel(a));
        REQUIRE(f.space.panel("x"));
        CHECK(stackOfPanel(*f.space.panel("x")) == stackOfPanel(a));
        CHECK(stackOfPanel(b) != stackOfPanel(a));
    }
    SUBCASE("closing the focused panel itself, the handler adding and closing panels") {
        action = [&] {
            f.space.addPanel("x", "X");
            f.space.closePanel(b);
            f.space.dockPanelAtEdge(c, DockSide::Left);
        };
        REQUIRE(f.space.closePanel(a));
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK_FALSE(a.isOpen());
        CHECK_FALSE(b.isOpen());
        CHECK(c.isOpen());
        REQUIRE(f.space.panel("x"));
        CHECK(f.space.panel("x")->isOpen());
    }
    CHECK_FALSE(once);  // the handler ran
    CHECK(consistent(f.space));
}

TEST_CASE("closing the focused panel moves focus to its stack's new current panel") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& console = f.space.addPanel("console", "Console", {"scene", DockSide::Center});
    DockPanel& inspector = f.space.addPanel("inspector", "Inspector", {"scene", DockSide::Right});
    auto& sceneField = scene.add<wb::TextField>();
    auto& consoleField = console.add<wb::TextField>();
    inspector.add<wb::TextField>();
    f.ctx.update(0);
    console.activate();
    f.ctx.update(0);
    REQUIRE(consoleField.hasFocus());
    f.actives.clear();
    SUBCASE("closePanel") { REQUIRE(f.space.closePanel(console)); }
    SUBCASE("the tab's close request") {
        DockStack* s = stackOfPanel(console);
        REQUIRE(s);
        s->bar().closeRequested.emit(s->indexOfPage(console));
    }
    f.ctx.update(0);
    REQUIRE_FALSE(console.isOpen());
    CHECK(sceneField.hasFocus());
    CHECK(f.space.activePanel() == &scene);
    for (DockPanel* p : f.actives) CHECK(p != nullptr);
}

TEST_CASE("closing the focused panel alone in its stack focuses the panel of a shown stack") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& console = f.space.addPanel("console", "Console", {"scene", DockSide::Bottom});
    auto& sceneField = scene.add<wb::TextField>();
    auto& consoleField = console.add<wb::TextField>();
    f.ctx.update(0);
    console.activate();
    f.ctx.update(0);
    REQUIRE(consoleField.hasFocus());
    f.actives.clear();
    REQUIRE(console.close());
    f.ctx.update(0);
    CHECK(sceneField.hasFocus());
    CHECK(f.space.activePanel() == &scene);
    for (DockPanel* p : f.actives) CHECK(p != nullptr);
    CHECK(stackOfPanel(scene)->bar().tag() == "active");
}

TEST_CASE("maximising another panel while focus is in a hidden panel focuses the maximised one") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& console = f.space.addPanel("console", "Console", {"scene", DockSide::Bottom});
    auto& sceneField = scene.add<wb::TextField>();
    auto& consoleField = console.add<wb::TextField>();
    f.ctx.update(0);
    console.activate();
    f.ctx.update(0);
    REQUIRE(consoleField.hasFocus());
    f.actives.clear();
    f.space.setMaximized(&scene);
    f.ctx.update(0);
    CHECK(sceneField.hasFocus());
    CHECK(f.space.activePanel() == &scene);
    for (DockPanel* p : f.actives) CHECK(p != nullptr);
    CHECK(stackOfPanel(scene)->bar().tag() == "active");
    // Restoring keeps focus where it is.
    f.space.setMaximized(nullptr);
    f.ctx.update(0);
    CHECK(sceneField.hasFocus());
    CHECK(f.space.activePanel() == &scene);
}

TEST_CASE("the active panel is never null while a shown panel exists") {
    Fixture f;
    DockPanel& scene = f.space.addPanel("scene", "Scene");
    DockPanel& console = f.space.addPanel("console", "Console", {"scene", DockSide::Bottom});
    f.ctx.update(0);
    console.activate();  // nothing focusable inside: the stack is active all the same
    f.ctx.update(0);
    REQUIRE(f.space.activePanel() == &console);
    f.actives.clear();
    SUBCASE("closing it") { REQUIRE(console.close()); }
    SUBCASE("maximising another") { f.space.setMaximized(&scene); }
    f.ctx.update(0);
    CHECK(f.space.activePanel() == &scene);
    for (DockPanel* p : f.actives) CHECK(p != nullptr);
}

TEST_CASE("a DockStack whose bar was removed keeps its DockSpace working") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    f.ctx.update(0);
    DockStack* s = stackOfPanel(a);
    REQUIRE(s);
    s->bar().remove();
    f.ctx.update(0);
    CHECK(s->bar().count() == 0);
    CHECK_FALSE(s->bar().visible());
    REQUIRE(f.space.dockPanel(b, a, DockSide::Bottom));
    f.ctx.update(0);
    CHECK(f.space.saveLayout().find("b") != std::string::npos);
    f.space.setMaximized(&b);
    f.ctx.update(0);
    f.space.setMaximized(nullptr);
    f.ctx.update(0);
}

TEST_CASE("every dock widget's setTooltip returns its own type") {
    static_assert(std::is_same_v<decltype(std::declval<wb::DockArea&>().setTooltip("")), wb::DockArea&>);
    static_assert(std::is_same_v<decltype(std::declval<DockSpace&>().setTooltip("")), DockSpace&>);
    static_assert(std::is_same_v<decltype(std::declval<DockStack&>().setTooltip("")), DockStack&>);
    static_assert(std::is_same_v<decltype(std::declval<DockPanel&>().setTooltip("")), DockPanel&>);
    static_assert(std::is_same_v<decltype(std::declval<wb::DockFrame&>().setTooltip("")), wb::DockFrame&>);
    Fixture f;
    wb::DockArea& area = f.space;
    CHECK(area.setTooltip("Tools").stacks().size() == 1);
    CHECK(f.space.tooltip() == "Tools");
}

TEST_CASE("a DockStack's moved bar no longer drives the stack, also after the stack is gone") {
    Fixture f;
    DockPanel& a = f.space.addPanel("a", "A");
    DockPanel& b = f.space.addPanel("b", "B", {"a", DockSide::Right});
    DockPanel& c = f.space.addPanel("c", "C", {"a", DockSide::Center});
    f.ctx.update(0);
    DockStack* s = stackOfPanel(a);
    REQUIRE(s);
    wb::TabBar& bar = s->bar();
    REQUIRE(bar.moveTo(f.win.overlay()));
    f.ctx.update(0);
    REQUIRE(bar.count() == 2);
    const std::string before = f.space.saveLayout();
    // While the stack lives: the moved bar's gestures change nothing.
    bar.tabMoved.emit(0, 1);
    bar.currentChanged.emit(std::optional<std::size_t>{1});
    bar.closeRequested.emit(0);
    bar.tabDoubleClicked.emit(0);
    f.ctx.update(0);
    CHECK(f.space.saveLayout() == before);
    CHECK(a.isOpen());
    CHECK(f.space.maximized() == nullptr);
    // The stack goes (its panels docked elsewhere), then the moved bar emits: nothing happens.
    REQUIRE(f.space.dockPanel(a, b, DockSide::Center));
    REQUIRE(f.space.dockPanel(c, b, DockSide::Center));
    f.ctx.update(0);
    bar.tabMoved.emit(0, 1);
    bar.currentChanged.emit(std::optional<std::size_t>{1});
    bar.closeRequested.emit(0);
    bar.tabDoubleClicked.emit(0);
    f.ctx.update(0);
    CHECK(a.isOpen());
    CHECK(c.isOpen());
    bar.remove();
    f.ctx.update(0);
}
