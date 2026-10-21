#include <doctest/doctest.h>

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
    int keys = 0, texts = 0, activations = 0;
    bool consume = false;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::KeyEvent>(e) || std::holds_alternative<wb::GamepadEvent>(e)) ++keys;
        if (std::holds_alternative<wb::TextInputEvent>(e)) ++texts;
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

TEST_CASE("arrow keys navigate; Enter and Space activate, repeat and key-up do not") {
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

TEST_CASE("focus signals fire blurred then focused with state already updated; refocus is silent") {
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

TEST_CASE("pointer Down focuses a focusable widget; a non-focusable one leaves focus alone") {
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

TEST_CASE("focused button paints a focus ring") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    auto before = ctx.paintWindow(w).vertices.size();
    b.focus(); ctx.update(1.0);
    CHECK(ctx.paintWindow(w).vertices.size() > before);
    b.setEnabled(false);   // clears focus: the ring goes away
    ctx.update(1.0);
    CHECK(ctx.paintWindow(w).vertices.size() <= before + 0);
}
