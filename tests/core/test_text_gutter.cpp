#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}, so in a 600 x 400 window the gutter starts at x 8, the
// text box at 8 + gutterWidth(), and row r's top is at 6 + 16.8 r (unscrolled). The gutter part's
// padding is {4, 0, 8, 0}: the line numbers' column is 4 + digits * 8.4 + 8 wide.

namespace {

using wb::GutterMarker;
using wb::PointerAction;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kLeft = 8, kTop = 6;
constexpr wb::Color kRed{255, 0, 0, 255}, kBlue{0, 0, 255, 255}, kGreen{0, 160, 0, 255},
    kOrange{200, 100, 0, 255}, kCyan{0, 200, 200, 255};

float rowTop(std::size_t row) { return kTop + static_cast<float>(row) * kLine; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A TextEdit filling a Column in a 600 x 400 window, under a copy of the dark theme: line
// numbers green, the current line's number red, the text blue, GutterMarker.mark orange and
// GutterMarker.note cyan.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win;
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();

    explicit Fixture(std::string_view text = {}, wb::Size size = {600, 400}) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&platform);
        theme->rule({"TextEdit"}, {.foreground = kBlue});
        theme->rule({"TextEdit", "", {}, "line-number"}, {.foreground = kGreen});
        theme->rule({"TextEdit", "", {}, "line-number-current"}, {.foreground = kRed});
        theme->rule({"GutterMarker", "mark"}, {.foreground = kOrange});
        theme->rule({"GutterMarker", "note"}, {.foreground = kCyan});
        ctx.setTheme(theme);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
    void ptr(PointerAction a, wb::Vec2 p, int clicks = 0, wb::Modifiers m = {}, PointerType t = PointerType::Mouse,
             int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, 0, clicks, m});
        ctx.update(0);
    }
    void click(wb::Vec2 p, wb::Modifiers m = {}) {
        ptr(PointerAction::Down, p, 1, m);
        ptr(PointerAction::Up, p, 0, m);
    }
};

// A glyph quad (textured commands, 6 indices a quad): its top-left and colour.
struct Quad {
    float x = 0, y = 0;
    std::uint32_t color = 0;
};
std::vector<Quad> glyphQuads(const wb::DrawList& dl) {
    std::vector<Quad> out;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
            float x = std::numeric_limits<float>::infinity(), y = x;
            for (std::uint32_t k = 0; k < 6; ++k) {
                x = std::min(x, dl.vertices[dl.indices[i + k]].pos.x);
                y = std::min(y, dl.vertices[dl.indices[i + k]].pos.y);
            }
            out.push_back({x, y, dl.vertices[dl.indices[i]].color});
        }
    }
    return out;
}
std::vector<Quad> quadsOf(const wb::DrawList& dl, wb::Color c) {
    std::vector<Quad> out;
    for (const Quad& q : glyphQuads(dl))
        if (q.color == c.packABGR()) out.push_back(q);
    std::sort(out.begin(), out.end(), [](const Quad& a, const Quad& b) { return std::tie(a.y, a.x) < std::tie(b.y, b.x); });
    return out;
}
// The line numbers' glyph quads (either part's colour), sorted by row then x.
std::vector<Quad> numberQuads(const wb::DrawList& dl) {
    std::vector<Quad> out = quadsOf(dl, kGreen);
    const std::vector<Quad> cur = quadsOf(dl, kRed);
    out.insert(out.end(), cur.begin(), cur.end());
    std::sort(out.begin(), out.end(), [](const Quad& a, const Quad& b) { return std::tie(a.y, a.x) < std::tie(b.y, b.x); });
    return out;
}
// Glyph quads are snapped to physical pixels (scale 1: whole units).
bool near(float a, float b) { return std::abs(a - b) <= 0.5f; }
// The glyph quads of colour c on the row whose top is y.
std::size_t quadsOnRow(const std::vector<Quad>& qs, float y) {
    return static_cast<std::size_t>(std::count_if(qs.begin(), qs.end(), [y](const Quad& q) { return near(q.y, y); }));
}

// The bounding box of the solid vertices of colour c (at scale 1).
std::optional<wb::Rect> solidBox(const wb::DrawList& dl, wb::Color col) {
    const std::uint32_t packed = col.packABGR();
    float x0 = std::numeric_limits<float>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    bool any = false;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
            const auto& v = dl.vertices[dl.indices[i]];
            if (v.color != packed) continue;
            any = true;
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    }
    if (!any) return std::nullopt;
    return wb::Rect{x0, y0, x1 - x0, y1 - y0};
}

