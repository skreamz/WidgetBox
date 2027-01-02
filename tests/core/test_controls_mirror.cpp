// Text and the basic controls in a right-to-left layout: Label, rich text, the text a widget draws itself,
// Button, Checkbox, Radio, Switch, Slider, ProgressBar, ValueBar, Counter, ButtonPrompt, Image and Icon.
// Literal places and what the mirror test (test_mirror.cpp) does not compare: which end of a text is
// cut, which way a picture is turned, and the keys one by one.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widget_text.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::Color;
using wb::Key;
using wb::LayoutDirection;
using wb::PointerAction;
using wb::Rect;
using wb::Size;
using wb::Vec2;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
constexpr Align kAligns[] = {Align::Start, Align::Center, Align::End, Align::Fill};

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Eight Hebrew letters, two bytes each.
const std::string kHebrew = "\xD7\x90\xD7\x91\xD7\x92\xD7\x93\xD7\x94\xD7\x95\xD7\x96\xD7\x97";

// MonoTestFont, whose glyphs carry the byte they stand for as uv.
class ByteFont : public wb::MonoTestFont {
public:
    static constexpr float kFirst = 1000;  // a picture's uv are 0 to 1
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        wb::GlyphRun run = MonoTestFont::shape(t, family, size, scale, o);
        if (scale != 1) {
            run.size.w *= grow;
            for (Rect& d : run.dst) d.x *= grow;
        }
        for (Rect& d : run.dst) {
            d.x += bearing;
            d.w -= 2 * bearing;
        }
        return marked(std::move(run));
    }
    wb::GlyphRun shapeRunsFor(std::span<const wb::TextRun> runs, float scale, const wb::TextOptions& o) override {
        aligns.push_back(o.align);
        wb::GlyphRun run = MonoTestFont::shapeRunsFor(runs, scale, o);  // from shape, so with the bearings
        if (!tellsLines) run.lines.clear();
        return marked(std::move(run));
    }
    std::vector<Align> aligns;  // that rich text was shaped with
    float bearing = 0;          // blank room at each side of a glyph, in its advance
    float grow = 1;             // how much wider an advance is at another scale than 1
    bool tellsLines = true;

private:
    static wb::GlyphRun marked(wb::GlyphRun run) {
        for (std::size_t i = 0; i < run.uv.size(); ++i) run.uv[i] = {kFirst + static_cast<float>(run.clusters[i]), 0, 0, 0};
        return run;
    }
};

struct Drawing : wb::Widget {
    std::function<void(const Drawing&, wb::Painter&)> draw;
    std::string_view typeName() const override { return "Drawing"; }

protected:
    WB_TEST_NOINLINE void paintContent(wb::Painter& p) override {
        if (draw) draw(*this, p);
    }
};

struct Quad {
    Rect box, uv, clip;
    std::uint32_t color = 0;
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    ByteFont* font = nullptr;
    explicit Fixture(LayoutDirection d = kRtl) : win(ctx.createWindow({.size = {400, 300}})) {
        auto own = std::make_unique<ByteFont>();
        font = own.get();
        ctx.setPlatform(&platform);
        ctx.setFontProvider(std::move(own));
        ctx.setLayoutDirection(d);
        ctx.setAppleModifiers(false);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    // A W at r of the window, in both directions, with text of 12 x 24 cells and no padding.
    template <class W, class... A>
    W& at(Rect r, A&&... args) {
        auto& canvas = win.root().add<wb::Canvas>();
        W& w = canvas.template add<W>(std::forward<A>(args)...);
        w.layout().offsets = {r.x, r.y, 0, 0};
        w.layout().preferred = Size{r.w, r.h};
        w.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 20});
        ctx.update(0);
        return w;
    }
    std::vector<Quad> quads(wb::Effect effect) {
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(win);
        std::vector<Quad> out;
        for (const wb::DrawCmd& c : dl.commands) {
            if (c.effect != effect) continue;
            for (std::uint32_t i = c.indexOffset; i + 6 <= c.indexOffset + c.indexCount; i += 6) {
                const auto &a = dl.vertices[dl.indices[i]], &b = dl.vertices[dl.indices[i + 2]];
                out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y},
                               {a.uv.x, a.uv.y, b.uv.x - a.uv.x, b.uv.y - a.uv.y},
                               c.clip,
                               a.color});
            }
        }
        return out;
    }
    // Where the glyph of each byte is.
    std::map<int, Rect> glyphs() {
        std::map<int, Rect> out;
        for (const Quad& q : quads(wb::Effect::Textured))
            if (q.uv.x >= ByteFont::kFirst) out[static_cast<int>(q.uv.x - ByteFont::kFirst)] = q.box;
        return out;
    }
    std::vector<Quad> pictures() {
        std::vector<Quad> out = quads(wb::Effect::Textured);
        std::erase_if(out, [](const Quad& q) { return q.uv.x >= ByteFont::kFirst; });
        return out;
    }
    // The box around everything drawn in `c`, whatever its shape.
    std::optional<Rect> painted(Color c) {
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(win);
        float x0 = HUGE_VALF, y0 = HUGE_VALF, x1 = -HUGE_VALF, y1 = -HUGE_VALF;
        for (const auto& v : dl.vertices) {
            if (v.color != c.packABGR()) continue;
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
        if (x0 > x1) return std::nullopt;
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }
    void pointer(PointerAction a, Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0});
        ctx.update(0);
    }
    void press(Vec2 p) {
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
    void pad(wb::GamepadButton b, bool repeat = false) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true, 0, repeat});
        ctx.update(0);
    }
};

// The left edge of the leftmost glyph and the right edge of the rightmost.
std::pair<float, float> extent(const std::map<int, Rect>& glyphs) {
    float lo = HUGE_VALF, hi = -HUGE_VALF;
    for (const auto& [byte, r] : glyphs) {
        lo = std::min(lo, r.x);
        hi = std::max(hi, r.x + r.w);
    }
    return {lo, hi};
}

// The fraction of the free room before a text aligned `a` in a layout from `d`.
float before(Align a, LayoutDirection d) {
    if (a == Align::Center) return 0.5f;
    return (a == Align::End) == (d == kLtr) ? 1.f : 0.f;
}

// Whether a text aligned `a` shows its paragraph's start when it is cut.
bool keepsStart(Align a) { return a == Align::Start || a == Align::Fill; }

