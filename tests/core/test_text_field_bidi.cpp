// TextField with right-to-left and mixed text: the caret on screen, selection boxes, the pointer,
// scrolling, input methods and touch.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bidi_support.hpp"
#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: a character is 8.4 wide and a line 16.8 high. The field is at
// the window's top-left with its content box at {8, 6, 160, 16.8}: 19 characters fit. In these
// tests a capital letter stands for a Hebrew one, and offsets are in bytes: two for each of those.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using wb::TextDirection;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;
using wb::test::bidiText;

constexpr float kCell = 8.4f;
constexpr float kContentX = 8;
constexpr float kContentW = 160;
constexpr wb::Color kSel{10, 200, 30, 255};

wb::Modifiers ctrl() { return {.ctrl = true}; }
wb::Modifiers shift() { return {.shift = true}; }

struct BidiFix {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& tf = col.add<wb::TextField>();

    explicit BidiFix(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
        th->rule({"TextField", "", {}, "selection"}, {.background = kSel});
        ctx.setTheme(th);
        tf.layout().crossAlign = wb::Align::Start;
        tf.setText(bidiText(text));
        ctx.update(0);
        tf.focus();
        ctx.update(0);
        tf.setSelection(tf.text().size(), tf.text().size());
    }
    float midY() const { return tf.bounds().center().y; }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string_view s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{bidiText(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, float x, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, {x, midY()}, 0, t == PointerType::Touch ? 1u : 0u});
        ctx.update(0);
    }
    // A single click, `cells` characters from the text's left edge.
    void click(float cells) {
        ctx.update(1);
        ptr(PointerAction::Down, at(cells));
        ptr(PointerAction::Up, at(cells));
    }
    static float at(float cells) { return kContentX + kCell * cells; }
    // The caret's x in the content box.
    float caretX() const {
        const auto area = tf.textInputArea();
        REQUIRE(area);
        return area->cursorX;
    }
    // The same in characters.
    int caretCell() const { return static_cast<int>(std::lround(caretX() / kCell)); }
};

// The solid rects of colour `col`, from the two triangles Painter::fillRect makes, in characters from
// the content box's left edge.
std::vector<std::pair<int, int>> cellsOf(const wb::DrawList& dl, wb::Color col, float thinnest = 2) {
    std::vector<std::pair<int, int>> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x - a.pos.x > thinnest) || !(c.pos.y > b.pos.y))
                continue;
            out.emplace_back(static_cast<int>(std::lround((a.pos.x - kContentX) / kCell)),
                             static_cast<int>(std::lround((b.pos.x - kContentX) / kCell)));
        }
    }
    return out;
}
using Cells = std::vector<std::pair<int, int>>;
Cells selected(BidiFix& f) { return cellsOf(f.ctx.paintWindow(f.win), kSel); }

// The left edges of the glyph quads, in characters from the content box's left edge.
std::vector<int> glyphCells(BidiFix& f) {
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    std::vector<int> out;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Textured) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
            float x = dl.vertices[dl.indices[i]].pos.x;
            for (std::uint32_t k = 1; k < 6; ++k) x = std::min(x, dl.vertices[dl.indices[i + k]].pos.x);
            out.push_back(static_cast<int>(std::lround((x - kContentX) / kCell)));
        }
    }
    std::ranges::sort(out);
    return out;
}

SelectionHandle* openHandle(wb::Window& win, bool caretEnd) {
    for (const auto& c : win.overlay().children())
        if (auto* h = dynamic_cast<SelectionHandle*>(c.get()); h && h->isOpen() && h->caretEnd() == caretEnd) return h;
    return nullptr;
}
EditBar* openBar(wb::Window& win) {
    for (const auto& c : win.overlay().children())
        if (auto* b = dynamic_cast<EditBar*>(c.get()); b && b->isOpen()) return b;
    return nullptr;
}

}  // namespace

TEST_CASE("TextField bidi: arrows go the way they point") {
    // Text and how many characters it shows.
    const std::array<std::pair<std::string_view, int>, 8> texts{{{"ABC", 3},
                                                                {"ab CD ef", 8},
                                                                {"AB cd EF", 8},
                                                                {"AB 123 CD", 9},
                                                                {"a (BC) d", 8},
                                                                {"AB (c1) [D]", 11},
                                                                {"AB \xF0\x9F\x98\x80 cd", 7},
                                                                {"12 AB 34", 8}}};
    for (const auto& [text, n] : texts) {
        CAPTURE(text);
        BidiFix f(text);
        f.key(Key::Home);
        for (int i = 0; i < n + 2; ++i) f.key(Key::Left);
        CHECK(f.caretCell() == 0);
        for (int i = 1; i <= n; ++i) {
            f.key(Key::Right);
            CHECK(f.caretCell() == i);
        }
        f.key(Key::Right);  // the field's edge
        CHECK(f.caretCell() == n);
        for (int i = n - 1; i >= 0; --i) {
            f.key(Key::Left);
            CHECK(f.caretCell() == i);
        }
    }
}

