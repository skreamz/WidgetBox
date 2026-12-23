#include <doctest/doctest.h>

#include <string>
#include <utility>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

// TextField::setReadOnly, and the ReadOnly widget state both text widgets set.

namespace {

using wb::Key;

wb::Modifiers ctrl() { return {.ctrl = true}; }

struct OpenField : wb::TextField {
    using TextField::describeAccessibility;
    using TextField::performAccessibilityAction;
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    OpenField& tf = col.add<OpenField>();
    wb::Button& other = col.add<wb::Button>("other");
    int changes = 0;

    explicit Fixture(std::string text = "hello") {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        tf.setText(std::move(text));
        tf.onChange([this](const std::string&) { ++changes; });
        ctx.update(0);
    }
    // Called directly, so primary is filled here as the Context would.
    bool key(Key k, wb::Modifiers m = {}) {
        m.primary = wb::primaryModifier(m, ctx.appleModifiers());
        return tf.handleEvent(wb::KeyEvent{k, true, false, m});
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("a read-only TextField refuses typing, deletion, cut, paste and undo") {
    Fixture f;
    f.tf.focus();
    f.ctx.update(0);
    f.type("!");  // an edit before, for undo
    REQUIRE(f.tf.text() == "hello!");
    f.tf.setReadOnly(true);
    CHECK(f.tf.readOnly());
    f.changes = 0;
    f.type("x");
    f.tf.setSelection(0, 2);
    CHECK_FALSE(f.key(Key::Backspace));
    CHECK_FALSE(f.key(Key::Delete));
    CHECK_FALSE(f.key(Key::X, ctrl()));
    f.platform.clipboard = "zz";
    CHECK_FALSE(f.key(Key::V, ctrl()));
    CHECK_FALSE(f.key(Key::Z, ctrl()));
    CHECK_FALSE(f.key(Key::Z, {.shift = true, .ctrl = true}));
    CHECK_FALSE(f.key(Key::Space));
    CHECK_FALSE(f.tf.handleEvent(wb::TextInputEvent{"y"}));
    CHECK_FALSE(f.tf.handleEvent(wb::TextEditingEvent{"y", -1, -1}));
    CHECK(f.tf.text() == "hello!");
    CHECK(f.platform.clipboard == "zz");  // cut copied nothing
    CHECK(f.changes == 0);
    // The accessibility SetText is refused too, and not offered.
    wb::AccessArgs args;
    args.text = "other";
    CHECK_FALSE(f.tf.performAccessibilityAction(wb::AccessAction::SetText, args));
    wb::AccessInfo info;
    f.tf.describeAccessibility(info);
    CHECK(info.states.readOnly);
    CHECK_FALSE(info.actions.has(wb::AccessAction::SetText));
    CHECK(f.tf.text() == "hello!");
    // Off again: editing works.
    f.tf.setReadOnly(false);
    f.type("?");  // replaces the selection
    CHECK(f.tf.text() == "?llo!");
}

TEST_CASE("a read-only TextField still selects and copies") {
    Fixture f;
    f.tf.setReadOnly(true);
    f.tf.focus();
    f.ctx.update(0);
    CHECK(f.tf.hasFocus());
    CHECK(f.key(Key::A, ctrl()));
    CHECK(f.tf.selectedText() == "hello");
    CHECK(f.key(Key::C, ctrl()));
    CHECK(f.platform.clipboard == "hello");
    CHECK(f.key(Key::Left));
    CHECK(f.key(Key::Right, {.shift = true}));
    CHECK(f.tf.selectedText() == "h");
}

TEST_CASE("a read-only TextField asks for no text input, and turning it on stops it") {
    Fixture f;
    f.tf.setReadOnly(true);
    CHECK_FALSE(f.tf.acceptsTextInput());
    f.platform.textInput.clear();
    f.tf.focus();
    f.ctx.update(0);
    for (const auto& call : f.platform.textInput) CHECK_FALSE(call.second);
    f.tf.setReadOnly(false);
    f.ctx.update(0);
    REQUIRE_FALSE(f.platform.textInput.empty());
    CHECK(f.platform.textInput.back().second);  // focused: text input starts
    f.tf.setReadOnly(true);
    f.ctx.update(0);
    CHECK_FALSE(f.platform.textInput.back().second);  // and stops
}

TEST_CASE("read-only text widgets carry the ReadOnly state, which themes can style") {
    Fixture f;
    const wb::Color before = f.tf.style().background;
    CHECK_FALSE(f.tf.state().has(wb::WidgetState::ReadOnly));
    f.tf.setReadOnly(true);
    f.ctx.update(1);  // past the style transition
    CHECK(f.tf.state().has(wb::WidgetState::ReadOnly));
    CHECK(f.tf.style().background != before);  // the built-in themes tint it
    f.tf.setReadOnly(false);
    f.ctx.update(2);
    CHECK_FALSE(f.tf.state().has(wb::WidgetState::ReadOnly));
    CHECK(f.tf.style().background == before);

    auto& te = f.col.add<wb::TextEdit>();
    te.setReadOnly(true);
    CHECK(te.state().has(wb::WidgetState::ReadOnly));
    te.setReadOnly(false);
    CHECK_FALSE(te.state().has(wb::WidgetState::ReadOnly));

    const wb::ThemeParseResult r = wb::parseTheme("TextField:readonly { radius: 9 }");
    REQUIRE(r.theme);
    CHECK(r.theme->resolve("TextField", "", wb::WidgetState::ReadOnly).radius == 9.f);
    CHECK(r.theme->resolve("TextField", "", {}).radius == 0.f);
}
