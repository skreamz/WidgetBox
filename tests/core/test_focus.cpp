#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;

void key(wb::Context& c, wb::Window& w, Key k, bool down = true, bool repeat = false,
         wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, down, repeat, m});
    c.update(0);
}

void pad(wb::Context& c, wb::Window& w, wb::GamepadButton b, bool down = true) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, down});
    c.update(0);
}

// A focusable widget that records the keys it sees and can consume them.
struct KeyProbe : wb::Widget {
    int keys = 0, texts = 0, activations = 0, downs = 0;
    bool consume = false;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::KeyEvent>(e) || std::holds_alternative<wb::GamepadEvent>(e)) ++keys;
        if (std::holds_alternative<wb::TextInputEvent>(e)) ++texts;
        if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down) ++downs;
        return consume;
    }
protected:
    void activate() override { ++activations; }
};

}  // namespace

TEST_CASE("Tab cycles focusables in tree order, skipping disabled") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b"); auto& c = row.add<wb::Button>("c");
    b.setEnabled(false); ctx.update(0);
    auto tab = [&](bool shift = false){ key(ctx, w, Key::Tab, true, false, {.shift = shift}); };
    tab(); CHECK(a.hasFocus());
    tab(); CHECK(c.hasFocus());
    tab(); CHECK(a.hasFocus());
    tab(true); CHECK(c.hasFocus());
}

TEST_CASE("Shift+Tab with no focus starts at the last focusable") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b");
    ctx.update(0);
    key(ctx, w, Key::Tab, true, false, {.shift = true});
    CHECK(b.hasFocus());
}

TEST_CASE("gamepad dpad moves spatially and A activates") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1,1});
    auto& tl = g.add<wb::Button>("tl"); tl.layout().gridColumn = 0; tl.layout().gridRow = 0;
    auto& tr = g.add<wb::Button>("tr"); tr.layout().gridColumn = 1; tr.layout().gridRow = 0;
    auto& bl = g.add<wb::Button>("bl"); bl.layout().gridColumn = 0; bl.layout().gridRow = 1;
    int n = 0; bl.onClick([&]{ ++n; });
    ctx.update(0); tl.focus();
    using B = wb::GamepadButton;
    pad(ctx, w, B::DPadRight); CHECK(tr.hasFocus());
    pad(ctx, w, B::DPadLeft);  CHECK(tl.hasFocus());
    pad(ctx, w, B::DPadDown);  CHECK(bl.hasFocus());
    pad(ctx, w, B::DPadDown);  CHECK(bl.hasFocus());   // nothing below
    pad(ctx, w, B::A); CHECK(n == 1);
    pad(ctx, w, B::A, false); CHECK(n == 1);            // release does nothing
}

TEST_CASE("arrow keys navigate, Enter and Space activate, repeat and key-up do not") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b");
    int n = 0; b.onClick([&]{ ++n; });
    ctx.update(0);
    key(ctx, w, Key::Right);            // nothing focused: first focusable
    CHECK(a.hasFocus());
    key(ctx, w, Key::Right); CHECK(b.hasFocus());
    key(ctx, w, Key::Enter); CHECK(n == 1);
    key(ctx, w, Key::Space); CHECK(n == 2);
    key(ctx, w, Key::Enter, true, true); CHECK(n == 2);   // repeat
    key(ctx, w, Key::Enter, false); CHECK(n == 2);        // key up
    key(ctx, w, Key::Left, true, true); CHECK(a.hasFocus());  // repeat still navigates
    key(ctx, w, Key::Right, false); CHECK(a.hasFocus());      // key up does not
}

TEST_CASE("spatial navigation rejects candidates outside the 90 degree cone") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& a = cv.add<wb::Button>("a"); auto& far = cv.add<wb::Button>("f");
    a.layout().offsets = {0, 0, 20, 20};
    far.layout().offsets = {40, 200, 60, 220};  // right of a, but mostly below it
    ctx.update(0); a.focus();
    pad(ctx, w, wb::GamepadButton::DPadRight); CHECK(a.hasFocus());
    pad(ctx, w, wb::GamepadButton::DPadDown); CHECK(far.hasFocus());
}

TEST_CASE("spatial score prefers the aligned candidate") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,400}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& a = cv.add<wb::Button>("a"); auto& near = cv.add<wb::Button>("n"); auto& aligned = cv.add<wb::Button>("l");
    a.layout().offsets = {0, 100, 20, 120};
    near.layout().offsets = {40, 150, 60, 170};     // primary 40, perp 50: score 140
    aligned.layout().offsets = {100, 100, 120, 120}; // primary 100, perp 0: score 100
    ctx.update(0); a.focus();
    pad(ctx, w, wb::GamepadButton::DPadRight); CHECK(aligned.hasFocus());
}