TEST_CASE("TextField bidi: Shift extends by the same steps and a plain arrow leaves by the arrow's side") {
    BidiFix f("ab CD ef");  // shown as "ab DC ef": bytes a0 b1 _2 C3 D5 _7 e8 f9
    f.tf.setSelection(1, 1);
    for (const int cell : {2, 3, 4, 5, 6}) {
        f.key(Key::Right, shift());
        CHECK(f.caretCell() == cell);
        CHECK(f.tf.anchor() == 1);
    }
    CHECK(f.tf.caret() == 8);
    f.tf.setSelection(1, 5);  // "b C": b and the blank at 1 to 3, C at 4 to 5
    CHECK(selected(f) == Cells{{1, 3}, {4, 5}});
    SUBCASE("Right") {
        f.key(Key::Right);
        CHECK(f.caretCell() == 5);
    }
    SUBCASE("Left") {
        f.key(Key::Left);
        CHECK(f.caretCell() == 1);
    }
    CHECK(f.tf.selectedText().empty());
}

TEST_CASE("TextField bidi: an arrow leaves a right-to-left selection by its side") {
    BidiFix f("ABCD");
    f.tf.setSelection(2, 6);
    f.key(Key::Right);
    CHECK(f.tf.caret() == 2);
    CHECK(f.caretCell() == 3);
    f.tf.setSelection(2, 6);
    f.key(Key::Left);
    CHECK(f.tf.caret() == 6);
    CHECK(f.caretCell() == 1);
}

TEST_CASE("TextField bidi: a word selected by any way has its caret at the word's own edge") {
    BidiFix f("abc DEF ghi");  // "abc FED ghi": the word at 4 to 7, its end at 4
    SUBCASE("setSelection") { f.tf.setSelection(4, 10); }
    SUBCASE("a double click") {
        f.click(5.5f);
        f.ptr(PointerAction::Down, BidiFix::at(5.5f));
        f.ptr(PointerAction::Up, BidiFix::at(5.5f));
    }
    REQUIRE(f.tf.anchor() == 4);
    REQUIRE(f.tf.caret() == 10);
    CHECK(f.caretCell() == 4);
    f.key(Key::Left, shift());
    CHECK(f.tf.caret() == 3);
    f.tf.setSelection(10, 4);  // the other end is the word's right edge
    CHECK(f.caretCell() == 7);
}

TEST_CASE("TextField bidi: word keys go to the next word on their side") {
    BidiFix f("AB CD  EF");  // shown as "FE  DC BA"
    f.key(Key::Home);
    CHECK(f.caretCell() == 9);
    f.key(Key::Left, ctrl());
    CHECK(f.caretCell() == 7);
    CHECK(f.tf.caret() == 4);
    f.key(Key::Left, ctrl());
    CHECK(f.caretCell() == 4);
    f.key(Key::Right, ctrl());
    CHECK(f.caretCell() == 6);
    CHECK(f.tf.caret() == 5);  // the word's start
    wb::Modifiers both = ctrl();
    both.shift = true;
    f.key(Key::Left, both);
    CHECK(f.tf.selectedText() == bidiText("CD"));
    // Deleting by words stays in the text's order.
    f.key(Key::End);
    f.key(Key::Backspace, ctrl());
    CHECK(f.tf.text() == bidiText("AB CD  "));
}

TEST_CASE("TextField bidi: Home, End, Backspace, Delete, undo and offsets keep the text's order") {
    BidiFix f("ab CD");  // shown as "ab DC"
    f.key(Key::End);
    CHECK(f.tf.caret() == 7);
    CHECK(f.caretCell() == 3);  // after D, at its left
    f.key(Key::Backspace);
    CHECK(f.tf.text() == bidiText("ab C"));
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == bidiText("ab CD"));
    CHECK(f.caretCell() == 3);
    f.key(Key::Home);
    CHECK(f.tf.caret() == 0);
    CHECK(f.caretCell() == 0);
    f.key(Key::Delete);
    CHECK(f.tf.text() == bidiText("b CD"));
    f.tf.setSelection(2, 4);
    CHECK(f.tf.anchor() == 2);
    CHECK(f.tf.caret() == 4);
    CHECK(f.tf.selectedText() == bidiText("C"));
    struct Described : wb::TextField {
        using TextField::describeAccessibility;
    };
    auto& d = f.col.add<Described>();
    d.setText(bidiText("b CD"));
    d.setSelection(2, 4);
    wb::AccessInfo info;
    d.describeAccessibility(info);
    CHECK(info.selectionStart == 2);
    CHECK(info.selectionEnd == 4);
}

