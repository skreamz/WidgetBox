#include <doctest/doctest.h>

#include <optional>
#include <string>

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