TEST_CASE("key, text and gamepad events go to the focused widget and bubble while unhandled") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& parent = w.root().add<KeyProbe>();
    auto& child = parent.add<KeyProbe>();
    ctx.update(0); child.focus();
    key(ctx, w, Key::A);
    CHECK(child.keys == 1); CHECK(parent.keys == 1);
    ctx.queueEvent(w.id(), wb::TextInputEvent{"x"}); ctx.update(0);
    CHECK(child.texts == 1); CHECK(parent.texts == 1);
    child.consume = true;
    key(ctx, w, Key::A);
    CHECK(child.keys == 2); CHECK(parent.keys == 1);
}

TEST_CASE("a handled key does not navigate or activate") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& p = row.add<KeyProbe>(); auto& q = row.add<KeyProbe>();
    ctx.update(0); p.focus();
    p.consume = true;
    key(ctx, w, Key::Tab); CHECK(p.hasFocus());
    key(ctx, w, Key::Enter); CHECK(p.activations == 0);
    pad(ctx, w, wb::GamepadButton::DPadRight); CHECK(p.hasFocus());
    p.consume = false;
    key(ctx, w, Key::Enter); CHECK(p.activations == 1);
    key(ctx, w, Key::Tab); CHECK(q.hasFocus());
}

TEST_CASE("key events with nothing focused reach no widget") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<KeyProbe>(); ctx.update(0);
    key(ctx, w, Key::A); key(ctx, w, Key::Enter);
    CHECK(p.keys == 0); CHECK(p.activations == 0);
}

TEST_CASE("removing the focused widget clears focus and emits blurred") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<wb::Panel>(); auto& b = p.add<wb::Button>("x");
    ctx.update(0); b.focus();
    bool blurred = false; b.blurred.connect([&]{ blurred = true; });
    p.setVisible(false);
    CHECK(w.focusedWidget() == nullptr); CHECK(blurred);
}

TEST_CASE("disabling the focused widget or an ancestor clears focus") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<wb::Panel>(); auto& b = p.add<wb::Button>("x");
    ctx.update(0); b.focus();
    p.setEnabled(false);
    CHECK(w.focusedWidget() == nullptr); CHECK_FALSE(b.hasFocus());
    p.setEnabled(true); b.focus(); b.setEnabled(false);
    CHECK(w.focusedWidget() == nullptr);
}

TEST_CASE("destroying the focused widget emits blurred while it is alive and clears focus") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0); b.focus();
    int blurred = 0; b.blurred.connect([&]{ ++blurred; });
    b.remove();
    CHECK(blurred == 1);
    CHECK(w.focusedWidget() == nullptr);
    ctx.update(0);   // no stale focus pointer
}

TEST_CASE("removing the focused widget from its own handler during dispatch is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x");
    ctx.update(0); b.focus();
    b.onClick([&]{ b.remove(); });
    key(ctx, w, Key::Enter);
    CHECK(w.focusedWidget() == nullptr);
}

TEST_CASE("focus is per window") {
    wb::Context ctx; auto& w1 = ctx.createWindow({}); auto& w2 = ctx.createWindow({});
    auto& a = w1.root().add<wb::Button>("a"); auto& b = w2.root().add<wb::Button>("b");
    ctx.update(0); a.focus(); b.focus();
    CHECK(a.hasFocus()); CHECK(b.hasFocus());
    CHECK(w1.focusedWidget() == &a); CHECK(w2.focusedWidget() == &b);
}

TEST_CASE("focus() is a no-op for ineligible widgets") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<wb::Panel>();
    auto& label = p.add<wb::Label>("l");
    auto& hidden = p.add<wb::Button>("h"); auto& disabled = p.add<wb::Button>("d");
    auto& underHidden = p.add<wb::Button>("u");
    hidden.setVisible(false); disabled.setEnabled(false);
    ctx.update(0);
    label.focus(); hidden.focus(); disabled.focus();
    CHECK(w.focusedWidget() == nullptr);
    p.setVisible(false); underHidden.focus();
    CHECK(w.focusedWidget() == nullptr);
    p.setVisible(true); p.setEnabled(false); underHidden.focus();
    CHECK(w.focusedWidget() == nullptr);
    wb::Button detached("d"); detached.focus();
    CHECK_FALSE(detached.hasFocus());
}