TEST_CASE("TextField bidi: after a removal the caret stands where the text was") {
    const auto undo = [](BidiFix& f, std::string_view text, int cell) {
        f.key(Key::Z, ctrl());
        CHECK(f.tf.text() == bidiText(text));
        CHECK(f.caretCell() == cell);
        f.key(Key::Z, {.shift = true, .ctrl = true});
    };
    SUBCASE("Delete of the last letter before a word that reads the other way") {
        BidiFix f("abcDEFGH");
        f.tf.setTextDirection(TextDirection::LeftToRight);
        f.key(Key::Home);
        for (int i = 0; i < 3; ++i) f.key(Key::Right);
        f.key(Key::Left);
        CHECK(f.caretCell() == 2);
        f.key(Key::Delete);
        CHECK(f.caretCell() == 2);
        undo(f, "abcDEFGH", 2);
        CHECK(f.tf.text() == bidiText("abDEFGH"));
        f.tf.setText(bidiText("abcDEFGH"));
        f.click(2);
        f.key(Key::Delete);
        f.type("y");
        CHECK(f.tf.text() == bidiText("abyDEFGH"));
        CHECK(f.caretCell() == 3);
    }
    SUBCASE("Backspace of a blank after a word that reads the other way") {
        BidiFix f("ABCDE fg");
        f.tf.setTextDirection(TextDirection::LeftToRight);
        f.click(6);
        CHECK(f.caretCell() == 6);
        f.key(Key::Backspace);
        CHECK(f.tf.text() == bidiText("ABCDEfg"));
        CHECK(f.caretCell() == 5);
        undo(f, "ABCDE fg", 6);
        f.click(5.2f);
        f.type("y");
        CHECK(f.tf.text() == bidiText("ABCDEyfg"));
    }
    SUBCASE("a letter before a digit that then belongs to the word before it") {
        BidiFix f("Aa1");  // shown as "Aa1", without the a as "1A"
        f.tf.setTextDirection(TextDirection::LeftToRight);
        f.click(2);
        f.key(Key::Backspace);
        CHECK(f.tf.text() == bidiText("A1"));
        CHECK(f.caretCell() == 1);
        undo(f, "Aa1", 2);
        f.type("y");
        CHECK(f.tf.text() == bidiText("Ay1"));
        CHECK(f.caretCell() == 2);
    }
    SUBCASE("the same with more after the digits") {
        BidiFix f("ABa12 b");  // shown as "BAa12 b", without the a as "12BA b"
        f.tf.setTextDirection(TextDirection::LeftToRight);
        f.click(3);
        f.key(Key::Backspace);
        CHECK(f.tf.text() == bidiText("AB12 b"));
        CHECK(f.caretCell() == 2);
    }
    SUBCASE("a letter selected with Shift, by Backspace, Delete and Cut") {
        for (const int how : {0, 1, 2, 3}) {
            CAPTURE(how);
            BidiFix f("abxDEFGH");
            f.tf.setTextDirection(TextDirection::LeftToRight);
            f.click(2.8f);
            CHECK(f.caretCell() == 3);
            if (how < 3) f.key(Key::Left, shift());
            if (how == 2) f.key(Key::X, ctrl());
            else f.key(how == 1 ? Key::Delete : Key::Backspace);  // 3: without a selection
            CHECK(f.tf.text() == bidiText("abDEFGH"));
            CHECK(f.caretCell() == 2);
            undo(f, "abxDEFGH", how < 3 ? 2 : 3);
        }
    }
    SUBCASE("a selection at the end of a word that reads the other way") {
        BidiFix f("ab CDEX fg");
        f.tf.setSelection(9, 11);
        REQUIRE(f.tf.selectedText() == bidiText("X"));
        f.key(Key::Backspace);
        CHECK(f.tf.text() == bidiText("ab CDE fg"));
        CHECK(f.caretCell() == 3);
        f.type("Y");
        CHECK(f.tf.text() == bidiText("ab CDEY fg"));
        CHECK(f.caretCell() == 3);
    }
}