// A picture's texture coordinates are those of `want`.
void checkUv(const Quad& q, Rect want) {
    CHECK(q.uv.x == Approx(want.x));
    CHECK(q.uv.w == Approx(want.w));
    CHECK(q.uv.y == Approx(want.y));
    CHECK(q.uv.h == Approx(want.h));
}

}  // namespace

// --- text ---

TEST_CASE("controls mirror: text starts where the layout starts") {
    struct Text {
        std::string utf8;
        std::vector<int> order;  // its bytes with a glyph, from the left
    };
    const Text texts[] = {{"abc", {0, 1, 2}},
                          {kHebrew.substr(0, 6), {4, 2, 0}},
                          {"ab " + kHebrew.substr(0, 4), {0, 1, 5, 3}},
                          {"-5", {0, 1}},
                          {"12/30", {0, 1, 2, 3, 4}}};
    enum class How { Label, Rich, Drawn };
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const Text& t : texts)
                for (const How how : {How::Label, How::Rich, How::Drawn}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(t.utf8);
                    CAPTURE(static_cast<int>(how));
                    Fixture f(d);
                    const Rect box{40, 20, 200, 30};
                    std::optional<Rect> returned;
                    if (how == How::Drawn) {
                        auto& w = f.at<Drawing>({0, 0, 400, 300});
                        w.draw = [&](const Drawing& self, wb::Painter& p) {
                            returned = self.drawText(p, t.utf8, box, {.align = a});
                        };
                    } else {
                        auto& label = f.at<wb::Label>(box, t.utf8).setTextAlign(a);
                        if (how == How::Rich) label.setRichText(wb::RichText::parse("[b]" + t.utf8 + "[/b]"));
                    }
                    const auto glyphs = f.glyphs();
                    std::vector<int> order;
                    for (const auto& [byte, r] : glyphs) order.push_back(byte);
                    std::ranges::sort(order, {}, [&](int byte) { return glyphs.at(byte).x; });
                    CHECK(order == t.order);
                    const float cells = t.utf8.starts_with("ab ") ? 5.f : static_cast<float>(t.order.size());
                    const float left = box.x + (box.w - 12 * cells) * before(a, d);
                    const auto [lo, hi] = extent(glyphs);
                    CHECK(lo == Approx(left));
                    CHECK(hi == Approx(left + 12 * cells));
                    if (how == How::Drawn) {
                        REQUIRE(returned);
                        CHECK(returned->x == Approx(left));
                        CHECK(returned->w == Approx(12 * cells));
                    }
                }
}

TEST_CASE("controls mirror: a text measures the same in both layouts, and hangs off its point from the start") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        auto& w = f.at<Drawing>({0, 0, 400, 300});
        CHECK(w.measureText("abcd").w == Approx(48));
        CHECK(w.measureText(kHebrew).w == Approx(96));
        CHECK(w.measureText("ab cd", {.options = {.maxWidth = 30, .wrap = true}}) == Size{24, 48});
        for (const Align a : kAligns) {
            Rect box;
            w.draw = [&](const Drawing& self, wb::Painter& p) { box = self.drawTextAt(p, "abcd", {200, 100}, {.align = a}); };
            const auto glyphs = f.glyphs();
            CHECK(box.x == Approx(200 - 48 * before(a, d)));
            CHECK(glyphs.at(0).x == Approx(box.x));
        }
    }
}

TEST_CASE("controls mirror: each line of a wrapped text starts where the layout starts") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const bool rich : {false, true}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(static_cast<int>(a));
                CAPTURE(rich);
                Fixture f(d);
                auto& label = f.at<wb::Label>({40, 20, 60, 100}, "abcd ef").setWrap(true).setTextAlign(a);
                if (rich) label.setRichText(wb::RichText::parse("abcd ef"));
                const auto g = f.glyphs();
                CHECK(g.at(0).x == Approx(40 + 12 * before(a, d)));
                CHECK(g.at(5).x == Approx(40 + 36 * before(a, d)));
                CHECK(g.at(5).y > g.at(0).y);
            }
}

TEST_CASE("controls mirror: a provider is asked for the screen's sides") {
    for (const LayoutDirection d : kBoth) {
        Fixture f(d);
        auto& label = f.at<wb::Label>({40, 20, 60, 100}, "").setWrap(true).setRichText(wb::RichText::parse("abcd ef"));
        f.font->aligns.clear();
        f.glyphs();
        REQUIRE_FALSE(f.font->aligns.empty());
        CHECK(f.font->aligns.back() == (d == kLtr ? Align::Start : Align::End));
        label.setTextAlign(Align::End);
        f.glyphs();
        CHECK(f.font->aligns.back() == (d == kLtr ? Align::End : Align::Start));
    }
}

TEST_CASE("controls mirror: an ellipsis stands at the end of its paragraph") {
    for (const LayoutDirection d : kBoth)
        for (const bool rich : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(rich);
            Fixture f(d);
            auto& english = f.at<wb::Label>({40, 20, 60, 30}, "abcdefgh").setElide(true);
            if (rich) english.setRichText(wb::RichText::parse("abcdefgh"));
            auto g = f.glyphs();
            CHECK(g.size() == 5);
            CHECK(g.at(0).x == Approx(40));
            CHECK(g.at(4).x == Approx(88));  // the ellipsis has the first byte cut
            english.setVisible(false, wb::Transition::Immediate);
            auto& hebrew = f.at<wb::Label>({40, 20, 60, 30}, kHebrew).setElide(true);
            if (rich) hebrew.setRichText(wb::RichText::parse(kHebrew));
            g = f.glyphs();
            CHECK(g.size() == 5);
            CHECK(g.at(0).x == Approx(88));
            CHECK(g.at(8).x == Approx(40));
        }
}

// --- text too wide for its box ---