TEST_CASE("focus signals fire blurred then focused with state already updated, refocus is silent") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b");
    ctx.update(0); a.focus();
    std::string log;
    a.blurred.connect([&]{ log += a.hasFocus() ? "A+" : "a-"; });
    b.focused.connect([&]{ log += b.hasFocus() ? "B+" : "b-"; });
    b.focus();
    CHECK(log == "a-B+");
    b.focus();
    CHECK(log == "a-B+");
    CHECK(w.focusedWidget() == &b);
}

TEST_CASE("focus changes request a redraw") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    wb::test::clearRedraw(ctx);
    b.focus();
    CHECK(ctx.needsRedraw());
    wb::test::clearRedraw(ctx);
    b.setVisible(false);
    CHECK(ctx.needsRedraw());
}

TEST_CASE("pointer Down focuses a focusable widget, a non-focusable one leaves focus alone") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& a = cv.add<wb::Button>("a"); auto& b = cv.add<wb::Button>("b");
    auto& l = cv.add<wb::Label>("l");
    a.layout().offsets = {0, 0, 50, 30}; b.layout().offsets = {60, 0, 110, 30};
    l.layout().offsets = {120, 0, 170, 30};
    ctx.update(0);
    auto down = [&](wb::Vec2 p){
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
        ctx.update(0); };
    down({10, 10}); CHECK(a.hasFocus());
    down({70, 10}); CHECK(b.hasFocus());
    down({130, 10}); CHECK(b.hasFocus());     // label: unchanged
    down({190, 90}); CHECK(b.hasFocus());     // empty space: unchanged
    b.setEnabled(false);
    down({10, 10}); CHECK(a.hasFocus());
    b.setEnabled(true);
}

TEST_CASE("pointer Down on a disabled button does not focus it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    b.setEnabled(false);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {5, 5}});
    ctx.update(0);
    CHECK(w.focusedWidget() == nullptr);
}

TEST_CASE("a blurred handler that hides the clicked popup swallows the Down") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& a = cv.add<KeyProbe>(); a.layout().offsets = {0, 0, 40, 40};
    auto& popup = cv.add<wb::Panel>(); popup.layout().offsets = {100, 0, 180, 100};
    auto& item = popup.add<KeyProbe>(); item.layout().minSize = {40, 40};
    ctx.update(0); a.focus();
    a.blurred.connect([&]{ popup.setVisible(false); });
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {130, 30}});
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {130, 30}});
    ctx.update(0);
    CHECK(item.downs == 0);
    CHECK(item.activations == 0);
    CHECK_FALSE(item.hasFocus());
    CHECK((item.state() & wb::WidgetState::Pressed) == 0);
    CHECK(w.focusedWidget() == nullptr);
}

TEST_CASE("blurred is never emitted without a matching focused (nested move)") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b"); auto& c = row.add<wb::Button>("c");
    ctx.update(0); a.focus();
    int bFocused = 0, bBlurred = 0, cFocused = 0;
    a.blurred.connect([&]{ c.focus(); });   // moves focus while B's focus is still being set
    b.focused.connect([&]{ ++bFocused; });
    b.blurred.connect([&]{ ++bBlurred; });
    c.focused.connect([&]{ ++cFocused; });
    b.focus();
    CHECK(w.focusedWidget() == &c);
    CHECK(cFocused == 1);
    CHECK(bFocused == 0);
    CHECK(bBlurred == 0);   // b never announced focus, so no blurred
    CHECK_FALSE(b.hasFocus());
}

TEST_CASE("a destroyed handler cannot focus a sibling in the doomed subtree") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<wb::Panel>();
    auto& a = p.add<wb::Button>("a"); auto& b = p.add<wb::Button>("b");
    ctx.update(0);
    wb::Widget* seen = &a;
    b.destroyed.connect([&]{ a.focus(); seen = w.focusedWidget(); });  // a is still in the doomed subtree
    p.remove();
    CHECK(seen == nullptr);
    CHECK(w.focusedWidget() == nullptr);
}

TEST_CASE("focus() and navigation skip widgets pending removal") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b");
    ctx.update(0); a.focus();
    a.onClick([&]{ b.remove(); b.focus(); });   // removal is deferred during dispatch
    key(ctx, w, Key::Enter);
    CHECK(w.focusedWidget() == &a);
    ctx.update(0);
    CHECK(w.focusedWidget() == &a);
}