TEST_CASE("TextField bidi: typing after a removal shows where the caret stood") {
    std::mt19937 rng(26);
    constexpr std::string_view kLetters = "abcdABCD12  ";
    int turned = 0, digits = 0;
    for (int round = 0; round < 2500; ++round) {
        std::string s;
        for (std::size_t i = 3 + rng() % 9; i > 0; --i) s += kLetters[rng() % kLetters.size()];
        CAPTURE(s);
        BidiFix f(s);
        const TextDirection d = rng() % 2 == 0 ? TextDirection::LeftToRight : TextDirection::RightToLeft;
        f.tf.setTextDirection(d);
        const auto stopsNow = [&] {
            wb::MonoTestFont font;
            wb::TextOptions o;
            o.direction = d;
            return font.caretStopsFor(f.tf.text(), {"F"}, 14, 1, o);
        };
        f.click(static_cast<float>(rng() % 50) / 4);
        if (rng() % 2 == 0)
            for (std::size_t n = 1 + rng() % 3; n > 0; --n) f.key(rng() % 4 == 0 ? Key::Right : Key::Left, shift());
        const std::string before = f.tf.text();
        const std::string chosen(f.tf.selectedText());
        const std::size_t at = f.tf.caret();
        const bool back = rng() % 2 == 0;
        f.key(back ? Key::Backspace : Key::Delete);
        const std::string after = f.tf.text();
        if (after == before) continue;
        std::string gone = chosen;
        if (gone.empty()) gone = before.substr(back ? f.tf.caret() : at, before.size() - after.size());
        const bool latin = gone.find_first_of("abcd") != std::string::npos;
        const bool hebrew = gone.find('\xD7') != std::string::npos;
        const bool digit = gone.size() == 1 && gone.find_first_of("12") != std::string::npos;
        if (latin == hebrew && !digit) continue;  // blanks alone, or both
        const std::vector<wb::CaretStop> row = stopsNow();
        const std::size_t byte = f.tf.caret();
        const auto stop = std::ranges::find(row, byte, &wb::CaretStop::byte);
        REQUIRE(stop != row.end());
        const float caret = f.caretX();
        f.type(digit ? std::string_view(gone) : latin ? "y" : "Y");
        const std::vector<wb::CaretStop> typed = stopsNow();
        const auto t = std::ranges::find(typed, byte, &wb::CaretStop::byte);
        REQUIRE(t + 1 < typed.end());
        const float left = std::min(t->x, (t + 1)->before);
        // Beside a blank its own place can move with the letter typed: then neither side is right.
        const auto here = [&](float x) { return std::fabs(x - left) < 0.01f; };
        if (here(stop->x) || here(stop->before)) CHECK(here(caret));
        if (std::fabs(stop->x - stop->before) > 1) ++(digit ? digits : turned);
    }
    CHECK(turned > 200);
    CHECK(digits > 20);
}

TEST_CASE("TextField bidi: Backspace leaves the caret with the text it deletes from") {
    BidiFix f("ab ");
    f.tf.setTextDirection(TextDirection::LeftToRight);
    f.type("CDE");
    f.type(" f");  // shown as "ab EDC f"
    f.tf.setSelection(9, 9);
    f.click(3.2f);  // E's left edge
    CHECK(f.tf.caret() == 9);
    f.key(Key::Backspace);  // "ab DC f"
    CHECK(f.tf.text() == bidiText("ab CD f"));
    CHECK(f.caretCell() == 3);
    f.type("E");
    CHECK(f.tf.text() == bidiText("ab CDE f"));
    CHECK(f.caretCell() == 3);
}

TEST_CASE("TextField bidi: a selection is as many boxes as it needs") {
    BidiFix f("ab CDE 12 fg");  // shown as "ab 12 EDC fg"; bytes a0 b1 _2 C3 D5 E7 _9 1:10 2:11 _12 f13
    REQUIRE(f.tf.text().size() == 15);
    f.tf.setSelection(1, 5);  // b, blank, C
    CHECK(selected(f) == Cells{{1, 3}, {8, 9}});
    f.tf.setSelection(5, 1);
    CHECK(selected(f) == Cells{{1, 3}, {8, 9}});
    f.tf.setSelection(3, 11);  // C D E blank 1
    CHECK(selected(f) == Cells{{3, 4}, {5, 9}});
    f.tf.selectAll();
    CHECK(selected(f) == Cells{{0, 12}});
}

TEST_CASE("TextField bidi: a selection's effects go around all its boxes") {
    BidiFix f("ab CDE 12 fg");
    f.tf.setSkin("selection", {}, wb::PartSkin{.effects = wb::Effects{.backdrop = wb::BackdropBlur{}}});
    f.ctx.update(0);
    f.tf.setSelection(1, 5);
    CHECK(selected(f) == Cells{{1, 3}, {8, 9}});
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    REQUIRE(dl.layers.size() == 1);
    const wb::Rect around = dl.layers[0].fx.backdropRect;
    CHECK(around.x == doctest::Approx(kContentX + kCell));
    CHECK(around.w == doctest::Approx(8 * kCell));
}