TEST_CASE("controls mirror: a text cut at Start shows its paragraph's start, and at Center and End stays aligned") {
    enum class How { Label, Rich, Drawn };
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const How how : {How::Label, How::Rich, How::Drawn})
                for (const bool hebrew : {false, true}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(static_cast<int>(how));
                    CAPTURE(hebrew);
                    const std::string text = hebrew ? kHebrew : "abcdefgh";
                    Fixture f(d);
                    const Rect box{100, 20, 60, 30};
                    std::optional<Rect> returned;
                    if (how == How::Drawn) {
                        f.at<Drawing>({0, 0, 400, 300}).draw = [&](const Drawing& self, wb::Painter& p) {
                            returned = self.drawText(p, text, box, {.align = a});
                        };
                    } else {
                        auto& label = f.at<wb::Label>(box, text).setTextAlign(a);
                        if (how == How::Rich) label.setRichText(wb::RichText::parse("[u]" + text + "[/u]"));
                    }
                    const float left = keepsStart(a) ? (hebrew ? 64.f : 100.f) : 100 - 36 * before(a, d);
                    const auto [lo, hi] = extent(f.glyphs());
                    CHECK(lo == Approx(left));
                    CHECK(hi == Approx(left + 96));
                    CHECK(f.glyphs().at(0).x == Approx(hebrew ? left + 84 : left));
                    if (returned) CHECK(*returned == Rect{left, 23, 96, 24});
                    for (const Quad& q : f.quads(wb::Effect::Textured)) CHECK(q.clip == box);
                }
}

TEST_CASE("controls mirror: a text that runs into the padding and still shows whole stays aligned") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const bool hebrew : {false, true})
                for (const int how : {0, 1, 2}) {  // one line, two lines, rich text
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(hebrew);
                    CAPTURE(how);
                    Fixture f(d);
                    // The content is 80 wide, the text 96, the label 120.
                    std::string text = hebrew ? kHebrew : "abcdefgh";
                    auto& label = f.at<wb::Label>({100, 20, 120, 60}, how == 1 ? text + "\nx" : text).setTextAlign(a);
                    if (how == 2) label.setRichText(wb::RichText::parse(text));
                    label.setStylePatch(wb::StylePatch{.padding = wb::Insets{20, 0, 20, 0}, .fontSize = 20});
                    auto g = f.glyphs();
                    g.erase(static_cast<int>(text.size()) + 1);
                    CHECK(extent(g).first == Approx(120 - 16 * before(a, d)));
                }
}

TEST_CASE("controls mirror: each line cut at Start shows its own paragraph's start") {
    // A long English line, a short one, a long Hebrew one.
    const std::string text = "abcdefgh\nij\n" + kHebrew;
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const int how : {0, 1, 2}) {  // a Label, rich text, drawText
                CAPTURE(static_cast<int>(d));
                CAPTURE(static_cast<int>(a));
                CAPTURE(how);
                Fixture f(d);
                const Rect box{100, 20, 60, 100};
                Rect returned;
                if (how == 2) {
                    f.at<Drawing>({0, 0, 400, 300}).draw = [&](const Drawing& self, wb::Painter& p) {
                        returned = self.drawText(p, text, box, {.align = a});
                    };
                } else {
                    auto& label = f.at<wb::Label>(box, text).setTextAlign(a);
                    if (how == 1) label.setRichText(wb::RichText::parse(text));
                }
                const auto g = f.glyphs();
                const float aligned = 100 - 36 * before(a, d);  // a long line's left
                const float english = keepsStart(a) ? 100 : aligned;
                const float hebrew = keepsStart(a) ? 64 : aligned;
                CHECK(g.at(0).x == Approx(english));
                CHECK(g.at(7).x == Approx(english + 84));
                CHECK(g.at(9).x == Approx(100 + 36 * before(a, d)));
                CHECK(g.at(12).x == Approx(hebrew + 84));
                CHECK(g.at(26).x == Approx(hebrew));
                if (how == 2) {
                    CHECK(returned.x == Approx(keepsStart(a) ? 64 : aligned));
                    CHECK(returned.w == Approx(keepsStart(a) ? 132 : 96));
                }
            }
}

TEST_CASE("controls mirror: the box of a text whose cut lines all read one way is where they are") {
    for (const LayoutDirection d : kBoth)
        for (const bool hebrew : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(hebrew);
            Fixture f(d);
            const std::string line = hebrew ? kHebrew : "abcdefgh";
            Rect returned;
            f.at<Drawing>({0, 0, 400, 300}).draw = [&](const Drawing& self, wb::Painter& p) {
                returned = self.drawText(p, line + "\n" + line, {100, 20, 60, 100});
            };
            const auto [lo, hi] = extent(f.glyphs());
            CHECK(lo == Approx(hebrew ? 64 : 100));
            CHECK(returned == Rect{lo, 46, 96, 48});
            CHECK(hi == Approx(lo + 96));
        }
}

TEST_CASE("controls mirror: a text whose glyphs show whole stays aligned, however wide its advance is") {
    enum class How { Label, Lines, Rich, Block, Drawn };
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const How how : {How::Label, How::Lines, How::Rich, How::Block, How::Drawn})
                for (const bool hebrew : {false, true})
                    // 96 wide, with 3 blank at each side: whole at the first, half a pixel over at the
                    // second, and really cut at the third.
                    for (const float width : {94.f, 92.5f, 80.f}) {
                        CAPTURE(static_cast<int>(d));
                        CAPTURE(static_cast<int>(a));
                        CAPTURE(static_cast<int>(how));
                        CAPTURE(hebrew);
                        CAPTURE(width);
                        Fixture f(d);
                        f.font->bearing = 3;
                        f.font->tellsLines = how != How::Block;
                        const std::string text = hebrew ? kHebrew : "abcdefgh";
                        const Rect box{100, 20, width, 60};
                        if (how == How::Drawn) {
                            f.at<Drawing>({0, 0, 400, 300}).draw = [&](const Drawing& self, wb::Painter& p) {
                                self.drawText(p, text, box, {.align = a});
                            };
                        } else {
                            auto& label = f.at<wb::Label>(box, how == How::Lines ? text + "\n" : text).setTextAlign(a);
                            if (how == How::Rich || how == How::Block) label.setRichText(wb::RichText::parse(text));
                        }
                        const bool cut = keepsStart(a) && width == 80.f;
                        const float at = cut ? (hebrew ? 1.f : 0.f) : before(a, d);
                        // Several lines go by their glyphs, unless they stay where the run has them.
                        const float ink = how == How::Lines && at > 0 ? (width - 90) * at : (width - 96) * at + 3;
                        CHECK(std::fabs(extent(f.glyphs()).first - (100 + ink)) <= 1);  // on whole pixels
                    }
}