GutterMarker dot(std::string cls, std::string tooltip = {}) {
    GutterMarker m;
    m.cls = std::move(cls);
    m.tooltip = std::move(tooltip);
    return m;
}

std::vector<std::size_t> markedLines(const wb::TextEdit& te, std::string_view gutter, std::size_t lines) {
    std::vector<std::size_t> out;
    for (std::size_t l = 0; l < lines; ++l)
        if (te.gutterMarker(gutter, l)) out.push_back(l);
    return out;
}

wb::Popup* shownTip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

}  // namespace

TEST_CASE("line numbers widen with the line count") {
    Fixture f(numberedLines(99));
    CHECK(f.te.gutterWidth() == doctest::Approx(0));
    CHECK_FALSE(f.te.lineNumbers());
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    CHECK(f.te.lineNumbers());
    // Two digits, plus the gutter part's horizontal padding.
    const float two = 4 + 2 * kCell + 8;
    CHECK(f.te.gutterWidth() == doctest::Approx(two));
    // The text box starts after it.
    REQUIRE(f.te.rectAt({0, 0}));
    CHECK(f.te.rectAt({0, 0})->x == doctest::Approx(kLeft + two));
    CHECK(f.te.positionAt({kLeft + two + 2 * kCell + 1, rowTop(0) + 2}) == TextPosition{0, 2});
    // "1" right-aligned in its column: its right edge 8 before the column's end.
    const auto nums = numberQuads(f.paint());
    REQUIRE(!nums.empty());
    CHECK(near(nums[0].x, kLeft + two - 8 - kCell));
    CHECK(near(nums[0].y, rowTop(0)));
    // A hundredth line: three digits.
    f.te.document().replace({{98, 7}, {98, 7}}, "\nline 99");
    f.ctx.update(0);
    const float three = 4 + 3 * kCell + 8;
    CHECK(f.te.gutterWidth() == doctest::Approx(three));
    CHECK(f.te.rectAt({0, 0})->x == doctest::Approx(kLeft + three));
    // A single line still gets two digits' room.
    f.te.setText("x");
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(two));
    // Off again: no gutter.
    f.te.setLineNumbers(false);
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(0));
    CHECK(f.te.rectAt({0, 0})->x == doctest::Approx(kLeft));
    CHECK(numberQuads(f.paint()).empty());
}

TEST_CASE("a wrapped line shows its number on its first row only") {
    // Line 1 is 200 cells: it wraps to several rows in the ~550-unit text box.
    Fixture f("short\n" + std::string(200, 'x') + "\nend");
    f.te.setWrapMode(wb::WrapMode::Viewport).setLineNumbers(true);
    f.ctx.update(0);
    const auto nums = numberQuads(f.paint());
    // "1", "2" and "3", one glyph each: line 1's continuation rows have none.
    REQUIRE(nums.size() == 3);
    CHECK(near(nums[0].y, rowTop(0)));
    CHECK(near(nums[1].y, rowTop(1)));
    // Line 2 starts after line 1's rows.
    REQUIRE(f.te.rectAt({2, 0}));
    const float line2Top = f.te.rectAt({2, 0})->y;
    CHECK(line2Top > rowTop(3) - 0.01f);
    CHECK(near(nums[2].y, line2Top));
    // The wrap width leaves room for the gutter: every row's text is inside the text box.
    const float boxRight = 600 - 8;
    for (const Quad& q : quadsOf(f.paint(), kBlue)) CHECK(q.x + kCell <= boxRight + 0.01f);
}

TEST_CASE("the current line's number uses the current part") {
    Fixture f("a\nb\nc\nd");
    f.te.setLineNumbers(true);
    // Two carets: lines 0 and 2 hold one.
    f.te.setSelections({{{0, 1}, {0, 1}}, {{2, 0}, {2, 0}}}, 0);
    f.ctx.update(0);
    auto current = quadsOf(f.paint(), kRed);
    auto plain = quadsOf(f.paint(), kGreen);
    REQUIRE(current.size() == 2);
    CHECK(near(current[0].y, rowTop(0)));
    CHECK(near(current[1].y, rowTop(2)));
    REQUIRE(plain.size() == 2);
    CHECK(near(plain[0].y, rowTop(1)));
    CHECK(near(plain[1].y, rowTop(3)));
    // A selection's caret end is what counts (its anchor's line is not current).
    f.te.setSelection({{1, 0}, {3, 1}});
    f.ctx.update(0);
    current = quadsOf(f.paint(), kRed);
    REQUIRE(current.size() == 1);
    CHECK(near(current[0].y, rowTop(3)));
}