TEST_CASE("TextField bidi: random selections cover their characters") {
    std::mt19937 rng(7);
    constexpr std::string_view kLetters = "abABCD12 ()";
    for (int round = 0; round < 150; ++round) {
        std::string s;
        for (int i = 0; i < 12; ++i) s += kLetters[rng() % kLetters.size()];
        CAPTURE(s);
        BidiFix f(s);
        const std::string& text = f.tf.text();
        const std::vector<wb::CaretStop> stops = wb::MonoTestFont{}.caretStops(text, "F", 14, 1);
        const std::size_t a = rng() % stops.size(), b = rng() % stops.size();
        f.tf.setSelection(stops[a].byte, stops[b].byte);
        std::array<int, 12> covered{};
        for (const auto& [lo, hi] : selected(f))
            for (int c = lo; c < hi; ++c) ++covered.at(static_cast<std::size_t>(c));
        for (std::size_t i = 0; i < 12; ++i) {
            const float left = std::min(stops[i].x, stops[i + 1].before);
            CHECK(covered.at(static_cast<std::size_t>(std::lround(left / kCell))) ==
                  (i >= std::min(a, b) && i < std::max(a, b) ? 1 : 0));
        }
    }
}

TEST_CASE("TextField bidi: a click on either half of a character goes to that side") {
    BidiFix f("ab (CD) 12 EF gh");
    for (int i = 0; i < 16; ++i) {
        CAPTURE(i);
        const float left = static_cast<float>(i);
        f.click(left + 0.2f);
        CHECK(f.caretCell() == i);
        f.click(left + 0.8f);
        CHECK(f.caretCell() == i + 1);
    }
}

TEST_CASE("TextField bidi: dragging, double click and a press on the selection use the places shown") {
    BidiFix f("ab CDE fg");  // shown as "ab EDC fg"; C3 D5 E7 _9 f10
    f.ctx.update(1);
    f.ptr(PointerAction::Down, f.at(0.1f));
    f.ptr(PointerAction::Move, f.at(4.1f));  // between E and D
    CHECK(f.tf.selectedText() == bidiText("ab CD"));
    CHECK(selected(f) == Cells{{0, 3}, {4, 6}});
    f.ptr(PointerAction::Up, f.at(4.1f));
    // On E, which is not selected: a caret, not a drag of the text.
    f.ctx.update(1);
    f.ptr(PointerAction::Down, f.at(3.3f));
    CHECK(f.tf.selectedText().empty());
    CHECK(f.caretCell() == 3);
    f.ptr(PointerAction::Up, f.at(3.3f));
    // A double click takes the word under the pointer, at its edges too.
    for (const float x : {3.2f, 4.5f, 5.8f}) {
        CAPTURE(x);
        f.click(x);
        f.ptr(PointerAction::Down, f.at(x));
        f.ptr(PointerAction::Up, f.at(x));
        CHECK(f.tf.selectedText() == bidiText("CDE"));
    }
}

TEST_CASE("TextField bidi: the drop caret stands where the pointer is") {
    BidiFix f("ab CDE fg");
    wb::TextField& src = f.col.add<wb::TextField>("X");
    src.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    src.setSelection(0, 1);
    src.focus();
    f.ctx.update(1);
    src.setSelection(0, 1);
    const wb::Vec2 from{kContentX + 3, src.bounds().center().y};
    const auto send = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0});
        f.ctx.update(0);
    };
    send(PointerAction::Down, from);
    send(PointerAction::Move, {from.x + 20, from.y});
    send(PointerAction::Move, {f.at(3.2f), f.midY()});  // E's left half
    CHECK(f.tf.dropCaret() == std::optional<std::size_t>{9});
    const auto thin = [&] {  // the drop caret's cell: the field has no focus, so no other caret
        std::vector<int> out;
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        const std::uint32_t packed = f.tf.style().foreground.packABGR();
        for (const auto& cmd : dl.commands) {
            if (cmd.effect != wb::Effect::Solid) continue;
            for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 6) {
                const auto& a = dl.vertices[dl.indices[i]];
                const auto& c = dl.vertices[dl.indices[i + 2]];
                if (a.color == packed && a.pos.y < src.bounds().y && std::fabs(c.pos.x - a.pos.x) <= 1.01f)
                    out.push_back(static_cast<int>(std::lround((a.pos.x - kContentX) / kCell)));
            }
        }
        return out;
    };
    CHECK(thin() == std::vector<int>{3});
    send(PointerAction::Move, {f.at(5.8f), f.midY()});  // C's right half
    CHECK(f.tf.dropCaret() == std::optional<std::size_t>{3});
    CHECK(thin() == std::vector<int>{6});
    send(PointerAction::Move, {f.at(3.2f), f.midY()});
    send(PointerAction::Up, {f.at(3.2f), f.midY()});
    CHECK(f.tf.text() == bidiText("ab CDE") + "X" + " fg");
}

