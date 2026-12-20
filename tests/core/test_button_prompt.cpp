// Layer 3e: ButtonPrompt (button_prompt.cpp, prompt_glyphs.cpp) and the Theme prompt icons.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string_view>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ButtonPrompt;
using wb::GamepadButton;
using wb::InputFamily;

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }

wb::NineSlice icon(std::uint32_t id) {
    wb::NineSlice n;
    n.texture = tex(id);
    n.textureSize = {32, 32};
    return n;
}

// A container counting its measures and arranges; it measures and arranges its one child.
struct Wrap : wb::Widget {
    int measures = 0, arranges = 0;
    wb::Size measure(wb::Size a) override {
        ++measures;
        return children().empty() ? wb::Size{} : children().front()->measureCached(a);
    }
    void arrange(wb::Rect r) override {
        ++arranges;
        Widget::arrange(r);
        // The child at its own size, at the top left.
        if (children().empty()) return;
        const wb::Size c = children().front()->measureCached({r.w, r.h});
        children().front()->arrangeCached({r.x, r.y, c.w, c.h});
    }
};

// The mono test font draws every glyph as the same quad, so a spy records what was shaped.
struct SpyFont : wb::MonoTestFont {
    std::vector<std::string>* shaped;
    explicit SpyFont(std::vector<std::string>* log) : shaped(log) {}
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped->emplace_back(t);
        return MonoTestFont::shape(t, family, size, scale, o);
    }
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 100}});
    Fixture() { ctx.update(0); }
    // A prompt at its own size under a counting container.
    template <class... A>
    ButtonPrompt& prompt(A&&... args) {
        return win.root().add<Wrap>().template add<ButtonPrompt>(std::forward<A>(args)...);
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
};

// What a draw list holds, comparably.
struct Shape {
    std::vector<wb::Vertex> v;
    std::vector<std::uint32_t> i;
    bool operator==(const Shape& o) const {
        if (v.size() != o.v.size() || i.size() != o.i.size()) return false;
        for (std::size_t k = 0; k < v.size(); ++k)
            if (v[k].pos != o.v[k].pos || v[k].uv != o.v[k].uv || v[k].color != o.v[k].color) return false;
        return i == o.i;
    }
};
Shape copy(const wb::DrawList& d) { return {d.vertices, d.indices}; }

bool anyTextured(const wb::DrawList& d) {
    return std::ranges::any_of(d.commands, [](const wb::DrawCmd& c) {
        return c.indexCount > 0 && c.texture != wb::TextureId::Invalid;
    });
}
bool drawsTexture(const wb::DrawList& d, wb::TextureId t) {
    return std::ranges::any_of(d.commands, [&](const wb::DrawCmd& c) { return c.indexCount > 0 && c.texture == t; });
}

}  // namespace

TEST_CASE("a prompt follows the family live") {
    Fixture f;
    auto& wrap = f.win.root().add<Wrap>();
    auto& other = f.win.root().add<wb::test::CountingLeaf>();
    auto& p = wrap.add<ButtonPrompt>(GamepadButton::Start);
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.ctx.update(0);
    CHECK(p.shownFamily() == InputFamily::Xbox);
    const Shape xbox = copy(f.paint());
    const float xboxW = p.bounds().w;
    CHECK(xboxW > 0);

    const int wrapArranges = wrap.arranges, otherMeasures = other.measures;
    f.ctx.setInputFamily(InputFamily::PlayStation);
    f.ctx.update(0);
    CHECK(p.shownFamily() == InputFamily::PlayStation);
    CHECK_FALSE(copy(f.paint()) == xbox);
    CHECK(p.bounds().w != xboxW);  // "Options" is wider than "Menu"
    CHECK(wrap.arranges == wrapArranges + 1);  // its ancestor relaid out once
    CHECK(other.measures == otherMeasures);    // a sibling did not

    // A switch that keeps the size repaints only: A is a circle of the same size in both.
    p.setButton(GamepadButton::A);
    f.ctx.update(0);
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.ctx.update(0);
    const Shape xboxA = copy(f.paint());
    const int before = wrap.arranges;
    f.ctx.setInputFamily(InputFamily::PlayStation);
    f.ctx.update(0);
    CHECK_FALSE(copy(f.paint()) == xboxA);
    CHECK(wrap.arranges == before);
}

TEST_CASE("setFamily pins the family") {
    Fixture f;
    auto& p = f.prompt(GamepadButton::A);
    p.setFamily(InputFamily::Nintendo);
    f.ctx.setInputFamily(InputFamily::Xbox);
    f.ctx.update(0);
    CHECK(p.shownFamily() == InputFamily::Nintendo);
    const Shape pinned = copy(f.paint());
    f.ctx.setInputFamily(InputFamily::PlayStation);
    CHECK(p.shownFamily() == InputFamily::Nintendo);
    CHECK(copy(f.paint()) == pinned);
    p.setFamily(std::nullopt);
    CHECK(p.shownFamily() == InputFamily::PlayStation);
    // Unpinned, it follows again.
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK(p.shownFamily() == InputFamily::Xbox);
}