TEST_CASE("controls mirror: a text in its own measured box keeps its side while a transform scales it") {
    for (const LayoutDirection d : kBoth)
        for (const bool hebrew : {false, true})
            for (const float scale : {1.f, 1.03f, 1.1f, 1.5f}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(hebrew);
                CAPTURE(scale);
                Fixture f(d);
                f.font->bearing = 2;
                f.font->grow = 1.02f;  // 97.9 for 96
                auto& label = f.at<wb::Label>({100, 20, 96, 30}, hebrew ? kHebrew : "abcdefgh");
                label.setRenderTransform({.scale = {scale, scale}, .origin = {0, 0}});
                const float advance = scale == 1.f ? 96.f : 96 * 1.02f;
                const float left = 100 + scale * ((96 - advance) * before(Align::Start, d) + 2);
                CHECK(std::fabs(extent(f.glyphs()).first - left) <= 1);
                // Half the room: it is cut, and shows its start.
                label.layout().preferred = Size{48, 30};
                const float start = 100 + scale * ((48 - advance) * (hebrew ? 1.f : 0.f) + 2);
                CHECK(std::fabs(extent(f.glyphs()).first - start) <= 1);
            }
}

TEST_CASE("controls mirror: rich text without lines from its provider shows its first paragraph's start") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const char* first : {"", "- ", "[b]1[/b]"})
                for (const bool hebrew : {false, true}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(first);
                    CAPTURE(hebrew);
                    Fixture f(d);
                    f.font->tellsLines = false;
                    auto& label = f.at<wb::Label>({100, 20, 60, 100}, "").setTextAlign(a);
                    // The second paragraph reads the other way, and does not count.
                    label.setRichText(wb::RichText::parse(first + (hebrew ? kHebrew + "\nab" : "abcdefgh\n" + kHebrew)));
                    const auto g = f.glyphs();
                    const auto [lo, hi] = extent(g);
                    CHECK(lo == Approx(100 + (60 - (hi - lo)) * (keepsStart(a) ? (hebrew ? 1.f : 0.f) : before(a, d))));
                }
}

TEST_CASE("controls mirror: a wrapped word too wide for the box shows its start, and the other lines are aligned") {
    for (const LayoutDirection d : kBoth)
        for (const bool rich : {false, true})
            for (const bool hebrew : {false, true}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(rich);
                CAPTURE(hebrew);
                // Cells of 12 in a box of 10: one to a line, each cut at the end of its paragraph.
                const std::string text = hebrew ? kHebrew.substr(0, 4) : "ab";
                Fixture f(d);
                auto& label = f.at<wb::Label>({100, 20, 10, 100}, text).setWrap(true);
                if (rich) label.setRichText(wb::RichText::parse(text));
                const auto g = f.glyphs();
                REQUIRE(g.size() == 2);
                for (const auto& [byte, r] : g) CHECK(r.x == Approx(hebrew ? 98 : 100));
            }
}

TEST_CASE("controls mirror: what stands in a rich line goes with it") {
    Fixture f(kRtl);
    // The first line, 8 cells, is too wide for 60. The second, 3 cells and a box of 12, fits.
    auto& label = f.at<wb::Label>({100, 20, 60, 100}, "");
    label.setStylePatch(wb::StylePatch{.foreground = Color{1, 2, 3, 255},
                                       .padding = wb::Insets{},
                                       .fontSize = 20,
                                       .textShadow = wb::TextShadow{{0, 40}, 0, {9, 9, 9, 255}}});
    label.setRichText(wb::RichText::parse("[u]abcdefgh[/u]\nx[u]yz[/u][img=dot 12 12]"));
    f.ctx.setTextureResolver([](std::string_view) { return wb::TextureRef{wb::TextureId{7}, {8, 8}, {}}; });
    f.glyphs();
    const auto g = f.glyphs();  // the picture's name is known from the second frame on
    CHECK(g.at(0).x == Approx(100));
    CHECK(g.at(9).x == Approx(112));
    std::vector<Rect> lines;
    for (const Quad& q : f.quads(wb::Effect::Solid))
        if (q.color == Color{1, 2, 3, 255}.packABGR()) lines.push_back(q.box);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].x == Approx(100));
    CHECK(lines[0].w == Approx(96));
    CHECK(lines[1].x == Approx(124));
    CHECK(lines[1].w == Approx(24));
    std::vector<Quad> dots = f.pictures();
    REQUIRE(dots.size() == 1);
    CHECK(dots[0].box.x == Approx(148));
    // The shadow lies under each line.
    std::vector<float> shadow;
    for (const Quad& q : f.quads(wb::Effect::Textured))
        if (q.color == Color{9, 9, 9, 255}.packABGR()) shadow.push_back(q.box.x);
    REQUIRE(shadow.size() == 11);
    CHECK(shadow[0] == Approx(100));
    CHECK(shadow[8] == Approx(112));
}

TEST_CASE("controls mirror: the first letter decides as the whole paragraph's levels do") {
    const char32_t pieces[] = {U'a', U'1', U' ', U'-', 0x5D0, 0x627, 0x661, 0x2066, 0x2067, 0x2068, 0x2069, 0x202B, 0x200F, 0x2029};
    std::mt19937 random(7);
    int rtl = 0;
    for (int i = 0; i < 4000; ++i) {
        std::string s;
        for (unsigned n = random() % 7; n > 0; --n) {
            const char32_t c = pieces[random() % std::size(pieces)];
            if (c < 0x80) {
                s += static_cast<char>(c);
            } else if (c < 0x800) {
                s += static_cast<char>(0xC0 | (c >> 6));
                s += static_cast<char>(0x80 | (c & 0x3F));
            } else {
                s += static_cast<char>(0xE0 | (c >> 12));
                s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                s += static_cast<char>(0x80 | (c & 0x3F));
            }
        }
        for (const auto d : {wb::TextDirection::Auto, wb::TextDirection::LeftToRight, wb::TextDirection::RightToLeft}) {
            const bool want = wb::detail::resolveBidi(s, d).base == 1;
            if (wb::detail::readsRightToLeft(s, d) != want) FAIL_CHECK("differs for \"", s, "\"");
            rtl += want ? 1 : 0;
        }
    }
    CHECK(rtl > 4500);
}

