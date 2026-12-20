#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::Color kRed{200, 0, 0, 255};
constexpr wb::Color kGreen{0, 200, 0, 255};
constexpr wb::Color kBlue{0, 0, 200, 255};

// Exposes the protected part styles.
struct PartCheckbox : wb::Checkbox {
    using Checkbox::Checkbox;
    using Widget::codeSkinVersion;
    using Widget::partStyle;
};

wb::Size sizeOf(wb::Rect r) { return {r.w, r.h}; }

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p, 0, 0});
    c.update(0);
}

}  // namespace

TEST_CASE("a style patch overrides the theme's background") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& label = win.root().add<wb::Label>("hi");
    ctx.update(0);
    const wb::Color themeBg = label.style().background;
    REQUIRE(themeBg != kRed);
    label.setStylePatch(wb::StylePatch{.background = kRed});
    ctx.update(0);
    CHECK(label.style().background == kRed);
    // An unknown part is ignored.
    label.setStylePatch("nope", {}, wb::StylePatch{.background = kBlue});
    CHECK(label.style().background == kRed);
}

TEST_CASE("patches apply after code skins") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& label = win.root().add<wb::Label>("hi");
    ctx.update(0);
    // Set the patch first: it still applies after the skin.
    label.setStylePatch(wb::StylePatch{.skinTint = kGreen});
    label.setSkin(wb::PartSkin{.skinTint = kRed});
    ctx.update(0);
    CHECK(label.style().skinTint == kGreen);
    label.setStylePatch(std::nullopt);
    CHECK(label.style().skinTint == kRed);
}

TEST_CASE("a state patch applies only in that state") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& button = canvas.add<wb::Button>("OK");
    button.layout().offsets = {20, 20, 120, 60};
    ctx.update(0);
    const wb::Color themeFg = button.style().foreground;
    REQUIRE(themeFg != kRed);
    button.setStylePatch({}, wb::WidgetState::Hovered, wb::StylePatch{.foreground = kRed});
    ctx.update(0);
    CHECK(button.style().foreground == themeFg);

    move(ctx, win, button.bounds().center());
    REQUIRE(button.state().has(wb::WidgetState::Hovered));
    ctx.update(5);  // past any transition
    CHECK(button.style().foreground == kRed);

    move(ctx, win, {300, 250});
    REQUIRE_FALSE(button.state().has(wb::WidgetState::Hovered));
    ctx.update(5);
    CHECK(button.style().foreground == themeFg);
}

TEST_CASE("a part patch styles the part") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& box = win.root().add<PartCheckbox>("Check");
    ctx.update(0);
    REQUIRE(box.partStyle(0).markTint != kGreen);
    box.setStylePatch("indicator", {}, wb::StylePatch{.markTint = kGreen});
    ctx.update(0);
    CHECK(box.partStyle(0).markTint == kGreen);
    CHECK(box.style().markTint != kGreen);  // the widget's own style is untouched
}

TEST_CASE("nullopt removes a patch, clearStylePatches removes all") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& box = win.root().add<PartCheckbox>("Check");
    ctx.update(0);
    const wb::Color themeBg = box.style().background;
    const wb::Color themeMark = box.partStyle(0).markTint;
    const std::uint64_t v0 = box.codeSkinVersion();

    box.setStylePatch(wb::StylePatch{.background = kRed});
    box.setStylePatch("indicator", {}, wb::StylePatch{.markTint = kGreen});
    CHECK(box.codeSkinVersion() != v0);  // part caches key on it
    CHECK(box.style().background == kRed);
    CHECK(box.partStyle(0).markTint == kGreen);

    box.setStylePatch(std::nullopt);
    CHECK(box.style().background == themeBg);
    CHECK(box.partStyle(0).markTint == kGreen);
    // Replacing an entry keeps one entry: removing it once restores the theme.
    box.setStylePatch(wb::StylePatch{.background = kRed});
    box.setStylePatch(wb::StylePatch{.background = kBlue});
    CHECK(box.style().background == kBlue);

    box.clearStylePatches();
    CHECK(box.style().background == themeBg);
    CHECK(box.partStyle(0).markTint == themeMark);
    // Removing what is not there changes nothing.
    const std::uint64_t v1 = box.codeSkinVersion();
    box.setStylePatch(std::nullopt);
    box.clearStylePatches();
    CHECK(box.codeSkinVersion() == v1);
}

TEST_CASE("a layout-field patch relayouts, a colour patch only repaints") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& label = canvas.add<wb::Label>("Some text");
    ctx.update(0);
    const wb::Size before = sizeOf(label.bounds());
    const float fontSize = label.style().fontSize;

    // A colour patch: a repaint, no layout.
    const std::uint64_t measures = wb::test::measureCalls();
    wb::test::clearRedraw(ctx);
    label.setStylePatch(wb::StylePatch{.background = kRed});
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(wb::test::measureCalls() == measures);
    CHECK(sizeOf(label.bounds()) == before);

    // A font size patch: measured again, and bigger.
    label.setStylePatch(wb::StylePatch{.background = kRed, .fontSize = fontSize * 2.f});
    ctx.update(0);
    CHECK(wb::test::measureCalls() > measures);
    CHECK(label.bounds().w > before.w);
    CHECK(label.bounds().h > before.h);

    // Removing a layout patch relayouts too, back to the old size.
    label.setStylePatch(std::nullopt);
    ctx.update(0);
    CHECK(sizeOf(label.bounds()) == before);

    // Padding through clearStylePatches.
    label.setStylePatch(wb::StylePatch{.padding = wb::Insets{10, 10, 10, 10}});
    ctx.update(0);
    CHECK(label.bounds().w > before.w);
    label.clearStylePatches();
    ctx.update(0);
    CHECK(sizeOf(label.bounds()) == before);
}

TEST_CASE("animated values still apply over a patch") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& button = win.root().add<wb::Button>("OK");
    ctx.update(0);
    button.setStylePatch(wb::StylePatch{.background = kGreen});
    CHECK(button.style().background == kGreen);
    wb::animate(button).ease(wb::Ease::Linear).duration(1).colorTo(wb::AnimProperty::Background, kRed);
    ctx.update(0.5);
    CHECK(button.style().background == wb::lerp(kGreen, kRed, 0.5f));
    ctx.update(0.5);
    CHECK(button.style().background == kRed);
    // A patch change while animated keeps the animated value on top.
    button.setStylePatch(wb::StylePatch{.background = kBlue});
    CHECK(button.style().background == kRed);
    button.clearAnimatedStyle();
    CHECK(button.style().background == kBlue);
}
