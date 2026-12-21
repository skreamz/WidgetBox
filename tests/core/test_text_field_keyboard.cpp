#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// TextField's keyboard hints: the input kind, capitalisation, autocorrect and the return key.

namespace {

using wb::Capitalization;
using wb::ReturnKey;
using wb::TextInputKind;

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& tf = col.add<wb::TextField>();

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("TextField's keyboard hints build its text input options") {
    Fixture f;
    CHECK(f.tf.textInputOptions() == wb::TextInputOptions{});  // nothing set: as before
    CHECK(f.tf.inputKind() == TextInputKind::Text);
    CHECK(f.tf.capitalization() == Capitalization::Default);
    CHECK(f.tf.autocorrect());
    CHECK(f.tf.returnKey() == ReturnKey::Default);
    f.tf.setInputKind(TextInputKind::Email).setCapitalization(Capitalization::Off).setAutocorrect(false);
    f.tf.setReturnKey(ReturnKey::Send);
    const wb::TextInputOptions o = f.tf.textInputOptions();
    CHECK(o.kind == TextInputKind::Email);
    CHECK(o.capitalization == Capitalization::Off);
    CHECK_FALSE(o.autocorrect);
    CHECK(o.returnKey == ReturnKey::Send);
    f.tf.setReturnKey(std::nullopt);
    CHECK(f.tf.textInputOptions().returnKey == ReturnKey::Default);
}

TEST_CASE("TextField: password wins over the input kind") {
    Fixture f;
    f.tf.setInputKind(TextInputKind::Url).setCapitalization(Capitalization::Words);
    f.tf.setPassword(true);
    CHECK(f.tf.inputKind() == TextInputKind::Password);
    wb::TextInputOptions o = f.tf.textInputOptions();
    CHECK(o.kind == TextInputKind::Password);
    CHECK_FALSE(o.autocorrect);
    CHECK(o.capitalization == Capitalization::Default);
    f.tf.setInputKind(TextInputKind::Search);  // still a password field
    CHECK(f.tf.textInputOptions().kind == TextInputKind::Password);
    f.tf.setPassword(false);
    CHECK(f.tf.inputKind() == TextInputKind::Search);
    CHECK(f.tf.textInputOptions().kind == TextInputKind::Search);
    CHECK(f.tf.textInputOptions().capitalization == Capitalization::Words);
    // The Password kind is setPassword(true).
    f.tf.setInputKind(TextInputKind::Password);
    CHECK(f.tf.password());
    CHECK(f.tf.textInputOptions().kind == TextInputKind::Password);
    f.tf.setPassword(false);
    CHECK(f.tf.inputKind() == TextInputKind::Search);
}

TEST_CASE("TextField: changing a keyboard hint while focused sends the new options") {
    Fixture f;
    f.tf.focus();
    f.ctx.update(0);
    REQUIRE_FALSE(f.platform.textInputOptions.empty());
    REQUIRE(f.platform.textInputOptions.back().has_value());
    CHECK(f.platform.textInputOptions.back()->kind == TextInputKind::Text);
    f.tf.setInputKind(TextInputKind::Phone);
    f.ctx.update(0);
    REQUIRE(f.platform.textInputOptions.back().has_value());
    CHECK(f.platform.textInputOptions.back()->kind == TextInputKind::Phone);
    f.tf.setCapitalization(Capitalization::Characters);
    f.ctx.update(0);
    CHECK(f.platform.textInputOptions.back()->capitalization == Capitalization::Characters);
    f.tf.setAutocorrect(false);
    f.ctx.update(0);
    CHECK_FALSE(f.platform.textInputOptions.back()->autocorrect);
    f.tf.setReturnKey(ReturnKey::Go);
    f.ctx.update(0);
    CHECK(f.platform.textInputOptions.back()->returnKey == ReturnKey::Go);
}

// ---- ReturnAction ------------------------------------------------------------------------------

namespace {

// Three fields in a column.
struct FormFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& a = col.add<wb::TextField>("a");
    wb::TextField& b = col.add<wb::TextField>("b");
    wb::TextField& c = col.add<wb::TextField>("c");
    std::vector<std::string> submits;