TEST_CASE("controls mirror: the line under a mnemonic stays under its letter") {
    const Color ink{10, 200, 30, 255};
    for (const LayoutDirection d : kBoth)
        for (const float width : {200.f, 94.f, 60.f})  // roomy, whole with its bearings, cut
            for (const bool hebrew : {false, true}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(width);
                CAPTURE(hebrew);
                Fixture f(d);
                f.font->bearing = 3;
                const std::string text = hebrew ? kHebrew : "abcdefgh";
                const std::size_t at = hebrew ? 4 : 2;
                f.at<Drawing>({0, 0, 400, 300}).draw = [&](const Drawing& self, wb::Painter& p) {
                    const Rect box{100, 20, width, 30};
                    wb::detail::paintText(p, self, text, box, ink, {});
                    wb::detail::paintMnemonicLine(p, self, text, at, box, ink);
                };
                const auto lines = f.quads(wb::Effect::Solid);
                REQUIRE(lines.size() == 1);
                const Rect letter = f.glyphs().at(static_cast<int>(at));
                CHECK(lines[0].box.x == Approx(letter.x - 3));  // the line is as wide as the advance
                CHECK(lines[0].box.w == Approx(12));
            }
}

// --- buttons and toggles ---

TEST_CASE("controls mirror: what does not fit is lost at the end of a button") {
    Fixture f;
    auto& b = f.at<wb::Button>({100, 20, 110, 30}, "abcdefgh");
    b.add<wb::Image>(wb::TextureId{5}, Size{20, 20});
    auto& trail = b.add<wb::Image>(wb::TextureId{6}, Size{10, 10});
    b.setTrailing(&trail);
    f.ctx.update(0);
    CHECK(b.children()[0]->bounds() == Rect{190, 25, 20, 20});
    // 110 less the two pictures and two gaps: 68, five cells with the ellipsis.
    auto g = f.glyphs();
    CHECK(g.size() == 5);
    CHECK(g.at(0).x == Approx(124));  // up to the first picture's gap
    CHECK(g.at(4).x == Approx(172));
    CHECK(trail.bounds() == Rect{100, 30, 10, 10});
    b.setText(kHebrew);
    g = f.glyphs();
    CHECK(g.size() == 5);
    CHECK(g.at(0).x == Approx(172));  // its first letter beside the first picture
    CHECK(g.at(8).x == Approx(124));
    // Too narrow for all of it: the end of the group goes over the left edge.
    b.layout().preferred = Size{30, 30};
    f.ctx.update(0);
    CHECK(b.children()[0]->bounds() == Rect{110, 25, 20, 20});
    CHECK(trail.bounds().x == Approx(88));
}

TEST_CASE("controls mirror: a button's group goes to the side its alignment names") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(a));
            Fixture f(d);
            auto& b = f.at<wb::Button>({100, 20, 200, 30}, "abc").setContentAlign(a);
            b.add<wb::Image>(wb::TextureId{5}, Size{20, 20});
            const float left = 100 + (200 - 62) * before(a, d);
            const auto g = f.glyphs();
            CHECK(b.children()[0]->bounds().x == Approx(d == kLtr ? left : left + 42));
            CHECK(g.at(0).x == Approx(d == kLtr ? left + 26 : left));
        }
}

TEST_CASE("controls mirror: uneven padding has its left at the start, also in a theme loaded again") {
    const auto theme = [](int left) {
        const std::string pad = "{ padding: 2 4 2 " + std::to_string(left) + "; font-size: 20; }";
        auto parsed = wb::parseTheme("@base dark;\nButton " + pad + "\nCheckbox " + pad + "\nSwitch " + pad + "\nSlider " +
                                     pad + "\nProgressBar " + pad + "\nLabel " + pad + "\nCounter " + pad +
                                     "\nSlider::thumb { background: #123456; border-width: 0; }" +
                                     "\nProgressBar::fill { background: #654321; }");
        REQUIRE(parsed.theme);
        return parsed.theme;
    };
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        f.ctx.setTheme(theme(20));
        auto& col = f.win.root().add<wb::Column>();
        const auto place = [&](wb::Widget& w) { w.layout().preferred.h = 30; };
        auto& button = col.add<wb::Button>("abc");
        auto& check = col.add<wb::Checkbox>("abc");
        auto& toggle = col.add<wb::Switch>("abc");
        auto& label = col.add<wb::Label>("abc");
        auto& counter = col.add<wb::Counter>(777);
        auto& slider = col.add<wb::Slider>(0.f, 100.f, 0.f);
        auto& bar = col.add<wb::ProgressBar>().setValue(0.5f);
        for (wb::Widget* w : std::initializer_list<wb::Widget*>{&button, &check, &toggle, &label, &counter, &slider, &bar})
            place(*w);
        for (const int pad : {20, 32}) {
            CAPTURE(pad);
            if (pad != 20) f.ctx.setTheme(theme(pad));
            f.ctx.update(1);
            f.ctx.update(1);
            const auto left = static_cast<float>(pad);
            const auto from = [&](float x, float w) { return d == kLtr ? x : 400 - x - w; };
            std::vector<float> text;  // the first letter of each
            for (const Quad& q : f.quads(wb::Effect::Textured))
                if (q.uv.x == ByteFont::kFirst) text.push_back(q.box.x);
            REQUIRE(text.size() == 7);  // the counter's digits are three texts
            CHECK(text[0] == Approx(d == kLtr ? left : 400 - left - 36));
            CHECK(text[1] == Approx(d == kLtr ? left + 24 : 400 - left - 24 - 36));
            CHECK(text[2] == Approx(d == kLtr ? left + 44 : 400 - left - 44 - 36));
            CHECK(text[3] == Approx(d == kLtr ? left : 400 - left - 36));
            // The counter's last digit is at the right in both.
            CHECK(text[4] == Approx(400 - (d == kLtr ? 4.f : left) - 12));
            CHECK(toggle.thumbRect().x == Approx(from(left + 2, 16)));
            const auto thumb = f.painted({0x12, 0x34, 0x56, 255});
            REQUIRE(thumb);
            CHECK(thumb->center().x == Approx(from(left, 16) + 8));
            const auto fill = f.painted({0x65, 0x43, 0x21, 255});
            REQUIRE(fill);
            CHECK(fill->center().x == Approx(from(left, (400 - left - 4) / 2) + (400 - left - 4) / 4).epsilon(0.005));
            CHECK(slider.value() == 0);
        }
    }
}