TEST_CASE("a theme icon wins over the built-in glyph") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto& p = f.prompt(GamepadButton::A);
    p.setTheme(theme);
    f.ctx.setInputFamily(InputFamily::Xbox);
    CHECK_FALSE(drawsTexture(f.paint(), tex(50)));
    theme->setPromptIcon(InputFamily::Xbox, GamepadButton::A, icon(50));
    const wb::DrawList& dl = f.paint();
    CHECK(drawsTexture(dl, tex(50)));
    // Another family and another button still use the glyph.
    p.setFamily(InputFamily::PlayStation);
    CHECK_FALSE(drawsTexture(f.paint(), tex(50)));
    p.setFamily(InputFamily::Xbox);
    p.setButton(GamepadButton::B);
    CHECK_FALSE(drawsTexture(f.paint(), tex(50)));
    // The icon is 1.5 times the font size tall.
    p.setButton(GamepadButton::A);
    f.ctx.update(0);
    CHECK(p.bounds().h == doctest::Approx(1.5f * p.style().fontSize));
}

TEST_CASE("PlayStation draws shapes and Nintendo swaps the face labels") {
    Fixture f;
    auto& p = f.prompt(GamepadButton::A);
    p.setFamily(InputFamily::Xbox);
    const Shape xboxA = copy(f.paint());

    p.setFamily(InputFamily::PlayStation);
    p.setButton(GamepadButton::A);
    const wb::DrawList& cross = f.paint();
    // The cross is strokes: no text and no texture at all, and not the letter.
    CHECK_FALSE(anyTextured(cross));
    CHECK_FALSE(copy(cross) == xboxA);
    for (GamepadButton b : {GamepadButton::B, GamepadButton::X, GamepadButton::Y}) {
        p.setButton(b);
        CHECK_FALSE(anyTextured(f.paint()));
    }

    // Nintendo's south button reads B and its east one A (the shaped text is spied on: the mono
    // test font draws every letter as the same quad).
    std::vector<std::string> shaped;
    Fixture g;
    g.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    auto& n = g.prompt(GamepadButton::A);
    n.setFamily(InputFamily::Nintendo);
    g.paint();
    CHECK(std::ranges::count(shaped, std::string("B")) > 0);
    CHECK(std::ranges::count(shaped, std::string("A")) == 0);
    shaped.clear();
    n.setButton(GamepadButton::B);
    g.paint();
    CHECK(std::ranges::count(shaped, std::string("A")) > 0);
    CHECK(std::ranges::count(shaped, std::string("B")) == 0);
    shaped.clear();
    n.setButton(GamepadButton::X);
    g.paint();
    CHECK(std::ranges::count(shaped, std::string("Y")) > 0);
    // The accessible name is the same positional letter.
    CHECK(n.accessibleName() == "Y");
}

TEST_CASE("KeyboardMouse shows a keycap with the shortcut text and nothing without a key") {
    Fixture f;
    auto& p = f.prompt(GamepadButton::A);
    f.ctx.setAppleModifiers(false);
    CHECK(p.shownFamily() == InputFamily::KeyboardMouse);
    f.ctx.update(0);
    // A button but no key: nothing, 0x0.
    CHECK(p.bounds().w == 0);
    CHECK(p.bounds().h == 0);
    const std::size_t empty = f.paint().vertices.size();
    p.setKey(wb::Shortcut::parse("Ctrl+S"));
    f.ctx.update(0);
    CHECK(p.bounds().w > p.bounds().h);
    CHECK(f.paint().vertices.size() > empty);
    CHECK(p.accessibleName() == "Ctrl+S");
    p.setKey(wb::Shortcut::parse("Enter"));
    p.setLabel("Confirm");
    CHECK(p.accessibleName() == "Confirm");
    p.setKey(std::nullopt);
    f.ctx.update(0);
    CHECK(p.bounds().w == 0);
    CHECK(f.paint().vertices.size() == empty);  // the label is hidden too
}