TEST_CASE("destroying a window with a focused widget emits blurred once") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0); b.focus();
    int n = 0; b.blurred.connect([&]{ ++n; });
    ctx.destroyWindow(w); ctx.update(0);
    CHECK(n == 1);
}

namespace {
// Vertices drawn in the focus ring color (the AA fringe keeps the RGB), as an outer extent.
struct Extent { int count = 0; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; };
Extent ringExtent(const wb::DrawList& dl, wb::Color ring) {
    Extent e;
    for (auto& v : dl.vertices) {
        if ((v.color & 0xFFFFFF) != (ring.packABGR() & 0xFFFFFF)) continue;
        ++e.count;
        e.x0 = std::min(e.x0, v.pos.x); e.y0 = std::min(e.y0, v.pos.y);
        e.x1 = std::max(e.x1, v.pos.x); e.y1 = std::max(e.y1, v.pos.y);
    }
    return e;
}
}  // namespace

TEST_CASE("focused button paints a focus ring") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    const wb::Color ring = ctx.theme().tokens().palette.focusRing;
    CHECK(ringExtent(ctx.paintWindow(w), ring).count == 0);   // unfocused baseline
    auto before = ctx.paintWindow(w).vertices.size();
    key(ctx, w, Key::Tab); ctx.update(1.0);   // keyboard focus: the ring is visible
    REQUIRE(b.hasFocus());
    auto& dl = ctx.paintWindow(w);
    CHECK(dl.vertices.size() > before);
    auto e = ringExtent(dl, ring);
    CHECK(e.count > 0);
    wb::Rect r = b.bounds();
    // Outset by 2, plus at most the 1px anti-aliasing fringe.
    CHECK(e.x0 <= r.x - 2); CHECK(e.x0 >= r.x - 2 - 1.5f);
    CHECK(e.y0 <= r.y - 2); CHECK(e.y0 >= r.y - 2 - 1.5f);
    CHECK(e.x1 >= r.x + r.w + 2); CHECK(e.x1 <= r.x + r.w + 2 + 1.5f);
    CHECK(e.y1 >= r.y + r.h + 2); CHECK(e.y1 <= r.y + r.h + 2 + 1.5f);
    b.setEnabled(false);   // clears focus: the ring goes away
    b.setEnabled(true); ctx.update(1.0);
    CHECK(ringExtent(ctx.paintWindow(w), ring).count == 0);
    CHECK(ctx.paintWindow(w).vertices.size() == before);
}

TEST_CASE("focusVisible: keyboard and gamepad show it, pointer Down hides it, focus() keeps it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    auto& b = row.add<wb::Button>("b");
    ctx.update(0);
    CHECK_FALSE(w.focusVisible());
    a.focus();
    CHECK_FALSE(w.focusVisible());   // programmatic focus leaves it unchanged
    key(ctx, w, Key::Tab);
    CHECK(w.focusVisible());
    b.focus();
    CHECK(w.focusVisible());
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {199, 99}});  // empty space
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {199, 99}});
    ctx.update(0);
    CHECK_FALSE(w.focusVisible());
    for (Key k : {Key::Right, Key::Left, Key::Up, Key::Down, Key::Enter, Key::Space}) {
        CAPTURE(static_cast<int>(k));
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {199, 99}});
        ctx.update(0);
        REQUIRE_FALSE(w.focusVisible());
        key(ctx, w, k);
        CHECK(w.focusVisible());
        key(ctx, w, k, false);
    }
    for (auto g : {wb::GamepadButton::DPadLeft, wb::GamepadButton::DPadRight, wb::GamepadButton::DPadUp,
                   wb::GamepadButton::DPadDown, wb::GamepadButton::A}) {
        CAPTURE(static_cast<int>(g));
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {199, 99}});
        ctx.update(0);
        REQUIRE_FALSE(w.focusVisible());
        pad(ctx, w, g);
        CHECK(w.focusVisible());
        pad(ctx, w, g, false);
    }
}

TEST_CASE("clicking a button focuses it without a ring, Tab shows it, pointer Down hides it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    row.add<wb::Button>("b");
    ctx.update(0);
    const wb::Color ring = ctx.theme().tokens().palette.focusRing;
    wb::Vec2 inA = a.bounds().center();
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, inA});
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, inA});
    ctx.update(1.0);
    REQUIRE(a.hasFocus());
    CHECK(ringExtent(ctx.paintWindow(w), ring).count == 0);
    wb::test::clearRedraw(ctx);
    key(ctx, w, Key::Tab);
    CHECK(ctx.needsRedraw());
    ctx.update(1.0);
    CHECK_FALSE(a.hasFocus());
    CHECK(ringExtent(ctx.paintWindow(w), ring).count > 0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {199, 99}});
    ctx.update(1.0);
    CHECK(ringExtent(ctx.paintWindow(w), ring).count == 0);
}