TEST_CASE("controls mirror: a tick keeps its shape in its reflected box") {
    std::vector<Vec2> tick[2];
    for (const LayoutDirection d : kBoth) {
        Fixture f(d);
        auto& c = f.at<wb::Checkbox>({100, 20, 200, 30}, "abc", true);
        c.setStylePatch("indicator", {}, wb::StylePatch{.foreground = Color{7, 77, 177, 255}});
        f.ctx.update(1);
        const float x = d == kLtr ? 100.f : 284.f;
        for (const auto& v : f.ctx.paintWindow(f.win).vertices)
            if (v.color == Color{7, 77, 177, 255}.packABGR()) tick[d == kRtl ? 1 : 0].push_back({v.pos.x - x, v.pos.y});
    }
    REQUIRE_FALSE(tick[0].empty());
    REQUIRE(tick[0].size() == tick[1].size());
    for (std::size_t i = 0; i < tick[0].size(); ++i) {
        CHECK(tick[0][i].x == Approx(tick[1][i].x));
        CHECK(tick[0][i].y == Approx(tick[1][i].y));
    }
}

TEST_CASE("controls mirror: a wrapped toggle has its box at the right of the first line") {
    constexpr Color kBox{7, 77, 177, 255};
    const wb::StylePatch patch{.background = kBox, .borderWidth = 0.f, .radius = 0.f};
    // Two lines of 24, "abcd" and "ef".
    const auto check = [&](Fixture& f, Rect box, float textRight) {
        f.ctx.update(1);
        const auto painted = f.painted(kBox);
        REQUIRE(painted);
        CHECK(painted->x == Approx(box.x));
        CHECK(painted->y == Approx(box.y));
        CHECK(painted->w == Approx(box.w));
        CHECK(painted->h == Approx(box.h));
        const auto g = f.glyphs();
        CHECK(g.at(3).x + g.at(3).w == Approx(textRight));
        CHECK(g.at(6).x + g.at(6).w == Approx(textRight));
        CHECK(g.at(6).y == Approx(g.at(0).y + 24));
    };
    {
        Fixture f;
        f.at<wb::Checkbox>({100, 20, 80, 48}, "abcd ef").setWrap(true).setStylePatch("indicator", {}, patch);
        check(f, {164, 24, 16, 16}, 156);
    }
    {
        Fixture f;
        auto& s = f.at<wb::Switch>({100, 20, 100, 48}, "abcd ef").setWrap(true);
        s.setStylePatch("track", {}, patch);
        check(f, {164, 22, 36, 20}, 156);
        CHECK(s.thumbRect() == Rect{182, 24, 16, 16});
    }
    {  // the padding's left is at the right
        Fixture f;
        auto& s = f.at<wb::Switch>({100, 20, 108, 58}, "abcd ef").setWrap(true);
        s.setStylePatch("track", {}, patch);
        s.setStylePatch(wb::StylePatch{.padding = wb::Insets{3, 4, 5, 6}, .fontSize = 20});
        check(f, {169, 26, 36, 20}, 161);
        CHECK(s.thumbRect() == Rect{187, 28, 16, 16});
    }
}

TEST_CASE("controls mirror: a switch's thumb slides to the left") {
    Fixture f;
    auto& s = f.at<wb::Switch>({100, 20, 200, 30}, "abc");
    s.setStylePatch("thumb", {}, wb::StylePatch{.transitionSeconds = 1.f});
    f.ctx.update(0);
    CHECK(s.thumbRect() == Rect{282, 27, 16, 16});
    f.press({290, 35});
    CHECK(s.checked());
    f.ctx.update(0.5);
    CHECK(s.thumbRect().x < 282);
    CHECK(s.thumbRect().x > 266);
    f.ctx.update(1);
    CHECK(s.thumbRect() == Rect{266, 27, 16, 16});
    f.press({110, 35});  // where the switch is left to right there is nothing of it but its box
    CHECK_FALSE(s.checked());
}

TEST_CASE("controls mirror: a radio's arrow keys go the way they point") {
    Fixture f;
    auto& row = f.win.root().add<wb::Row>();
    wb::Radio* r[3] = {};
    for (auto*& radio : r) radio = &row.add<wb::Radio>("x");
    f.ctx.update(0);
    REQUIRE(r[0]->bounds().x > r[1]->bounds().x);
    r[0]->setChecked(true);
    r[0]->focus();
    f.key(Key::Left);
    CHECK(r[1]->checked());
    f.key(Key::Down);
    CHECK(r[2]->checked());
    f.key(Key::Right);
    CHECK(r[1]->checked());
    f.key(Key::Up);
    CHECK(r[0]->checked());
    // The row placed them, whatever a radio's own direction is.
    r[0]->setLayoutDirection(kLtr);
    f.key(Key::Left);
    CHECK(r[1]->checked());
}

// --- slider and bars ---