TEST_CASE("TextField bidi: typing at a direction change goes where the caret shows") {
    SUBCASE("after a move") {
        BidiFix f("ab CD ef");  // shown as "ab DC ef"
        f.tf.setSelection(1, 1);
        for (int i = 0; i < 4; ++i) f.key(Key::Right);  // over b, the blank, D and C: C's right edge
        CHECK(f.caretCell() == 5);
        f.type("X");  // Hebrew: right of C
        CHECK(f.tf.text() == bidiText("ab XCD ef"));
        CHECK(f.caretCell() == 5);  // after X, which reads on to the left
        f.type("Y");
        CHECK(f.tf.text() == bidiText("ab XYCD ef"));
        CHECK(f.caretCell() == 5);
    }
    SUBCASE("after a click") {
        BidiFix f("abCDef");  // shown as "abDCef"
        f.click(1.8f);          // b's right half
        CHECK(f.caretCell() == 2);
        f.type("x");
        CHECK(f.tf.text() == bidiText("abxCDef"));
        CHECK(f.caretCell() == 3);
        f.tf.setText(bidiText("abCDef"));
        f.click(2.2f);  // D's left half
        CHECK(f.caretCell() == 2);
        f.type("X");
        CHECK(f.tf.text() == bidiText("abCDXef"));
        CHECK(f.caretCell() == 2);
        // Undo and redo bring the caret back to its side.
        f.key(Key::Z, ctrl());
        CHECK(f.caretCell() == 2);
        wb::Modifiers m = ctrl();
        m.shift = true;
        f.key(Key::Z, m);
        CHECK(f.tf.text() == bidiText("abCDXef"));
        CHECK(f.caretCell() == 2);
    }
    SUBCASE("a paste") {
        BidiFix f("ab cd");
        f.tf.setSelection(2, 2);
        f.platform.clipboard = bidiText("XY");
        f.key(Key::V, ctrl());
        CHECK(f.tf.text() == bidiText("abXY cd"));
        CHECK(f.caretCell() == 2);
    }
}

TEST_CASE("TextField bidi: input-method text at a direction change is laid out in its line") {
    BidiFix f("ab CD");  // shown as "ab DC"
    f.tf.setSelection(3, 3);
    const auto compose = [&](std::string_view s, int cursor) {
        f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{bidiText(s), cursor, 0});
        f.ctx.update(0);
    };
    const auto lines = [&] { return cellsOf(f.ctx.paintWindow(f.win), f.tf.style().foreground); };
    compose("XY", -1);  // "ab XYCD": shown as "ab DCYX"
    CHECK(lines() == Cells{{5, 7}});
    CHECK(f.caretCell() == 5);
    compose("XY", 0);
    CHECK(f.caretCell() == 7);
    compose("xY", -1);  // "ab xYCD": shown as "ab xDCY"
    CHECK(lines() == Cells{{3, 4}, {6, 7}});
    CHECK(f.caretCell() == 6);
    compose("xY", 1);  // beside the x, which it follows
    CHECK(f.caretCell() == 4);
    f.type("X");
    CHECK(f.tf.text() == bidiText("ab XCD"));
}

TEST_CASE("TextField bidi: a right-to-left field scrolls to its caret") {
    BidiFix f;
    const auto inside = [&] {
        const float x = f.caretX();
        CHECK(x >= -0.01f);
        CHECK(x <= kContentW - 1 + 0.01f);
    };
    for (int i = 0; i < 30; ++i) {
        f.type("A");
        inside();
        CHECK(f.caretX() == doctest::Approx(0));  // the end of the text is its left edge
        if (i % 7 == 6) {
            f.type(" ");
            inside();
            CHECK(f.caretX() == doctest::Approx(0));
        }
    }
    f.key(Key::Home);  // the right edge, 34 characters on
    CHECK(f.caretX() == doctest::Approx(kContentW - 1));
    const float before = f.caretX();
    f.tf.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.caretX() == before);  // nothing moved
    for (int i = 0; i < 40; ++i) {
        f.key(Key::Left);
        inside();
    }
    CHECK(f.tf.caret() == f.tf.text().size());
    for (int i = 0; i < 40; ++i) {
        f.key(Key::Right);
        inside();
    }
    CHECK(f.tf.caret() == 0);
    // Mixed text, whose width is not its last stop's x.
    f.tf.setText(bidiText("abcdefghijklm ABCDEFGHIJKLMNOP"));
    for (int i = 0; i < 40; ++i) {
        f.key(Key::Right);
        inside();
    }
    CHECK(f.caretX() == doctest::Approx(kContentW - 1));
    f.type("Q");
    inside();
}