TEST_CASE("the gutter scrolls vertically and never horizontally") {
    std::string text = numberedLines(200);
    text.insert(0, std::string(300, 'w'));  // line 0 is long: the view scrolls horizontally
    Fixture f(text);
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    const float gw = f.te.gutterWidth();
    CHECK(gw == doctest::Approx(4 + 3 * kCell + 8));
    const auto before = numberQuads(f.paint());
    REQUIRE(!before.empty());
    CHECK(quadsOnRow(before, rowTop(0)) == 1);  // "1"
    const float textX = quadsOf(f.paint(), kBlue)[0].x;
    CHECK(near(textX, kLeft + gw));
    // Horizontally: the text moves, the numbers stay.
    f.te.setScrollOffset({100, 0});
    f.ctx.update(0);
    const auto across = numberQuads(f.paint());
    REQUIRE(across.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(across[i].x == doctest::Approx(before[i].x));
        CHECK(across[i].y == doctest::Approx(before[i].y));
    }
    CHECK(near(quadsOf(f.paint(), kBlue)[0].x, textX - 100));
    // The horizontal range includes the gutter's width: at the largest offset the long line's end
    // (plus the caret) meets the text box's right edge.
    f.te.setScrollOffset({1e6f, 0});
    f.ctx.update(0);
    const auto end = f.te.rectAt({0, 306});  // "www...line 0"
    REQUIRE(end);
    const wb::Rect b = f.te.bounds();
    CHECK(end->x + end->w == doctest::Approx(b.x + b.w - 8));
    CHECK(f.te.scrollOffset().x > 0);
    // Vertically: ten rows down, line 11's number tops the view.
    f.te.setScrollOffset({0, 10 * kLine});
    f.ctx.update(0);
    const auto down = numberQuads(f.paint());
    CHECK(quadsOnRow(down, rowTop(0)) == 2);  // "11"
    CHECK(quadsOnRow(down, rowTop(1)) == 2);  // "12"
    for (const Quad& q : down) {
        CHECK(q.x >= kLeft);
        CHECK(q.x + kCell <= kLeft + gw + 0.01f);
    }
}

TEST_CASE("marker columns order left of the line numbers by order") {
    Fixture f("a\nb\nc");
    f.te.setLineNumbers(true);
    f.te.addGutter("bookmarks", 16);
    f.te.addGutter("diagnostics", 12, -50);
    f.ctx.update(0);
    const float numbers = 4 + 2 * kCell + 8;
    CHECK(f.te.gutterWidth() == doctest::Approx(16 + 12 + numbers));
    CHECK(f.te.rectAt({0, 0})->x == doctest::Approx(kLeft + 16 + 12 + numbers));
    // P19: an existing id or a built-in column's id throws.
    CHECK_THROWS_AS(f.te.addGutter("bookmarks", 10), std::invalid_argument);
    CHECK_THROWS_AS(f.te.addGutter("line-numbers", 10), std::invalid_argument);
    CHECK_THROWS_AS(f.te.addGutter("folding", 10), std::invalid_argument);
    // A dot in each: bookmarks first (order -100), then diagnostics (-50), then the numbers.
    f.te.setGutterMarker("bookmarks", 0, dot("mark"));
    f.te.setGutterMarker("diagnostics", 1, dot("note"));
    f.ctx.update(0);
    const auto& dl = f.paint();
    const auto mark = solidBox(dl, kOrange), note = solidBox(dl, kCyan);
    REQUIRE(mark);
    REQUIRE(note);
    CHECK(mark->x + mark->w / 2 == doctest::Approx(kLeft + 8).epsilon(0.02));
    CHECK(mark->y + mark->h / 2 == doctest::Approx(rowTop(0) + kLine / 2).epsilon(0.02));
    CHECK(note->x + note->w / 2 == doctest::Approx(kLeft + 16 + 6).epsilon(0.02));
    CHECK(note->y + note->h / 2 == doctest::Approx(rowTop(1) + kLine / 2).epsilon(0.02));
    CHECK(near(quadsOf(dl, kGreen)[0].x, kLeft + 28 + numbers - 8 - kCell));
    // P19: unknown ids do nothing; removeGutter says whether it removed one.
    f.te.setGutterMarker("nope", 0, dot("mark"));
    CHECK(f.te.gutterMarker("nope", 0) == nullptr);
    f.te.clearGutterMarkers("nope");
    CHECK_FALSE(f.te.removeGutter("nope"));
    CHECK(f.te.removeGutter("diagnostics"));
    CHECK_FALSE(f.te.removeGutter("diagnostics"));
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(16 + numbers));
    CHECK(f.te.gutterMarker("diagnostics", 1) == nullptr);
    CHECK_FALSE(solidBox(f.paint(), kCyan));
    // Without line numbers, only the marker columns.
    f.te.setLineNumbers(false);
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(16));
    // Equal orders keep the order of adding.
    f.te.addGutter("second", 10, -100);
    f.te.setGutterMarker("second", 0, dot("note"));
    f.ctx.update(0);
    const auto second = solidBox(f.paint(), kCyan);
    REQUIRE(second);
    CHECK(second->x + second->w / 2 == doctest::Approx(kLeft + 16 + 5).epsilon(0.02));
}