TEST_CASE("controls mirror: a slider has its minimum at the right") {
    Fixture f;
    // The thumb's centre goes over 200 units, from 308 to 108.
    auto& s = f.at<wb::Slider>({100, 20, 216, 20}, 0.f, 100.f, 0.f);
    std::vector<float> emitted;
    s.onChange([&](float v) { emitted.push_back(v); });
    SUBCASE("a press and a drag") {
        f.press({258, 30});
        CHECK(s.value() == Approx(25));
        f.pointer(PointerAction::Down, {208, 30});
        CHECK(s.value() == Approx(50));
        f.pointer(PointerAction::Move, {128, 200});
        CHECK(s.value() == Approx(90));
        f.pointer(PointerAction::Move, {0, 30});
        CHECK(s.value() == 100);
        f.pointer(PointerAction::Move, {390, 30});
        CHECK(s.value() == 0);
        f.pointer(PointerAction::Up, {390, 30});
        CHECK(emitted.size() == 5);
    }
    SUBCASE("the wheel does nothing, as left to right") {
        s.setValue(50);
        for (const Vec2 delta : {Vec2{0, 1}, Vec2{0, -1}, Vec2{1, 0}, Vec2{-1, 0}}) {
            f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{200, 30}, delta});
            f.ctx.update(0);
        }
        CHECK(s.value() == 50);
    }
    SUBCASE("keys and the D-pad") {
        s.setStep(5).setValue(50);
        s.focus();
        f.key(Key::Left);
        CHECK(s.value() == 55);
        f.key(Key::Right);
        f.key(Key::Right);
        CHECK(s.value() == 45);
        f.key(Key::PageUp);
        CHECK(s.value() == 95);
        f.key(Key::PageDown);
        CHECK(s.value() == 45);
        f.key(Key::Home);
        CHECK(s.value() == 0);
        f.key(Key::End);
        CHECK(s.value() == 100);
        f.pad(wb::GamepadButton::DPadRight);
        f.pad(wb::GamepadButton::DPadRight, true);
        f.pad(wb::GamepadButton::DPadRight, true);
        CHECK(s.value() == 85);
        f.pad(wb::GamepadButton::DPadLeft);
        f.pad(wb::GamepadButton::DPadLeft, true);
        CHECK(s.value() == 95);
    }
    SUBCASE("a direction set while it is dragged") {
        f.pointer(PointerAction::Down, {258, 30});
        CHECK(s.value() == Approx(25));
        f.ctx.setLayoutDirection(kLtr);
        f.ctx.update(0);
        f.pointer(PointerAction::Move, {258, 31});
        CHECK(s.value() == Approx(75));
        f.pointer(PointerAction::Up, {258, 31});
    }
    SUBCASE("what it fills") {
        s.setStylePatch("fill", {}, wb::StylePatch{.background = Color{3, 33, 133, 255}, .radius = 0.f});
        s.setValue(25);
        const auto fill = f.painted({3, 33, 133, 255});
        REQUIRE(fill);
        CHECK(fill->x == Approx(258).epsilon(0.005));
        CHECK(fill->x + fill->w == Approx(316).epsilon(0.005));
    }
}

TEST_CASE("controls mirror: a vertical slider keeps its ways") {
    for (const LayoutDirection d : kBoth) {
        Fixture f(d);
        auto& s = f.at<wb::Slider>({100, 20, 20, 216}, 0.f, 100.f, 0.f);
        s.setOrientation(wb::Orientation::Vertical);
        f.ctx.update(0);
        f.press({103, 78});
        CHECK(s.value() == Approx(75));
        s.setStep(5);
        s.focus();
        f.key(Key::Up);
        CHECK(s.value() == 80);
        f.key(Key::Down);
        f.key(Key::Left);
        f.key(Key::Right);
        f.pad(wb::GamepadButton::DPadLeft);
        CHECK(s.value() == 75);
        f.pad(wb::GamepadButton::DPadUp);
        CHECK(s.value() == 80);
    }
}

TEST_CASE("controls mirror: a progress bar's segment goes from the right to the left") {
    Fixture f;
    auto& bar = f.at<wb::ProgressBar>({100, 20, 200, 6});
    bar.setStylePatch("fill", {}, wb::StylePatch{.background = Color{3, 33, 133, 255}, .radius = 0.f});
    bar.setIndeterminate(true);
    std::vector<float> at;
    for (int i = 0; i < 3; ++i) {
        f.ctx.update(wb::ProgressBar::kSweepSeconds / 4);
        const auto r = f.painted({3, 33, 133, 255});
        REQUIRE(r);
        at.push_back(r->center().x);
    }
    CHECK(at[0] > at[1]);
    CHECK(at[1] == Approx(200).epsilon(0.005));
    CHECK(at[1] > at[2]);
}

TEST_CASE("controls mirror: a value bar fills from the start, unless a side was set") {
    const Color fill{3, 33, 133, 255}, lag{200, 1, 1, 255};
    Fixture f;
    auto& bar = f.at<wb::ValueBar>({100, 20, 200, 10});
    bar.setStylePatch("fill", {}, wb::StylePatch{.background = fill, .radius = 0.f});
    bar.setStylePatch("lag", {}, wb::StylePatch{.background = lag, .radius = 0.f});
    const auto shows = [&](Color c, float x0, float x1) {
        const auto r = f.painted(c);
        REQUIRE(r);
        CHECK(r->x == Approx(x0).epsilon(0.006));
        CHECK(r->x + r->w == Approx(x1).epsilon(0.006));
    };
    CHECK(bar.fillFrom() == wb::Edge::Right);
    bar.setValueImmediate(1);
    bar.setValue(0.25f);
    f.ctx.update(0.2);  // the fill is there, the delayed part still holds
    shows(fill, 250, 300);
    shows(lag, 100, 250);
    f.ctx.setLayoutDirection(kLtr);
    CHECK(bar.fillFrom() == wb::Edge::Left);
    shows(fill, 100, 150);
    shows(lag, 150, 300);
    bar.setFillFrom(wb::Edge::Left);  // the side it has already: from now on it is set
    f.ctx.setLayoutDirection(kRtl);
    CHECK(bar.fillFrom() == wb::Edge::Left);
    shows(fill, 100, 150);
    bar.setFillFrom(wb::Edge::Right);
    f.ctx.setLayoutDirection(kLtr);
    CHECK(bar.fillFrom() == wb::Edge::Right);
    shows(fill, 250, 300);
}

TEST_CASE("controls mirror: a counter keeps its last digit's place and its order") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        auto& c = f.at<wb::Counter>({100, 20, 200, 30}, 9).setPrefix("$").setSuffix("k").setSeconds(1);
        const auto xs = [&] {
            std::vector<float> out;
            for (const Quad& q : f.quads(wb::Effect::Textured)) out.push_back(q.box.x);
            std::ranges::sort(out);
            return out;
        };
        CHECK(xs() == std::vector<float>{264, 276, 288});
        c.setValue(1234);
        f.ctx.update(0.5);
        CHECK(xs().back() == 288);
        f.ctx.update(1);
        CHECK(c.displayedText() == "$1234k");
        CHECK(xs() == std::vector<float>{228, 240, 252, 264, 276, 288});
    }
}

// --- pictures ---