    FormFixture() {
        ctx.setPlatform(&platform);
        for (wb::TextField* f : {&a, &b, &c}) f->onSubmit([this](const std::string& s) { submits.push_back(s); });
        ctx.update(0);
    }
    void enter() {
        ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::Enter, true, false, {}});
        ctx.update(0);
    }
    void focus(wb::TextField& f) {
        f.focus();
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("ReturnAction::Submit: Enter submits and keeps focus, as before") {
    FormFixture f;
    CHECK(f.a.returnAction() == wb::ReturnAction::Submit);
    f.focus(f.a);
    f.enter();
    CHECK(f.submits == std::vector<std::string>{"a"});
    CHECK(f.a.hasFocus());
    CHECK(f.a.returnKey() == ReturnKey::Default);
}

TEST_CASE("ReturnAction::Next: Enter submits, then focus moves to the next Tab stop, wrapping") {
    FormFixture f;
    for (wb::TextField* t : {&f.a, &f.b, &f.c}) t->setReturnAction(wb::ReturnAction::Next);
    CHECK(f.a.returnKey() == ReturnKey::Next);  // the hint follows the action
    CHECK(f.a.textInputOptions().returnKey == ReturnKey::Next);
    f.focus(f.a);
    f.enter();
    CHECK(f.submits == std::vector<std::string>{"a"});
    CHECK(f.b.hasFocus());
    // Text input moves on without stopping (the phone keyboard stays up).
    REQUIRE_FALSE(f.platform.textInput.empty());
    CHECK(f.platform.textInput.back().second);
    f.enter();
    CHECK(f.c.hasFocus());
    f.enter();  // the last field: wraps as Tab does
    CHECK(f.a.hasFocus());
    CHECK(f.submits == std::vector<std::string>{"a", "b", "c"});
}

TEST_CASE("ReturnAction::Done: Enter submits, then the field gives up focus and text input stops") {
    FormFixture f;
    f.a.setReturnAction(wb::ReturnAction::Done);
    CHECK(f.a.returnKey() == ReturnKey::Done);
    f.focus(f.a);
    f.enter();
    CHECK(f.submits == std::vector<std::string>{"a"});
    CHECK_FALSE(f.a.hasFocus());
    CHECK(f.win.focusedWidget() == nullptr);
    REQUIRE_FALSE(f.platform.textInput.empty());
    CHECK_FALSE(f.platform.textInput.back().second);
}

TEST_CASE("ReturnAction: an explicit return key wins over the action's") {
    FormFixture f;
    f.a.setReturnKey(ReturnKey::Send);
    f.a.setReturnAction(wb::ReturnAction::Done);
    CHECK(f.a.returnKey() == ReturnKey::Send);
    f.a.setReturnKey(std::nullopt);
    CHECK(f.a.returnKey() == ReturnKey::Done);
}

TEST_CASE("ReturnAction: a submitted handler that moves focus itself wins") {
    FormFixture f;
    f.a.setReturnAction(wb::ReturnAction::Next);
    f.a.onSubmit([&](const std::string&) { f.c.focus(); });
    f.focus(f.a);
    f.enter();
    CHECK(f.c.hasFocus());  // not moved on again to a

    FormFixture g;
    g.a.setReturnAction(wb::ReturnAction::Done);
    g.a.onSubmit([&](const std::string&) { g.b.focus(); });
    g.focus(g.a);
    g.enter();
    CHECK(g.b.hasFocus());  // not cleared
}

TEST_CASE("ReturnAction: a submitted handler may remove the field") {
    FormFixture f;
    f.b.setReturnAction(wb::ReturnAction::Next);
    f.b.onSubmit([&](const std::string&) { f.b.remove(wb::Transition::Immediate); });
    f.focus(f.b);
    f.enter();
    f.ctx.update(0);
    CHECK(f.col.children().size() == 2);

    FormFixture g;
    g.b.setReturnAction(wb::ReturnAction::Done);
    g.b.onSubmit([&](const std::string&) { g.b.remove(wb::Transition::Immediate); });
    g.focus(g.b);
    g.enter();
    g.ctx.update(0);
    CHECK(g.col.children().size() == 2);
}