TEST_CASE("a marker draws its icon, text or dot in its class colour") {
    Fixture f("a\nb\nc\nd");
    f.te.addGutter("g", 20);
    f.ctx.update(0);
    // The built-in rules: GutterMarker.error in the palette's danger.
    const wb::Color danger = f.theme->tokens().palette.danger;
    CHECK(f.theme->resolve("GutterMarker", "error", {}).foreground == danger);
    CHECK(f.theme->resolve("GutterMarker", "breakpoint", {}).foreground == danger);
    CHECK(f.theme->resolve("GutterMarker", "warning", {}).foreground == f.theme->tokens().palette.warning);
    CHECK(f.theme->resolve("GutterMarker", "info", {}).foreground == f.theme->tokens().palette.primary);
    // A monochrome icon tinted with the class colour, centred in its cell at its own size.
    GutterMarker icon = dot("mark");
    icon.icon = wb::Icon{wb::TextureId{77}, {10, 10}, {0, 0, 1, 1}, true};
    f.te.setGutterMarker("g", 0, icon);
    // A full-colour icon untinted.
    GutterMarker colour = dot("mark");
    colour.icon = wb::Icon{wb::TextureId{78}, {10, 10}, {0, 0, 1, 1}, false};
    f.te.setGutterMarker("g", 1, colour);
    // Text when there is no icon.
    GutterMarker text = dot("note");
    text.text = "!";
    f.te.setGutterMarker("g", 2, text);
    // Else a dot: 0.6 of the smaller of the column width and the line height.
    f.te.setGutterMarker("g", 3, dot("error"));
    f.ctx.update(0);
    const auto& dl = f.paint();
    auto imageQuad = [&dl](wb::TextureId tex) -> std::optional<std::pair<wb::Rect, std::uint32_t>> {
        for (const auto& cmd : dl.commands) {
            if (cmd.texture != tex || cmd.indexCount < 6) continue;
            float x0 = std::numeric_limits<float>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
            for (std::uint32_t k = 0; k < 6; ++k) {
                const auto& v = dl.vertices[dl.indices[cmd.indexOffset + k]];
                x0 = std::min(x0, v.pos.x);
                y0 = std::min(y0, v.pos.y);
                x1 = std::max(x1, v.pos.x);
                y1 = std::max(y1, v.pos.y);
            }
            return std::pair{wb::Rect{x0, y0, x1 - x0, y1 - y0},
                             dl.vertices[dl.indices[cmd.indexOffset]].color};
        }
        return std::nullopt;
    };
    const auto mono = imageQuad(wb::TextureId{77});
    REQUIRE(mono);
    CHECK(mono->second == kOrange.packABGR());
    CHECK(mono->first.w == doctest::Approx(10));
    CHECK(mono->first.x == doctest::Approx(kLeft + 5).epsilon(0.05));
    CHECK(mono->first.y + 5 == doctest::Approx(rowTop(0) + kLine / 2).epsilon(0.05));
    const auto full = imageQuad(wb::TextureId{78});
    REQUIRE(full);
    CHECK(full->second == wb::Color{255, 255, 255, 255}.packABGR());
    CHECK(full->first.y + 5 == doctest::Approx(rowTop(1) + kLine / 2).epsilon(0.05));
    const auto glyph = quadsOf(dl, kCyan);
    REQUIRE(glyph.size() == 1);
    CHECK(near(glyph[0].x, kLeft + 10 - kCell / 2));
    CHECK(near(glyph[0].y, rowTop(2)));
    const auto circle = solidBox(dl, danger);
    REQUIRE(circle);
    CHECK(circle->w <= 0.6f * 16.8f + 0.01f);
    CHECK(circle->w >= 0.6f * 16.8f - 2);
    CHECK(circle->x + circle->w / 2 == doctest::Approx(kLeft + 10).epsilon(0.02));
    CHECK(circle->y + circle->h / 2 == doctest::Approx(rowTop(3) + kLine / 2).epsilon(0.02));
    // setGutterMarker with nullopt removes; clearGutterMarkers removes them all.
    f.te.setGutterMarker("g", 3, std::nullopt);
    CHECK(f.te.gutterMarker("g", 3) == nullptr);
    REQUIRE(f.te.gutterMarker("g", 2));
    CHECK(f.te.gutterMarker("g", 2)->text == "!");
    f.te.clearGutterMarkers("g");
    CHECK(markedLines(f.te, "g", 4).empty());
    f.ctx.update(0);
    f.paint();  // the same draw list, painted again
    CHECK_FALSE(imageQuad(wb::TextureId{77}));
}