TEST_CASE("controls mirror: a picture is turned only when asked, and only right to left") {
    const Rect part{0.25f, 0.5f, 0.5f, 0.25f};
    const Rect turned{0.75f, 0.5f, -0.5f, 0.25f};
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        auto& b = f.at<wb::Button>({100, 20, 200, 30}, "abc");
        auto& image = b.add<wb::Image>(wb::TextureId{5}, Size{20, 20}, part);
        CHECK_FALSE(image.mirrorsPicture());
        auto drawn = f.pictures();
        REQUIRE(drawn.size() == 1);
        checkUv(drawn[0], part);
        CHECK(&image.setMirrored(true) == &image);
        CHECK(image.mirrorsPicture());
        CHECK(f.ctx.needsRedraw());
        for (const wb::ImageFit fit : {wb::ImageFit::Contain, wb::ImageFit::Fill}) {
            image.setFit(fit);
            drawn = f.pictures();
            REQUIRE(drawn.size() == 1);
            checkUv(drawn[0], d == kRtl ? turned : part);
        }
        // Cropped to the middle half across.
        image.setFit(wb::ImageFit::Cover);
        image.layout().preferred = Size{10, 20};
        drawn = f.pictures();
        REQUIRE(drawn.size() == 1);
        checkUv(drawn[0], d == kRtl ? Rect{0.625f, 0.5f, -0.25f, 0.25f} : Rect{0.375f, 0.5f, 0.25f, 0.25f});
    }
}

namespace {
// One row with an icon.
class IconModel : public wb::ListModel {
public:
    explicit IconModel(wb::Icon icon) : icon_(std::move(icon)) {}
    std::size_t rowCount() const override { return 1; }
    std::string text(std::size_t, std::size_t) const override { return "x"; }
    std::optional<wb::Icon> icon(std::size_t, std::size_t) const override { return icon_; }

private:
    wb::Icon icon_;
};
}  // namespace

TEST_CASE("controls mirror: an icon in an item view, a gutter and a drag preview is turned only when asked") {
    const Rect part{0.25f, 0.5f, 0.5f, 0.25f};
    const Rect turned{0.75f, 0.5f, -0.5f, 0.25f};
    for (const LayoutDirection d : kBoth)
        for (const bool asked : {false, true})
            for (const int where : {0, 1, 2, 3, 4}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(asked);
                CAPTURE(where);
                const wb::Icon icon{.texture = wb::TextureId{5}, .size = {10, 10}, .uv = part, .mirrored = asked};
                Fixture f(d);
                auto& col = f.win.root().add<wb::Column>();
                const auto model = std::make_shared<IconModel>(icon);
                if (where == 0) {
                    col.add<wb::ListView>().setModel(model).layout().stretch = 1;
                } else if (where == 1) {
                    col.add<wb::GridView>().setModel(model).layout().stretch = 1;
                } else if (where == 2) {
                    auto& table = col.add<wb::TableView>().setModel(model);
                    table.setColumns({{.title = "A", .width = 100}});
                    table.layout().stretch = 1;
                } else if (where == 3) {
                    auto& edit = col.add<wb::TextEdit>();
                    edit.layout().stretch = 1;
                    edit.setText("a");
                    edit.addGutter("g", 20);
                    edit.setGutterMarker("g", 0, wb::GutterMarker{"mark", icon, {}, {}});
                } else {
                    auto& source = col.add<Drawing>();
                    source.layout().stretch = 1;
                    source.setDragSource([&](wb::DragData& data, wb::DragOptions& options) {
                        data.setText("text/plain", "x");
                        options.icon = icon;
                        return true;
                    });
                    f.ctx.update(0);
                    f.pointer(PointerAction::Down, {50, 50});
                    f.pointer(PointerAction::Move, {80, 80});
                }
                f.ctx.update(0);
                const auto drawn = f.pictures();
                REQUIRE(drawn.size() == 1);
                checkUv(drawn[0], d == kRtl && asked ? turned : part);
            }
}

TEST_CASE("controls mirror: an icon in a toolbar, a tab and a menu is turned only when asked") {
    const Rect part{0.25f, 0.5f, 0.5f, 0.25f};
    const Rect turned{0.75f, 0.5f, -0.5f, 0.25f};
    for (const LayoutDirection d : kBoth)
        for (const bool asked : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(asked);
            const wb::Icon icon{.texture = wb::TextureId{5}, .uv = part, .mirrored = asked};
            CHECK((icon == wb::Icon{.texture = wb::TextureId{5}, .uv = part}) == !asked);
            Fixture f(d);
            auto& col = f.win.root().add<wb::Column>();
            auto& commands = f.ctx.commands();
            auto& back = commands.add("back", "Back");
            back.setIcon(icon);
            col.add<wb::Toolbar>().addCommand(back);
            auto& tabs = col.add<wb::TabBar>();
            tabs.addTab({.text = "x", .icon = icon});
            auto& menu = f.win.overlay().add<wb::Menu>();
            menu.addCommand(back);
            menu.openAt(col, {50, 100});
            f.ctx.update(0);
            const auto drawn = f.pictures();
            REQUIRE(drawn.size() == 3);
            for (const Quad& q : drawn) checkUv(q, d == kRtl && asked ? turned : part);
        }
}

TEST_CASE("controls mirror: the room for a slider's shadow is where the thumb goes") {
    const auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Slider", "", {}, "thumb"}, {.shadow = wb::Shadow{{10, 0}, 0, {0, 0, 0, 255}}});
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        f.ctx.setTheme(theme);
        auto& slider = f.at<wb::Slider>({100, 20, 200, 30}, 0.f, 1.f, 0.f);
        slider.setStylePatch(wb::StylePatch{.padding = wb::Insets{40, 0, 4, 0}});
        f.ctx.update(1);
        // The thumb ends 4 from the right, or 40 in a right-to-left layout; its shadow is 10 further.
        const Rect ink = slider.inkBounds();
        CHECK(ink.x + ink.w == Approx(d == kLtr ? 306 : 300));
    }
}

TEST_CASE("controls mirror: a skin is drawn as it is") {
    std::vector<Rect> uv[2];
    for (const LayoutDirection d : kBoth) {
        Fixture f(d);
        auto& b = f.at<wb::Button>({100, 20, 200, 30}, "");
        wb::NineSlice skin;
        skin.texture = wb::TextureId{9};
        skin.textureSize = {30, 30};
        skin.slice = {4, 8, 12, 8};
        b.setSkin(wb::PartSkin{.skin = skin});
        for (const Quad& q : f.pictures()) uv[d == kRtl ? 1 : 0].push_back(q.uv);
    }
    CHECK(uv[0].size() == 9);
    CHECK(uv[0] == uv[1]);
}