TEST_CASE("TextField bidi: the glyphs stand under the caret's places, blanks at the end or not") {
    BidiFix f("AB");
    CHECK(glyphCells(f) == std::vector<int>{0, 1});
    f.type(" ");
    CHECK(f.caretCell() == 0);
    CHECK(glyphCells(f) == std::vector<int>{1, 2});  // the blank has its room at the left
    f.type(" ");
    CHECK(glyphCells(f) == std::vector<int>{2, 3});
    f.type("C");
    CHECK(glyphCells(f) == std::vector<int>{0, 3, 4});
    // The test font has no letter spacing: the style's must not move its glyphs.
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    th->rule({"TextField"}, {.letterSpacing = 6.f});
    f.ctx.setTheme(th);
    f.tf.setText(bidiText("AB "));
    f.ctx.update(0);
    CHECK(glyphCells(f) == std::vector<int>{1, 2});
}

TEST_CASE("TextField bidi: a placeholder has its own direction") {
    BidiFix f;
    f.tf.setPlaceholder(bidiText("AB C."));
    for (const TextDirection d : {TextDirection::Auto, TextDirection::LeftToRight, TextDirection::RightToLeft}) {
        CAPTURE(static_cast<int>(d));
        f.tf.setTextDirection(d);
        f.tf.setText("");
        f.ctx.update(0);
        CHECK(glyphCells(f) == std::vector<int>{0, 1, 3, 4});  // ".C BA"
    }
    f.tf.setTextDirection(TextDirection::LeftToRight);
    f.tf.setText(bidiText("AB C."));
    f.ctx.update(0);
    CHECK(glyphCells(f) == std::vector<int>{0, 2, 3, 4});  // "C BA."
}

TEST_CASE("TextField bidi: the direction can be set") {
    BidiFix f("ab CD");
    CHECK(f.tf.textDirection() == TextDirection::Auto);
    CHECK(f.caretCell() == 3);
    f.tf.setTextDirection(TextDirection::RightToLeft);  // shown as "DC ab"
    CHECK(f.tf.textDirection() == TextDirection::RightToLeft);
    CHECK(f.caretCell() == 0);
    f.key(Key::Home);
    CHECK(f.caretCell() == 3);
    f.tf.setTextDirection(TextDirection::LeftToRight);
    CHECK(f.caretCell() == 0);
}

TEST_CASE("TextField bidi: numbers and passwords stay left to right") {
    wb::NumberField nf;
    CHECK(nf.textDirection() == TextDirection::LeftToRight);
    wb::ComboBox cb;
    CHECK(cb.textDirection() == TextDirection::Auto);
    BidiFix f("AB cD");
    f.tf.setPassword(true);
    f.ctx.update(0);
    for (const TextDirection d : {TextDirection::Auto, TextDirection::RightToLeft}) {
        f.tf.setTextDirection(d);
        f.key(Key::Home);
        CHECK(f.caretCell() == 0);
        for (int i = 1; i <= 5; ++i) {
            f.key(Key::Right);
            CHECK(f.caretCell() == i);
        }
        f.key(Key::Left);
        CHECK(f.caretCell() == 4);
        CHECK(f.tf.caret() == 6);
        f.click(1.8f);
        CHECK(f.tf.caret() == 4);
        f.tf.setSelection(0, 4);
        CHECK(selected(f) == Cells{{0, 2}});
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::End, true, false, {}});
        f.ctx.update(0);
        CHECK(f.caretCell() == 5);
    }
    f.tf.setPassword(false);  // the direction set meanwhile applies
    f.key(Key::Home);
    CHECK(f.caretCell() == 5);
}