TEST_CASE("a marker's tooltip answers over its cell") {
    Fixture f("a\nb\nc");
    f.te.setTooltip("editor");
    f.te.setLineNumbers(true);
    f.te.addGutter("bp", 16);
    f.te.setGutterMarker("bp", 1, dot("mark", "Breakpoint"));
    f.te.setGutterMarker("bp", 2, dot("mark"));
    f.ctx.update(0);
    const wb::Vec2 over{kLeft + 3, rowTop(1) + 4};
    const auto spot = f.te.tooltipAt(over);
    REQUIRE(spot);
    CHECK(spot->text == "Breakpoint");
    CHECK(spot->anchor.x == doctest::Approx(kLeft));
    CHECK(spot->anchor.w == doctest::Approx(16));
    CHECK(spot->anchor.y == doctest::Approx(rowTop(1)));
    CHECK(spot->anchor.h == doctest::Approx(kLine));
    // No tooltip on line 2's marker, none on the line numbers, none on an unmarked line.
    CHECK_FALSE(f.te.tooltipAt({kLeft + 3, rowTop(2) + 4}));
    CHECK_FALSE(f.te.tooltipAt({kLeft + 16 + 10, rowTop(1) + 4}));
    CHECK_FALSE(f.te.tooltipAt({kLeft + 3, rowTop(0) + 4}));
    // Through the window's hover.
    auto hover = [&](wb::Vec2 at) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, at, 0, 0});
        f.ctx.update(0);
        f.ctx.update(wb::Window::kTooltipDelay);
    };
    hover(over);
    REQUIRE(shownTip(f.win));
    CHECK(shownTip(f.win)->label() == "Breakpoint");
    // Removing the marker hides it.
    f.te.setGutterMarker("bp", 1, std::nullopt);
    f.ctx.update(0);
    CHECK_FALSE(shownTip(f.win));
}