namespace {
// A column that logs its focusWithinChanged calls as "<name>+" and "<name>-".
struct WithinProbe : wb::Column {
    std::string name;
    std::string* log = nullptr;
    WithinProbe(std::string n, std::string& l) : name(std::move(n)), log(&l) {}

protected:
    void focusWithinChanged(bool inside) override { *log += name + (inside ? "+ " : "- "); }
};
}  // namespace

TEST_CASE("focusWithinChanged follows focus into and out of a subtree") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    std::string log;
    auto& a = w.root().add<WithinProbe>("A", log);
    auto& b = a.add<WithinProbe>("B", log);
    auto& c = a.add<WithinProbe>("C", log);
    auto& b1 = b.add<wb::Button>("b1");
    auto& c1 = c.add<wb::Button>("c1");
    auto& d = w.root().add<WithinProbe>("D", log);
    auto& d1 = d.add<wb::Button>("d1");
    ctx.update(0);
    b1.focus();  // innermost first
    CHECK(log == "B+ A+ ");
    log.clear();
    c1.focus();  // A keeps it
    CHECK(log == "B- C+ ");
    log.clear();
    c1.focus();
    CHECK(log.empty());
    w.clearFocus();
    CHECK(log == "C- A- ");
    log.clear();
    // The probe itself focused counts as inside (ancestor-or-self).
    struct FocusableProbe : WithinProbe {
        using WithinProbe::WithinProbe;
        bool focusable() const override { return true; }
    };
    auto& e = d.add<FocusableProbe>("E", log);
    ctx.update(0);
    e.focus();
    CHECK(log == "E+ D+ ");
    log.clear();
    d1.focus();
    CHECK(log == "E- ");
    log.clear();
    // Hiding the focused widget's subtree.
    d.setVisible(false);
    CHECK(log == "D- ");
    log.clear();
    // Removing a subtree that holds focus: the ancestors that stay get false (once).
    b1.focus();
    log.clear();
    b.remove();
    CHECK(log == "B- A- ");
    log.clear();
    // Destroying the window tears its widgets down while they are alive: the focus chain is
    // told once, innermost first, before anything is destroyed.
    c1.focus();
    log.clear();
    ctx.destroyWindow(w);
    ctx.update(0);
    CHECK(log == "C- A- ");
}

TEST_CASE("a same-window move of a subtree holding focus tells both chains") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    std::string log;
    // root > R > { A > A2, B > B2 }; the moved column holds a focused button.
    auto& r = w.root().add<WithinProbe>("R", log);
    auto& a = r.add<WithinProbe>("A", log);
    auto& a2 = a.add<WithinProbe>("A2", log);
    auto& b = r.add<WithinProbe>("B", log);
    auto& b2 = b.add<WithinProbe>("B2", log);
    auto& moved = a2.add<WithinProbe>("M", log);
    auto& btn = moved.add<wb::Button>("x");
    ctx.update(0);
    btn.focus();
    CHECK(log == "M+ A2+ A+ R+ ");
    log.clear();
    // Old chain up to the common ancestor R gets false, then the new chain true, innermost
    // first; the moved subtree and R keep theirs.
    REQUIRE(moved.moveTo(b2, 0));
    CHECK(btn.hasFocus());
    CHECK(log == "A2- A- B2+ B+ ");
    log.clear();
    w.clearFocus();
    CHECK(log == "M- B2- B- R- ");
    log.clear();
    // Within one parent nothing changes; to an ancestor of the old parent only the old chain
    // below it changes.
    btn.focus();
    log.clear();
    auto& sib = b2.add<WithinProbe>("S", log);
    REQUIRE(moved.moveTo(b2, 1));
    CHECK(log.empty());
    REQUIRE(moved.moveTo(r, 0));
    CHECK(log == "B2- B- ");
    log.clear();
    REQUIRE(moved.moveTo(sib, 0));
    CHECK(log == "S+ B2+ B+ ");
    log.clear();
    // A move that does not hold focus tells nothing.
    w.clearFocus();
    log.clear();
    REQUIRE(moved.moveTo(a2, 0));
    CHECK(log.empty());
}