TEST_CASE("a key prompt shows its key in every family until it is unpinned") {
    Fixture f;
    f.ctx.setAppleModifiers(false);
    auto& p = f.prompt(wb::Shortcut{wb::Key::E}, "Use");
    CHECK(!p.button());
    CHECK(p.key() == wb::Shortcut{wb::Key::E});
    CHECK(p.label() == "Use");
    for (InputFamily fam : {InputFamily::KeyboardMouse, InputFamily::Xbox, InputFamily::Touch}) {
        f.ctx.setInputFamily(fam);
        f.ctx.update(0);
        CHECK(p.shownFamily() == InputFamily::KeyboardMouse);
        CHECK(p.bounds().w > 0);
    }
    // Unpinned it follows the family: a pad family has no button to show.
    p.setFamily(std::nullopt);
    f.ctx.update(0);
    CHECK(p.shownFamily() == InputFamily::Touch);
    CHECK(p.bounds().w == 0);
}

TEST_CASE("Touch shows only a theme icon and otherwise collapses") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto& p = f.prompt(GamepadButton::A, "Jump");
    p.setTheme(theme);
    f.ctx.setInputFamily(InputFamily::Touch);
    f.ctx.update(0);
    CHECK(p.bounds().w == 0);
    CHECK(p.bounds().h == 0);
    const std::size_t empty = f.paint().vertices.size();
    theme->setPromptIcon(InputFamily::Touch, GamepadButton::A, icon(60));
    f.ctx.update(0);
    CHECK(p.bounds().w > 0);
    CHECK(drawsTexture(f.paint(), tex(60)));
    theme->setPromptIcon(InputFamily::Xbox, GamepadButton::A, icon(61));
    CHECK_FALSE(drawsTexture(f.paint(), tex(61)));
    CHECK(f.paint().vertices.size() > empty);
}

TEST_CASE("a Command prompt follows the command's button and label and goes blank when it is removed") {
    Fixture f;
    f.ctx.setInputFamily(InputFamily::PlayStation);  // a cross, then a circle: the draw data differs
    wb::Command& cmd = f.ctx.commands().add("jump", "&Jump");
    cmd.setGamepadButton(GamepadButton::A);
    auto& p = f.prompt(cmd);
    f.ctx.update(0);
    CHECK(p.label() == "Jump");
    CHECK(p.button() == GamepadButton::A);
    const Shape a = copy(f.paint());
    const float w0 = p.bounds().w;

    cmd.setGamepadButton(GamepadButton::B);
    f.ctx.update(0);
    CHECK(p.button() == GamepadButton::B);
    CHECK_FALSE(copy(f.paint()) == a);
    cmd.setLabel("&Run away");
    f.ctx.update(0);
    CHECK(p.label() == "Run away");
    CHECK(p.bounds().w > w0);
    cmd.setShortcut(wb::Shortcut::parse("Space"));
    CHECK(p.key());

    f.ctx.commands().remove("jump");
    f.ctx.update(0);
    CHECK_FALSE(p.button());
    CHECK_FALSE(p.key());
    CHECK(p.label().empty());
    CHECK(p.bounds().w == 0);
    // The prompt can outlive the command and be destroyed.
    p.remove();
}

TEST_CASE("a prompt is crisp: glyph edges are vector at 1x, 1.5x, 2x and 3x") {
    Fixture f;
    f.ctx.setInputFamily(InputFamily::PlayStation);
    auto& p = f.prompt(GamepadButton::A);
    for (float scale : {1.f, 1.5f, 2.f, 3.f}) {
        f.ctx.setUserScale(scale);
        for (GamepadButton b : {GamepadButton::A, GamepadButton::B, GamepadButton::X, GamepadButton::Y,
                                GamepadButton::DPadUp, GamepadButton::DPadLeft}) {
            p.setButton(b);
            const wb::DrawList& dl = f.paint();
            CHECK(dl.vertices.size() > 0);
            CHECK_FALSE(anyTextured(dl));  // no image texture, no atlas: only Painter geometry
        }
    }
    // A text glyph draws through the font's glyph atlas and nothing else.
    p.setFamily(InputFamily::Xbox);
    p.setButton(GamepadButton::A);
    const wb::DrawList& text = f.paint();
    for (const wb::DrawCmd& c : text.commands)
        if (c.indexCount > 0 && c.texture != wb::TextureId::Invalid)
            CHECK((c.effect == wb::Effect::SdfText || c.effect == wb::Effect::Textured));
}

TEST_CASE("a Command prompt's keycap follows the command's shortcut") {
    Fixture f;
    f.ctx.setAppleModifiers(false);
    wb::Command& cmd = f.ctx.commands().add("save", "", wb::Shortcut::parse("S"));
    auto& p = f.prompt(cmd);
    f.ctx.update(0);
    CHECK(p.accessibleName() == "S");
    const float w0 = p.bounds().w;
    cmd.setShortcut(wb::Shortcut::parse("Ctrl+Shift+S"));
    f.ctx.update(0);
    CHECK(p.accessibleName() == "Ctrl+Shift+S");
    CHECK(p.bounds().w > w0);
}