TEST_CASE("pressing a gutter emits gutterPressed with the line") {
    Fixture f("a\nb\nc\nd");
    f.te.addGutter("bp", 16);
    f.ctx.update(0);
    std::vector<std::tuple<std::string, std::size_t, int>> got;
    f.te.onGutterPressed([&](std::string_view id, std::size_t line, const wb::PointerEvent& e) {
        got.emplace_back(std::string(id), line, e.button);
    });
    f.te.setSelection({{0, 1}, {0, 1}});
    f.ctx.update(0);
    // The cursor over the gutter is an arrow; over the text an I-beam.
    f.ptr(PointerAction::Move, {kLeft + 4, rowTop(2) + 4});
    CHECK(f.te.cursor() == wb::PlatformBackend::Cursor::Arrow);
    f.ptr(PointerAction::Move, {kLeft + 16 + 20, rowTop(2) + 4});
    CHECK(f.te.cursor() == wb::PlatformBackend::Cursor::IBeam);
    // A press in the marker column: the line, the caret left alone.
    f.click({kLeft + 4, rowTop(2) + 4});
    REQUIRE(got.size() == 1);
    CHECK(std::get<0>(got[0]) == "bp");
    CHECK(std::get<1>(got[0]) == 2);
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 1}, {0, 1}}});
    // A secondary press reaches the host too (it reads the button).
    f.ptr(PointerAction::Down, {kLeft + 4, rowTop(3) + 4}, 1, {}, PointerType::Mouse, 2);
    f.ptr(PointerAction::Up, {kLeft + 4, rowTop(3) + 4}, 0, {}, PointerType::Mouse, 2);
    REQUIRE(got.size() == 2);
    CHECK(std::get<1>(got[1]) == 3);
    CHECK(std::get<2>(got[1]) == 2);
    // It opens no context menu (the gutter's press is the host's).
    REQUIRE(f.te.contextMenu() != nullptr);
    CHECK_FALSE(f.te.contextMenu()->isOpen());
    // A touch tap: on lift, without moving the caret.
    f.ptr(PointerAction::Down, {kLeft + 4, rowTop(1) + 4}, 1, {}, PointerType::Touch);
    CHECK(got.size() == 2);
    f.ptr(PointerAction::Up, {kLeft + 4, rowTop(1) + 4}, 0, {}, PointerType::Touch);
    REQUIRE(got.size() == 3);
    CHECK(std::get<1>(got[2]) == 1);
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 1}, {0, 1}}});
    // Below the last row: nothing.
    f.click({kLeft + 4, rowTop(8)});
    CHECK(got.size() == 3);
    // The handler may remove the TextEdit.
    f.te.onGutterPressed([&](std::string_view, std::size_t, const wb::PointerEvent&) { f.te.remove(); });
    f.click({kLeft + 4, rowTop(0) + 4});
    CHECK(f.col.children().empty());
}

TEST_CASE("pressing a line number selects the line and Shift extends") {
    Fixture f("zero\none\ntwo\nthree\nfour");
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    const float x = kLeft + 10;
    std::vector<std::pair<std::string, std::size_t>> got;
    std::vector<TextSelection> seen;
    int selectionChanges = 0;
    f.te.onSelectionChanged([&] { ++selectionChanges; });
    f.te.onGutterPressed([&](std::string_view id, std::size_t line, const wb::PointerEvent&) {
        got.emplace_back(std::string(id), line);
        seen = f.te.selections();  // the line is selected before the signal
    });
    f.click({x, rowTop(1) + 4});
    REQUIRE(got.size() == 1);
    CHECK(got[0] == std::pair<std::string, std::size_t>{"line-numbers", 1});
    const std::vector<TextSelection> line1{{{1, 0}, {2, 0}}};
    CHECK(f.te.selections() == line1);
    CHECK(seen == line1);
    CHECK(selectionChanges == 1);
    CHECK(f.te.hasFocus());
    // Shift extends by lines from the anchor.
    f.click({x, rowTop(3) + 4}, {.shift = true});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 0}, {4, 0}}});
    f.click({x, rowTop(0) + 4}, {.shift = true});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 0}, {0, 0}}});
    // The last line has no line break.
    f.click({x, rowTop(4) + 4});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{4, 0}, {4, 4}}});
    // A drag extends by lines (also over the text).
    f.ptr(PointerAction::Down, {x, rowTop(1) + 4}, 1);
    f.ptr(PointerAction::Move, {kLeft + 60, rowTop(3) + 4});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 0}, {4, 0}}});
    f.ptr(PointerAction::Move, {x, rowTop(0) + 4});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{2, 0}, {0, 0}}});
    f.ptr(PointerAction::Up, {x, rowTop(0) + 4});
    CHECK(got.size() == 5);  // one signal per press
}