TEST_CASE("TextField bidi: touch handles stand at the selection's start and end") {
    BidiFix f("ab CDE fg");  // shown as "ab EDC fg"; C3 D5 E7 _9
    const auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        f.ctx.update(0);
    };
    f.ctx.update(1);
    const float y = f.tf.bounds().y + 9;
    touch(PointerAction::Down, {f.at(4.5f), y});
    f.ctx.update(0.6);
    touch(PointerAction::Up, {f.at(4.5f), y});
    REQUIRE(f.tf.selectedText() == bidiText("CDE"));
    const auto knobCell = [&](bool caretEnd) {
        SelectionHandle* h = openHandle(f.win, caretEnd);
        REQUIRE(h);
        return (h->knobRect().center().x - kContentX) / kCell;
    };
    // The start is C's right edge, the end E's left one; the drawn knobs hang outwards.
    CHECK(knobCell(false) > 5.9f);
    CHECK(knobCell(true) < 3.1f);
    EditBar* bar = openBar(f.win);
    REQUIRE(bar);
    // Dragging the end past the start stops one character from it, and the same the other way.
    const auto drag = [&](bool caretEnd, float cells) {
        SelectionHandle* h = openHandle(f.win, caretEnd);
        REQUIRE(h);
        const wb::Vec2 from = h->knobRect().center();
        const float edge = caretEnd ? 3.f : 6.f;
        touch(PointerAction::Down, from);
        touch(PointerAction::Move, {from.x + (cells - edge) * kCell, from.y});
        touch(PointerAction::Up, {from.x + (cells - edge) * kCell, from.y});
    };
    SUBCASE("the end past the start") {
        drag(true, 5.9f);
        CHECK(f.tf.selectedText() == bidiText("C"));
        CHECK(selected(f) == Cells{{5, 6}});
    }
    SUBCASE("the start past the end") {
        drag(false, 3.1f);
        CHECK(f.tf.selectedText() == bidiText("E"));
        CHECK(selected(f) == Cells{{3, 4}});
    }
    SUBCASE("the end inside") {
        drag(true, 4.1f);
        CHECK(f.tf.selectedText() == bidiText("CD"));
        CHECK(knobCell(true) < 4.1f);
    }
}

TEST_CASE("TextField bidi: the edit bar stands over all of the selection's boxes") {
    BidiFix f("abcdefgh IJ klmnop");  // "abcdefgh JI klmnop": I9 J11 _13 k14
    f.tf.layout().margin = {150, 80, 0, 0};  // room for the bar on every side
    f.ctx.update(1);
    const auto touch = [&](PointerAction a, wb::Vec2 p) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        f.ctx.update(0);
    };
    const float y = f.tf.bounds().y + 9;
    touch(PointerAction::Down, {150 + f.at(3), y});
    f.ctx.update(0.6);
    REQUIRE(f.tf.selectedText() == "abcdefgh");
    // On to the middle of the Hebrew word: all of it is taken, and its end is at its left.
    touch(PointerAction::Move, {150 + f.at(9.8f), y});
    touch(PointerAction::Up, {150 + f.at(9.8f), y});
    REQUIRE(f.tf.selectedText() == bidiText("abcdefgh IJ"));
    EditBar* bar = openBar(f.win);
    REQUIRE(bar);
    REQUIRE(bar->bounds().w < 300);
    // Over cells 0 to 11, though the ends are at 0 and 9.
    CHECK(std::fabs(bar->bounds().center().x - (150 + f.at(5.5f))) < 1);
}

TEST_CASE("TextField bidi: a hold takes the word under the finger") {
    BidiFix f("AB CD ef");  // right to left: shown as "ef DC BA"
    f.ctx.update(1);
    const float y = f.tf.bounds().y + 9;
    const auto touch = [&](PointerAction a, float cells) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, {f.at(cells), y}, 0, 1});
        f.ctx.update(0);
    };
    touch(PointerAction::Down, 4.5f);
    f.ctx.update(0.6);
    CHECK(f.tf.selectedText() == bidiText("CD"));
    touch(PointerAction::Move, 7.5f);
    CHECK(f.tf.selectedText() == bidiText("AB CD"));
    touch(PointerAction::Move, 0.5f);
    CHECK(f.tf.selectedText() == bidiText("CD ef"));
    touch(PointerAction::Up, 0.5f);
}

TEST_CASE("TextField bidi: a provider without directions edits in the text's order") {
    struct OldFont : wb::MonoTestFont {
        std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view, float size, float) override {
            std::vector<wb::CaretStop> out;
            float x = 0;
            for (std::size_t i = 0; i < s.size(); x += 0.6f * size) {
                out.push_back({static_cast<std::uint32_t>(i), x});
                wb::detail::decodeUtf8(s, i);
            }
            out.push_back({static_cast<std::uint32_t>(s.size()), x});
            return out;
        }
        std::vector<wb::CaretStop> caretStopsFor(std::string_view s, const wb::FontKey& font, float size, float scale,
                                                 const wb::TextOptions&) override {
            return caretStops(s, font.family, size, scale);
        }
    };
    BidiFix f("ab CD");
    f.ctx.setFontProvider(std::make_unique<OldFont>());
    f.ctx.update(0);
    f.key(Key::Home);
    for (const std::size_t byte : {1u, 2u, 3u, 5u, 7u, 7u}) {
        f.key(Key::Right);
        CHECK(f.tf.caret() == byte);
    }
    f.tf.setSelection(3, 7);
    CHECK(selected(f) == Cells{{3, 5}});
}