TEST_CASE("markers follow inserted lines and are dropped with removed ones") {
    Fixture f(numberedLines(10));
    f.te.addGutter("g", 16);
    for (std::size_t l : {2, 5, 8}) f.te.setGutterMarker("g", l, dot("mark", "at " + std::to_string(l)));
    // Lines inserted above two of them.
    f.te.document().replace({{3, 0}, {3, 0}}, "a\nb\n");
    CHECK(markedLines(f.te, "g", 12) == std::vector<std::size_t>{2, 7, 10});
    CHECK(f.te.gutterMarker("g", 7)->tooltip == "at 5");
    // Lines 7-9 removed (6 keeps its own place, as the change's first line): 7's goes, 10's moves.
    f.te.document().replace({{6, 0}, {9, 0}}, "");
    CHECK(markedLines(f.te, "g", 9) == std::vector<std::size_t>{2, 7});
    CHECK(f.te.gutterMarker("g", 7)->tooltip == "at 8");
    // A change keeping the line count visits only its own line's markers (P11).
    f.te.resetStats();
    f.te.document().replace({{2, 0}, {2, 0}}, "x");
    CHECK(f.te.stats().markersMapped <= 1);
    CHECK(markedLines(f.te, "g", 9) == std::vector<std::size_t>{2, 7});
    // Enter at a marked line's start: the marker moves down with the line's text.
    f.te.document().replace({{7, 0}, {7, 0}}, "\n");
    CHECK(markedLines(f.te, "g", 10) == std::vector<std::size_t>{2, 8});
    CHECK(f.te.gutterMarker("g", 8)->tooltip == "at 8");
    // Enter inside a marked line: the first line (holding the marked line's start) keeps it.
    f.te.document().replace({{8, 2}, {8, 2}}, "\n");
    CHECK(markedLines(f.te, "g", 11) == std::vector<std::size_t>{2, 8});
    f.te.document().replace({{9, 0}, {8, 2}}, "");  // joined back
    CHECK(markedLines(f.te, "g", 10) == std::vector<std::size_t>{2, 8});
    // A line inserted at the top: the ones after move.
    f.te.resetStats();
    f.te.document().replace({{0, 0}, {0, 0}}, "top\n");
    CHECK(markedLines(f.te, "g", 11) == std::vector<std::size_t>{3, 9});
    CHECK(f.te.stats().markersMapped == 2);
    // The document's reset drops every marker and keeps the gutter.
    f.te.setText("new\ntext");
    CHECK(markedLines(f.te, "g", 2).empty());
    f.te.setGutterMarker("g", 1, dot("mark"));
    CHECK(f.te.gutterMarker("g", 1));
    f.te.setDocument(std::make_shared<wb::TextDocument>("other\ndoc"));
    CHECK(f.te.gutterMarker("g", 1) == nullptr);
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(16));
}

TEST_CASE("joining two marked lines keeps the first line's marker") {
    Fixture f("first\nsecond\nthird");
    f.te.addGutter("g", 16);
    f.te.setGutterMarker("g", 0, dot("mark", "first"));
    f.te.setGutterMarker("g", 1, dot("note", "second"));
    f.te.setGutterMarker("g", 2, dot("note", "third"));
    f.te.focus();
    f.te.setSelection({{1, 0}, {1, 0}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Backspace, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.te.text() == "firstsecond\nthird");
    CHECK(markedLines(f.te, "g", 2) == std::vector<std::size_t>{0, 1});
    CHECK(f.te.gutterMarker("g", 0)->tooltip == "first");
    CHECK(f.te.gutterMarker("g", 1)->tooltip == "third");
    // A multi-line deletion from inside line 0 to inside line 1: line 0's stays, line 1's goes.
    f.te.document().replace({{0, 2}, {1, 2}}, "");
    CHECK(f.te.text() == "fiird");
    CHECK(markedLines(f.te, "g", 1) == std::vector<std::size_t>{0});
    CHECK(f.te.gutterMarker("g", 0)->tooltip == "first");
}

TEST_CASE("a marker past the last line is ignored") {
    Fixture f("a\nb\nc");
    f.te.addGutter("g", 16);
    f.te.setGutterMarker("g", 3, dot("mark"));
    f.te.setGutterMarker("g", 10'000'000, dot("mark"));
    f.te.setGutterMarker("g", static_cast<std::size_t>(-1), dot("mark"));
    CHECK(f.te.gutterMarker("g", 3) == nullptr);
    CHECK(f.te.gutterMarker("g", 10'000'000) == nullptr);
    f.ctx.update(0);
    CHECK_FALSE(solidBox(f.paint(), kOrange));
    // The last line takes one.
    f.te.setGutterMarker("g", 2, dot("mark"));
    CHECK(f.te.gutterMarker("g", 2));
    // Replacing a marker keeps one per line.
    f.te.setGutterMarker("g", 2, dot("note"));
    REQUIRE(f.te.gutterMarker("g", 2));
    CHECK(f.te.gutterMarker("g", 2)->cls == "note");
    CHECK(markedLines(f.te, "g", 3) == std::vector<std::size_t>{2});
    // A width that is not a finite positive number is 0.
    f.te.addGutter("bad", std::numeric_limits<float>::quiet_NaN());
    f.te.addGutter("neg", -5);
    f.ctx.update(0);
    CHECK(f.te.gutterWidth() == doctest::Approx(16));
}

TEST_CASE("an edit keeping the line count visits no later marker") {
    Fixture f(numberedLines(200));
    f.te.addGutter("g", 16);
    for (std::size_t l = 3; l < 200; ++l) f.te.setGutterMarker("g", l, dot("mark"));
    f.te.setGutterMarker("g", 1, dot("note"));
    // Typing on an unmarked line before them, and on a marked line among them.
    f.te.resetStats();
    f.te.document().replace({{2, 1}, {2, 1}}, "x");
    CHECK(f.te.stats().markersMapped == 0);
    f.te.document().replace({{1, 0}, {1, 2}}, "");
    CHECK(f.te.stats().markersMapped == 0);
    f.te.document().replace({{100, 3}, {100, 3}}, "yy");
    CHECK(f.te.stats().markersMapped == 0);
    CHECK(markedLines(f.te, "g", 200).size() == 198);
    // A line-count change visits the later ones (O(after)).
    f.te.document().replace({{150, 0}, {150, 0}}, "new\n");
    CHECK(f.te.stats().markersMapped == 50);
}

TEST_CASE("a throwing selectionChanged handler does not lose gutterPressed") {
    Fixture f("a\nb\nc");
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    std::vector<std::size_t> got;
    f.te.onSelectionChanged([] { throw std::runtime_error("handler"); });
    f.te.onGutterPressed([&](std::string_view, std::size_t line, const wb::PointerEvent&) { got.push_back(line); });
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {kLeft + 10, rowTop(1) + 4},
                                                  0, 0, 1, {}});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(got == std::vector<std::size_t>{1});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 0}, {2, 0}}});
}

TEST_CASE("a throwing selectionChanged hook emits gutterPressed before the exception, never later") {
    struct Throws : wb::TextEditPlugin {
        void selectionChanged(wb::TextEdit&) override { throw std::runtime_error("hook"); }
    };
    Fixture f("a\nb\nc");
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    auto plug = std::make_shared<Throws>();
    f.te.addPlugin(plug);
    std::vector<std::pair<std::size_t, wb::PointerAction>> got;
    f.te.onGutterPressed([&](std::string_view, std::size_t line, const wb::PointerEvent& e) {
        got.emplace_back(line, e.action);
    });
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {kLeft + 10, rowTop(1) + 4},
                                                  0, 0, 1, {}});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    REQUIRE(got.size() == 1);
    CHECK(got[0].first == 1);
    CHECK(got[0].second == PointerAction::Down);
    // The following events carry no stale press.
    f.te.removePlugin(*plug);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {kLeft + 10, rowTop(1) + 4}, 0,
                                                  0, 1, {}});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Right, true, false, {}});
    f.ctx.update(0);
    CHECK(got.size() == 1);
}

TEST_CASE("the gutter paints when the text box has no width") {
    // 40 wide: the padding (16) and the line numbers (28.8) leave the text box nothing.
    Fixture f("a\nb\nc", {40, 200});
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    REQUIRE(f.te.gutterWidth() > 0);
    CHECK(numberQuads(f.paint()).size() == 3);
}

TEST_CASE("Enter then Backspace at a marked line's start keeps its marker") {
    Fixture f(numberedLines(10));
    f.te.addGutter("g", 16);
    f.te.setGutterMarker("g", 7, dot("mark", "bp"));
    f.te.focus();
    f.te.setSelection({{7, 0}, {7, 0}});
    f.ctx.update(0);
    auto key = [&](wb::Key k) {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{k, true, false, {}});
        f.ctx.update(0);
    };
    key(wb::Key::Enter);
    CHECK(markedLines(f.te, "g", 11) == std::vector<std::size_t>{8});
    key(wb::Key::Backspace);
    REQUIRE(f.te.text() == numberedLines(10));
    CHECK(markedLines(f.te, "g", 10) == std::vector<std::size_t>{7});
    CHECK(f.te.gutterMarker("g", 7)->tooltip == "bp");
    // A join whose first line has no marker keeps the second line's (moved up).
    f.te.document().replace({{6, 6}, {7, 0}}, "");
    CHECK(markedLines(f.te, "g", 9) == std::vector<std::size_t>{6});
    CHECK(f.te.gutterMarker("g", 6)->tooltip == "bp");
    // Both marked: the first line's stays, the second's goes.
    f.te.setGutterMarker("g", 5, dot("note", "first"));
    f.te.document().replace({{5, 6}, {6, 0}}, "");
    CHECK(markedLines(f.te, "g", 8) == std::vector<std::size_t>{5});
    CHECK(f.te.gutterMarker("g", 5)->tooltip == "first");
}
