// TextField's alignment and a right-to-left layout: where the text, the caret, the selection and what points
// at them stand, what a text that does not fit shows, and the parts of NumberField, ComboBox, Dropdown and the
// touch edit bar.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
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
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::Key;
using wb::LayoutDirection;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::Vec2;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;
using wb::test::bidiText;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
constexpr Align kAligns[] = {Align::Start, Align::Center, Align::End, Align::Fill};

constexpr float kCell = 6;    // a character's width at size 10
constexpr float kWidth = 160;  // the text box: 26 characters fit
constexpr wb::Color kSel{10, 200, 30, 255};
constexpr wb::Color kInk{250, 240, 230, 255};
constexpr wb::Color kPrefixInk{200, 30, 90, 255};
constexpr wb::Color kArrowInk{30, 90, 200, 255};

// MonoTestFont, whose glyphs carry the byte they stand for as uv.
class ByteFont : public wb::MonoTestFont {
public:
    static constexpr float kFirst = 1000;
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        wb::GlyphRun run = MonoTestFont::shape(t, family, size, scale, o);
        for (std::size_t i = 0; i < run.uv.size(); ++i)
            run.uv[i] = {kFirst + static_cast<float>(run.clusters[i]), 0, 0, 0};
        return run;
    }
};

struct Box {
    float lo = 0, hi = 0;
};

// A field with a text box 160 wide and off the middle of a 500 x 300 window. All places are from the left
// edge of that box.
struct Rig {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::TextField* tf = nullptr;

    explicit Rig(LayoutDirection d) : win(ctx.createWindow({.size = {500, 300}})), canvas(win.root().add<wb::Canvas>()) {
        ctx.setPlatform(&platform);
        ctx.setFontProvider(std::make_unique<ByteFont>());
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
        for (const char* type : {"TextField", "NumberField", "ComboBox", "Dropdown"}) {
            th->rule({type}, {.foreground = kInk, .fontSize = 10.f});
            th->rule({type, "", {}, "selection"}, {.background = kSel});
            th->rule({type, "", {}, "placeholder"}, {.foreground = kInk});
        }
        th->rule({"NumberField", "", {}, "prefix"}, {.foreground = kPrefixInk, .fontSize = 10.f});
        for (const char* type : {"ComboBox", "Dropdown"}) th->rule({type, "", {}, "arrow"}, {.foreground = kArrowInk});
        ctx.setTheme(th);
        ctx.setLayoutDirection(d);
    }
    ~Rig() { ctx.setPlatform(nullptr); }
    template <class W, class... A>
    W& put(float width, A&&... args) {
        W& w = canvas.add<W>(std::forward<A>(args)...);
        w.layout().offsets = {150, 120, 0, 0};
        w.layout().preferred.w = width;
        ctx.update(0);
        return w;
    }
    void field(std::string_view text) {
        tf = &put<wb::TextField>(kWidth + 20, bidiText(text));
        tf->setStylePatch(wb::StylePatch{.padding = wb::Insets{12, 6, 8, 6}});
        ctx.update(0);
        REQUIRE(box().w == kWidth);
    }
    Rect box() const { return tf->textInputArea()->rect; }
    float caretX() const { return tf->textInputArea()->cursorX; }

    void send(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, t == PointerType::Touch ? 1u : 0u});
        ctx.update(0);
    }
    void ptr(PointerAction a, float x, PointerType t = PointerType::Mouse) {
        send(a, {box().x + x, box().center().y}, t);
    }
    void click(float x) {
        ctx.update(1);  // no double click
        ptr(PointerAction::Down, x);
        ptr(PointerAction::Up, x);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string_view s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{bidiText(s)});
        ctx.update(0);
    }
    void compose(std::string_view s) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{bidiText(s), -1, 0});
        ctx.update(0);
    }

    // The glyphs in colour `c`, by the byte each stands for, in window x.
    std::map<std::size_t, Box> glyphs(wb::Color c = kInk) {
        std::map<std::size_t, Box> out;
        const wb::DrawList& dl = ctx.paintWindow(win);
        for (const auto& cmd : dl.commands) {
            if (cmd.effect != wb::Effect::Textured) continue;
            for (std::uint32_t i = 0; i < cmd.indexCount; ++i) {
                const wb::Vertex& v = dl.vertices[dl.indices[cmd.indexOffset + i]];
                if (v.uv.x < ByteFont::kFirst || v.color != c.packABGR()) continue;
                const auto byte = static_cast<std::size_t>(v.uv.x - ByteFont::kFirst);
                const auto [it, isNew] = out.try_emplace(byte, Box{v.pos.x, v.pos.x});
                it->second.lo = std::min(it->second.lo, v.pos.x);
                it->second.hi = std::max(it->second.hi, v.pos.x);
            }
        }
        return out;
    }
    // The glyphs' outer edges, from the box's left.
    Box shown() {
        Box out{1e6f, -1e6f};
        for (const auto& [byte, b] : glyphs()) out = {std::min(out.lo, b.lo), std::max(out.hi, b.hi)};
        return {out.lo - box().x, out.hi - box().x};
    }
    // The upright rectangles filled with `c`, in window x.
    std::vector<Rect> filled(wb::Color c) {
        std::vector<Rect> out;
        const wb::DrawList& dl = ctx.paintWindow(win);
        for (const auto& cmd : dl.commands) {
            if (cmd.effect != wb::Effect::Solid) continue;
            for (std::uint32_t i = 0; i + 5 < cmd.indexCount; i += 3) {
                const wb::Vertex& a = dl.vertices[dl.indices[cmd.indexOffset + i]];
                const wb::Vertex& b = dl.vertices[dl.indices[cmd.indexOffset + i + 1]];
                const wb::Vertex& d = dl.vertices[dl.indices[cmd.indexOffset + i + 2]];
                if (a.color != c.packABGR() || b.color != a.color || d.color != a.color) continue;
                if (a.pos.y == b.pos.y && b.pos.x == d.pos.x && b.pos.x > a.pos.x && d.pos.y > b.pos.y)
                    out.push_back({a.pos.x, a.pos.y, b.pos.x - a.pos.x, d.pos.y - a.pos.y});
            }
        }
        return out;
    }
    // The left edge of each caret drawn (the field's own or the drop's).
    std::vector<float> carets() {
        std::vector<float> out;
        for (const Rect& r : filled(kInk))
            if (r.w == 1 && r.h > 5) out.push_back(r.x - box().x);
        return out;
    }
    SelectionHandle* handle(bool caretEnd) {
        for (const auto& c : win.overlay().children())
            if (auto* h = dynamic_cast<SelectionHandle*>(c.get()); h && h->isOpen() && h->caretEnd() == caretEnd) return h;
        return nullptr;
    }
    EditBar* bar() {
        for (const auto& c : win.overlay().children())
            if (auto* b = dynamic_cast<EditBar*>(c.get()); b && b->isOpen()) return b;
        return nullptr;
    }
};

// Where a line `width` wide that fits starts.
float leftOf(Align a, LayoutDirection d, float width) {
    const float free = kWidth - width;
    if (a == Align::Center) return free / 2;
    return (a == Align::End) == (d == kLtr) ? free : 0;
}
// Where a caret at x of the box is drawn: always inside.
float drawn(float x) { return std::min(x, kWidth - 1); }

// The characters of a line with their places, from the provider's stops.
struct Letter {
    float lo, hi;
    std::size_t begin, end;
    bool rtl;
    std::size_t leftHalf() const { return rtl ? end : begin; }
    std::size_t rightHalf() const { return rtl ? begin : end; }
};
std::vector<Letter> letters(std::string_view text) {
    wb::MonoTestFont font;
    const auto s = font.caretStopsFor(text, {}, 10, 1, {});
    std::vector<Letter> out;
    for (std::size_t i = 0; i + 1 < s.size(); ++i)
        out.push_back({std::min(s[i].x, s[i + 1].before), std::max(s[i].x, s[i + 1].before), s[i].byte,
                       s[i + 1].byte, s[i].rtl});
    return out;
}
constexpr const char* kTexts[] = {"abcd", "ABCDE", "ab CDE fg", "AB cd"};

}  // namespace

TEST_CASE("text field mirror: a field aligns its text") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(a));
            for (const char* t : kTexts) {
                CAPTURE(t);
                Rig f(d);
                f.field(t);
                CHECK(f.tf->textAlign() == Align::Start);
                CHECK(&f.tf->setTextAlign(a) == f.tf);
                CHECK(f.tf->textAlign() == a);
                const float width = kCell * static_cast<float>(std::string_view(t).size());
                const float x = leftOf(a, d, width);
                CHECK(f.shown().lo == Approx(x));
                CHECK(f.shown().hi == Approx(x + width));
                CHECK(f.carets().empty());
                f.tf->focus();
                // The caret after each click, on both halves of every character.
                const auto all = letters(bidiText(t));
                for (const Letter& l : all) {
                    CAPTURE(l.begin);
                    f.click(x + l.lo + kCell / 4);
                    CHECK(f.tf->caret() == l.leftHalf());
                    CHECK(f.caretX() == Approx(drawn(x + l.lo)));
                    REQUIRE(f.carets().size() == 1);
                    CHECK(f.carets()[0] == Approx(drawn(x + l.lo)));
                    f.click(x + l.hi - kCell / 4);
                    CHECK(f.tf->caret() == l.rightHalf());
                    REQUIRE(f.carets().size() == 1);
                    CHECK(f.carets()[0] == Approx(drawn(x + l.hi)));
                }
                // A drag over the second character, and the box of each character alone.
                f.ctx.update(1);
                f.ptr(PointerAction::Down, x + all[1].lo + 1);
                f.ptr(PointerAction::Move, x + all[1].hi - 1);
                f.ptr(PointerAction::Up, x + all[1].hi - 1);
                CHECK(f.tf->selectedText() == bidiText(t).substr(all[1].begin, all[1].end - all[1].begin));
                for (const Letter& l : all) {
                    f.tf->setSelection(l.begin, l.end);
                    const auto sel = f.filled(kSel);
                    REQUIRE(sel.size() == 1);
                    CHECK(sel[0].x - f.box().x == Approx(x + l.lo));
                    CHECK(sel[0].w == Approx(kCell));
                }
                // The text did not move meanwhile.
                CHECK(f.shown().lo == Approx(x));
            }
        }
}

TEST_CASE("text field mirror: an empty field, a placeholder, dots and an input method's text") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(a));
            Rig f(d);
            f.field("");
            f.tf->setTextAlign(a);
            f.tf->focus();
            f.ctx.update(0);
            const float at = drawn(leftOf(a, d, 0));  // 0, the middle or the last place inside
            REQUIRE(f.carets().size() == 1);
            CHECK(f.carets()[0] == Approx(at));
            CHECK(f.caretX() == Approx(at));
            for (const char* t : {"hint", "HINT"}) {
                f.tf->setPlaceholder(bidiText(t));
                CHECK(f.shown().lo == Approx(leftOf(a, d, 4 * kCell)));
                CHECK(f.shown().hi == Approx(leftOf(a, d, 4 * kCell) + 4 * kCell));
                CHECK(f.carets()[0] == Approx(at));  // the text is still empty
            }
            // A composition, alone and in a text.
            f.compose("xyz");
            const float three = leftOf(a, d, 3 * kCell);
            CHECK(f.shown().lo == Approx(three));
            CHECK(f.carets().at(0) == Approx(drawn(three + 3 * kCell)));
            CHECK(f.caretX() == Approx(drawn(three + 3 * kCell)));
            const auto underline = [&] {
                std::vector<Rect> out;
                for (const Rect& r : f.filled(kInk))
                    if (r.h == 1) out.push_back(r);
                return out;
            };
            REQUIRE(underline().size() == 1);
            CHECK(underline()[0].x - f.box().x == Approx(three));
            CHECK(underline()[0].w == Approx(3 * kCell));
            f.type("xyz");
            f.tf->setSelection(1, 1);
            f.compose("QR");  // x RQ yz
            const float five = leftOf(a, d, 5 * kCell);
            CHECK(f.shown().lo == Approx(five));
            REQUIRE(underline().size() == 1);
            CHECK(underline()[0].x - f.box().x == Approx(five + kCell));
            CHECK(underline()[0].w == Approx(2 * kCell));
            f.compose("");
            // Dots read from the left whatever they hide.
            f.tf->setPassword(true);
            f.tf->setText(bidiText("ABCD"));
            const float four = leftOf(a, d, 4 * kCell);
            CHECK(f.shown().lo == Approx(four));
            f.key(Key::Home);
            CHECK(f.caretX() == Approx(drawn(four)));
            f.click(four + kCell * 1.1f);
            CHECK(f.tf->caret() == 2);
            CHECK(f.caretX() == Approx(four + kCell));
        }
}

TEST_CASE("text field mirror: the drop caret and the touch handles stand at the text") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(a));
            Rig f(d);
            f.field("ab CDE fg");  // shown as "ab EDC fg"
            f.tf->setTextAlign(a);
            f.ctx.update(0);
            const float x = leftOf(a, d, 9 * kCell);
            auto& src = f.canvas.add<wb::TextField>("X");
            src.layout().offsets = {150, 220, 0, 0};
            f.ctx.update(0);
            src.focus();
            src.setSelection(0, 1);
            f.ctx.update(1);
            const Rect from = src.textInputArea()->rect;
            const Vec2 grab{d == kRtl ? from.x + from.w - 3 : from.x + 3, from.center().y};
            f.send(PointerAction::Down, grab);
            f.send(PointerAction::Move, {grab.x + 20, grab.y});
            const auto dropCarets = [&] {
                std::vector<float> out;
                for (const Rect& r : f.filled(kInk))
                    if (r.w == 1 && r.h > 5 && r.y < 200) out.push_back(r.x - f.box().x);
                return out;
            };
            f.ptr(PointerAction::Move, x + kCell * 3.2f);  // E's left half
            CHECK(f.tf->dropCaret() == std::optional<std::size_t>{9});
            CHECK(dropCarets() == std::vector<float>{x + kCell * 3});
            f.ptr(PointerAction::Move, x + kCell * 8.8f);  // the end
            CHECK(f.tf->dropCaret() == std::optional<std::size_t>{12});
            CHECK(dropCarets() == std::vector<float>{drawn(x + kCell * 9)});
            f.ptr(PointerAction::Move, x + kCell * 0.2f);
            f.ptr(PointerAction::Up, x + kCell * 0.2f);
            CHECK(f.tf->text() == "X" + bidiText("ab CDE fg"));

            f.tf->setText(bidiText("ab CDE fg"));
            f.ctx.update(1);
            f.ptr(PointerAction::Down, x + kCell * 4.5f, PointerType::Touch);
            f.ctx.update(0.6);
            f.ptr(PointerAction::Up, x + kCell * 4.5f, PointerType::Touch);
            REQUIRE(f.tf->selectedText() == bidiText("CDE"));
            REQUIRE(f.handle(false));
            REQUIRE(f.handle(true));
            // The start is C's right edge, the end E's left one, and each knob hangs outwards from its end.
            const Rect start = f.handle(false)->knobRect(), end = f.handle(true)->knobRect();
            CHECK(start.x - f.box().x == Approx(x + kCell * 6));
            CHECK(end.x + end.w - f.box().x == Approx(x + kCell * 3));
            // The end one character on.
            const Vec2 knob = end.center();
            f.send(PointerAction::Down, knob, PointerType::Touch);
            f.send(PointerAction::Move, {knob.x + kCell * 1.1f, knob.y}, PointerType::Touch);
            f.send(PointerAction::Up, {knob.x + kCell * 1.1f, knob.y}, PointerType::Touch);
            CHECK(f.tf->selectedText() == bidiText("CD"));
        }
}

TEST_CASE("text field mirror: typing across the field's width") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const char* letter : {"a", "A"})
                for (const bool middle : {false, true}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(letter);
                    CAPTURE(middle);
                    Rig f(d);
                    f.field(middle ? std::string(16, letter[0]) : std::string());
                    f.tf->setTextAlign(a);
                    f.tf->focus();
                    if (middle) f.tf->setSelection(f.tf->text().size() / 2, f.tf->text().size() / 2);
                    f.ctx.update(0);
                    auto before = f.glyphs();
                    std::size_t compared = 0;
                    const auto step = [&] {
                        CHECK(f.caretX() >= 0);
                        CHECK(f.caretX() <= kWidth - 1);
                        const auto painted = f.carets();
                        REQUIRE(painted.size() == 1);
                        CHECK(painted[0] == Approx(f.caretX()));
                        // The letters before the caret keep their bytes.
                        auto now = f.glyphs();
                        for (const auto& [byte, b] : now) {
                            if (byte >= f.tf->caret()) break;
                            const auto was = before.find(byte);
                            if (was == before.end()) continue;
                            CHECK(std::abs(b.lo - was->second.lo) <= kCell + 0.01f);
                            ++compared;
                        }
                        before = std::move(now);
                    };
                    for (int i = 0; i < 32; ++i) {
                        CAPTURE(i);
                        f.type(letter);
                        step();
                    }
                    for (int i = 0; i < 32; ++i) {
                        CAPTURE(i);
                        f.key(Key::Backspace);
                        step();
                    }
                    CHECK(compared > 300);
                    if (middle) CHECK(f.shown().lo == Approx(leftOf(a, d, 16 * kCell)));
                }
}

TEST_CASE("text field mirror: arrow keys still point") {
    const wb::Modifiers word{.ctrl = true};
    for (const char* t : kTexts) {
        CAPTURE(t);
        std::map<bool, std::vector<std::size_t>> went;  // the offsets, by whether the layout is right to left
        for (const LayoutDirection d : kBoth) {
            Rig f(d);
            f.field(t);
            f.tf->focus();
            f.click(1);
            f.click(kWidth / 2);
            for (int i = 0; i < 12; ++i) f.key(Key::Left);
            const float x = leftOf(Align::Start, d, kCell * static_cast<float>(std::string_view(t).size()));
            const float right = x + kCell * static_cast<float>(std::string_view(t).size());
            CHECK(f.caretX() == Approx(x));
            auto& out = went[d == kRtl];
            for (const wb::Modifiers m : {wb::Modifiers{}, word})
                for (const Key k : {Key::Right, Key::Left}) {
                    for (int i = 0; i < 12; ++i) {
                        const float was = f.caretX();
                        f.key(k, m);
                        out.push_back(f.tf->caret());
                        const float edge = k == Key::Right ? drawn(right) : x;
                        if (was == Approx(edge)) CHECK(f.caretX() == Approx(edge));
                        else if (k == Key::Right) CHECK(f.caretX() > was);
                        else CHECK(f.caretX() < was);
                    }
                }
            // Home and End go by the text.
            f.key(Key::Home);
            CHECK(f.tf->caret() == 0);
            f.key(Key::End);
            CHECK(f.tf->caret() == f.tf->text().size());
        }
        CHECK(went[false] == went[true]);
    }
}

TEST_CASE("text field mirror: a text that does not fit shows its caret, focused or not") {
    constexpr float kLong = 40 * kCell;
    struct Case {
        LayoutDirection layout;
        char letter;       // capital: Hebrew
        float end, home;   // the line's left edge with the caret at the text's end, and at its start
    };
    // Left to right as before fields could mirror: the caret after the right end has 1 unit of room.
    const Case cases[] = {{kLtr, 'a', kWidth - 1 - kLong, 0},
                          {kLtr, 'A', 0, kWidth - 1 - kLong},
                          {kRtl, 'a', kWidth - kLong, 0},
                          {kRtl, 'A', 0, kWidth - kLong}};
    for (const Case& c : cases) {
        CAPTURE(static_cast<int>(c.layout));
        CAPTURE(c.letter);
        const std::string text(40, c.letter);
        Rig f(c.layout);
        f.field(text);
        const auto lineX = [&] {
            const auto g = f.glyphs();
            REQUIRE_FALSE(g.empty());
            const auto& [byte, b] = *g.begin();
            const auto cell = static_cast<float>(c.letter == 'A' ? 39 - byte / 2 : byte);
            return b.lo - f.box().x - cell * kCell;
        };
        const auto focus = [&](bool on) {
            if (on) f.tf->focus();
            else f.win.clearFocus();
            f.ctx.update(0);
        };
        CHECK(lineX() == Approx(c.end));  // set by the app, never focused
        focus(true);
        CHECK(lineX() == Approx(c.end));
        CHECK(f.carets().size() == 1);
        focus(false);
        CHECK(lineX() == Approx(c.end));
        focus(true);
        f.key(Key::Home);
        CHECK(lineX() == Approx(c.home));
        CHECK(f.carets().size() == 1);
        focus(false);
        CHECK(lineX() == Approx(c.home));
        f.tf->setText(bidiText(text));  // the caret goes to the end
        f.ctx.update(0);
        CHECK(lineX() == Approx(c.end));
        f.tf->setSelection(0, 0);
        f.ctx.update(0);
        CHECK(lineX() == Approx(c.home));
        // A press that gives the focus lands on the letter it is on.
        const float x = c.letter == 'A' ? kWidth - 5 * kCell - 2 : 5 * kCell + 1;
        f.ptr(PointerAction::Down, x, PointerType::Touch);
        f.ptr(PointerAction::Up, x, PointerType::Touch);
        CHECK(f.tf->hasFocus());
        CHECK(f.tf->caret() == (c.letter == 'A' ? 10u : 5u));
    }
}

TEST_CASE("text field mirror: the letters just typed are in view") {
    // What is typed, and whether it is typed at the text's start, in its middle or at its end.
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns)
            for (const char* unit : {"a", "A", "1"})
                for (const std::size_t length : {std::size_t{20}, std::size_t{26}, std::size_t{40}})
                    for (const char* letter : {"b", "B", "2"})
                        for (const int place : {0, 1, 2}) {
                            CAPTURE(static_cast<int>(d));
                            CAPTURE(static_cast<int>(a));
                            CAPTURE(unit);
                            CAPTURE(length);
                            CAPTURE(letter);
                            CAPTURE(place);
                            Rig f(d);
                            f.field(std::string(length, unit[0]));
                            f.tf->setTextAlign(a);
                            f.tf->focus();
                            const std::size_t bytes = f.tf->text().size();
                            const std::size_t at = place == 0 ? 0 : place == 1 ? bytes / 4 * 2 : bytes;
                            f.tf->setSelection(at, at);
                            f.ctx.update(0);
                            for (int i = 0; i < 8; ++i) {
                                CAPTURE(i);
                                const std::size_t typed = f.tf->caret();
                                f.type(letter);
                                const auto g = f.glyphs();
                                const auto it = g.find(typed);
                                REQUIRE(it != g.end());
                                CHECK(it->second.lo >= f.box().x - 0.01f);
                                CHECK(it->second.hi <= f.box().x + kWidth + 0.01f);
                                CHECK(f.caretX() >= 0);
                                CHECK(f.caretX() <= kWidth - 1);
                            }
                            // The same letters from an input method.
                            const std::size_t from = f.tf->caret();
                            for (std::size_t n = 1; n <= 6; ++n) {
                                CAPTURE(n);
                                f.compose(std::string(n, letter[0]));
                                const std::size_t last = from + (letter[0] == 'B' ? 2 : 1) * (n - 1);
                                const auto g = f.glyphs();
                                const auto it = g.find(last);
                                REQUIRE(it != g.end());
                                CHECK(it->second.lo >= f.box().x - 0.01f);
                                CHECK(it->second.hi <= f.box().x + kWidth + 0.01f);
                            }
                        }
}

TEST_CASE("text field mirror: a word typed into a long text is in view as a whole") {
    for (const LayoutDirection d : kBoth)
        for (const char unit : {'a', 'A'})
            for (const char* word : {"xyz", "XYZ"})
                for (const bool home : {false, true})
                    for (const bool composed : {false, true}) {
                        CAPTURE(static_cast<int>(d));
                        CAPTURE(unit);
                        CAPTURE(word);
                        CAPTURE(home);
                        CAPTURE(composed);
                        Rig f(d);
                        f.field(std::string(40, unit));
                        f.tf->focus();
                        f.key(home ? Key::Home : Key::End);
                        const std::size_t from = f.tf->caret();
                        for (std::size_t n = 1; n <= 3; ++n) {
                            if (composed) f.compose(std::string(word, n));
                            else f.type(std::string(1, word[n - 1]));
                        }
                        const auto g = f.glyphs();
                        for (std::size_t i = 0; i < 3; ++i) {
                            CAPTURE(i);
                            const auto it = g.find(from + i * (word[0] == 'X' ? 2 : 1));
                            REQUIRE(it != g.end());
                            CHECK(it->second.lo >= f.box().x - 0.01f);
                            CHECK(it->second.hi <= f.box().x + kWidth + 0.01f);
                        }
                    }
}

TEST_CASE("text field mirror: a word dropped into a long text is in view as a whole, with the caret") {
    // Taken from another app, or from the text itself (where the word stands at the start and goes to the end).
    for (const LayoutDirection d : kBoth)
        for (const char unit : {'a', 'A'})
            for (const char* word : {"xyz", "XYZ"})
                for (const bool moved : {false, true})
                    for (const float to : {0.f, 60.f, kWidth - 1}) {
                        CAPTURE(static_cast<int>(d));
                        CAPTURE(unit);
                        CAPTURE(std::string(word));
                        CAPTURE(moved);
                        CAPTURE(to);
                        Rig f(d);
                        const std::size_t size = word[0] == 'X' ? 6 : 3;
                        const std::string text = std::string(20, unit) + word + std::string(20, unit);
                        f.field(moved ? text : std::string(40, unit));
                        f.tf->focus();
                        const std::size_t begin = 20 * (unit == 'A' ? 2 : 1);
                        if (moved) {
                            f.tf->setSelection(begin, begin + size);
                            f.ctx.update(0);
                            const auto g = f.glyphs();
                            REQUIRE(g.contains(begin));
                            const float at = (g.at(begin).lo + g.at(begin).hi) / 2 - f.box().x;
                            f.ptr(PointerAction::Down, at);
                            f.ptr(PointerAction::Move, at + 10);
                            f.ptr(PointerAction::Move, to);
                            f.ptr(PointerAction::Up, to);
                        } else {
                            const Vec2 at{f.box().x + to, f.box().center().y};
                            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Begin, at, {}});
                            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Move, at, {}});
                            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, bidiText(word)});
                            f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
                            f.ctx.update(0);
                        }
                        const std::size_t end = f.tf->caret();
                        if (f.tf->anchor() != end) continue;  // back on itself: no move
                        REQUIRE(f.tf->text().substr(end - size, size) == bidiText(word));
                        // A word that reads as the text does goes in at the letter's edge nearest to the
                        // drop, which can be half a letter outside.
                        const float cut = (unit == 'A') == (word[0] == 'X') ? 6.f : 0.01f;
                        const auto g = f.glyphs();
                        for (std::size_t i = 0; i < 3; ++i) {
                            CAPTURE(i);
                            const auto it = g.find(end - size + i * size / 3);
                            REQUIRE(it != g.end());
                            CHECK(it->second.lo >= f.box().x - cut);
                            CHECK(it->second.hi <= f.box().x + kWidth + cut);
                        }
                        CHECK(f.caretX() >= 0);
                        CHECK(f.caretX() <= kWidth - 1);
                    }
}

TEST_CASE("text field mirror: typing in the middle of a long text moves only what comes after") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.field(std::string(60, 'A'));
        f.tf->focus();
        f.tf->setSelection(30, 30);
        f.tf->setSelection(60, 60);
        f.key(Key::Right);
        f.key(Key::Right);
        for (int i = 0; i < 8; ++i) f.key(Key::Right);
        const float at = f.caretX();
        REQUIRE(at > 4 * kCell);
        for (std::size_t n = 1; n <= 3; ++n) {
            f.compose(std::string(n, 'B'));
            CHECK(f.caretX() == Approx(at - kCell * static_cast<float>(n)));
        }
        f.compose("");
        CHECK(f.caretX() == Approx(at));
        // English longer than the box in a Hebrew paragraph: the caret stays, what it comes after moves.
        f.tf->setText(bidiText("A" + std::string(80, 'b')));
        f.tf->setSelection(30, 30);
        f.tf->setSelection(60, 60);
        for (int i = 0; i < 10; ++i) f.key(Key::Left);
        const float in = f.caretX();
        REQUIRE(in > 4 * kCell);
        REQUIRE(in < kWidth - 4 * kCell);
        f.type("c");
        CHECK(f.caretX() == Approx(in));
    }
}

TEST_CASE("text field mirror: a letter that turns the paragraph is in view") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.field(std::string(30, '1') + std::string(20, 'A'));  // the digits are at the right, from the left
        f.tf->focus();
        f.tf->setSelection(29, 29);
        f.key(Key::Home);
        REQUIRE(f.caretX() == Approx(0));
        f.type("b");  // the paragraph reads left to right now
        const auto g = f.glyphs();
        REQUIRE(g.contains(0));
        CHECK(g.at(0).lo >= f.box().x - 0.01f);
        CHECK(f.caretX() == Approx(kCell));
    }
}

TEST_CASE("text field mirror: English one way is Hebrew the other way at every step") {
    const wb::Modifiers shift{.shift = true}, ctrl{.ctrl = true};
    std::mt19937 rng(11);
    int cut = 0;  // steps with a text that does not fit
    for (const char left : {'a', 'A'})  // the letter of the left-to-right field; the other field has the other
        for (int run = 0; run < 40; ++run) {
            CAPTURE(left);
            CAPTURE(run);
            const char right = left == 'a' ? 'A' : 'a';
            Rig l(kLtr), r(kRtl);
            const auto units = [](Rig& f) {  // characters, of one or two bytes
                return f.tf->text().size() / (f.tf->text().starts_with('a') ? 1 : 2);
            };
            const auto set = [](Rig& f, char c, std::size_t n) { f.tf->setText(bidiText(std::string(n, c))); };
            const std::size_t start = rng() % 45;
            const Align align = kAligns[rng() % 4];
            l.field(std::string(start, left));
            r.field(std::string(start, right));
            for (Rig* f : {&l, &r}) {
                f->tf->setTextAlign(align);
                f->tf->focus();
            }
            std::string log = std::to_string(start);
            for (int i = 0; i < 40; ++i) {
                const std::size_t op = rng() % 11, n = 1 + rng() % 12;
                log += " " + std::to_string(op) + "x" + std::to_string(n);
                CAPTURE(log);
                const auto both = [&](Key a, Key b, wb::Modifiers m = {}) {
                    for (std::size_t k = 0; k < n; ++k) {
                        l.key(a, m);
                        r.key(b, m);
                    }
                };
                switch (op) {
                case 0: both(Key::Left, Key::Right); break;
                case 1: both(Key::Right, Key::Left); break;
                case 2: both(Key::Home, Key::Home); break;
                case 3: both(Key::End, Key::End); break;
                case 4:
                    for (std::size_t k = 0; k < n; ++k) {
                        l.type(std::string(1, left));
                        r.type(std::string(1, right));
                    }
                    break;
                case 5: both(Key::Backspace, Key::Backspace); break;
                case 6: both(Key::Delete, Key::Delete); break;
                case 7: both(Key::Left, Key::Right, shift); break;
                case 8:
                    l.platform.clipboard = bidiText(std::string(3 * n, left));
                    r.platform.clipboard = bidiText(std::string(3 * n, right));
                    l.key(Key::V, ctrl);
                    r.key(Key::V, ctrl);
                    break;
                case 9:
                    for (Rig* f : {&l, &r}) {
                        f->tf->layout().preferred.w = 90 + 10 * static_cast<float>(n);
                        f->tf->invalidateLayout();
                        f->ctx.update(0);
                    }
                    break;
                default:
                    set(l, left, 4 * n);
                    set(r, right, 4 * n);
                    l.ctx.update(0);
                    r.ctx.update(0);
                }
                REQUIRE(units(l) == units(r));
                const float width = l.box().w;
                REQUIRE(r.box().w == width);
                const auto cl = l.carets(), cr = r.carets();
                REQUIRE(cl.size() == cr.size());
                if (!cl.empty()) CHECK(std::abs(cl[0] - (width - 1 - cr[0])) <= 1.01f);
                if (units(l) == 0) continue;
                const Box a = l.shown(), b = r.shown();
                CHECK(std::abs(a.lo - (width - b.hi)) <= 1.01f);
                CHECK(std::abs(a.hi - (width - b.lo)) <= 1.01f);
                if (a.hi - a.lo > width) ++cut;
            }
        }
    CHECK(cut > 500);
}

TEST_CASE("text field mirror: a narrower box keeps the paragraph's start in view while the caret is") {
    for (const LayoutDirection d : kBoth)
        for (const char letter : {'a', 'A'}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(letter);
            Rig f(d);
            f.field(std::string(26, letter));
            f.tf->focus();
            f.tf->setSelection(f.tf->text().size() / 2, f.tf->text().size() / 2);
            for (const float width : {140.f, 120.f, 160.f}) {
                CAPTURE(width);
                f.tf->layout().preferred.w = width + 20;
                f.tf->invalidateLayout();
                f.ctx.update(0);
                REQUIRE(f.box().w == width);
                if (letter == 'a') CHECK(f.shown().lo >= 0);
                else CHECK(f.shown().hi <= width);
            }
        }
}

TEST_CASE("text field mirror: the caret keeps its place when the paragraph turns") {
    const std::string half(40, 'a');
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.field(half + std::string(40, 'A'));
        f.tf->focus();
        f.tf->setSelection(30, 30);
        f.tf->setSelection(12, 12);
        f.tf->setSelection(20, 20);
        f.ctx.update(0);
        const float at = f.caretX();
        REQUIRE(at > 20);
        REQUIRE(at < 140);
        for (const wb::TextDirection t : {wb::TextDirection::RightToLeft, wb::TextDirection::LeftToRight}) {
            f.tf->setTextDirection(t);
            f.ctx.update(0);
            CHECK(f.caretX() == Approx(at));
        }
        // By an edit: the first letter of the text decides.
        f.tf->setTextDirection(wb::TextDirection::Auto);
        f.tf->setText(std::string(40, '1') + half);
        f.tf->setSelection(20, 20);
        f.tf->setSelection(40, 40);
        for (int i = 0; i < 8; ++i) f.key(Key::Right);
        f.tf->setSelection(40, 40);
        f.ctx.update(0);
        const float was = f.caretX();
        REQUIRE(was > 20);
        REQUIRE(was < 140);
        f.type("B");
        CHECK(f.caretX() == Approx(was));
        f.key(Key::Backspace);
        CHECK(f.caretX() == Approx(was));
    }
}

TEST_CASE("text field mirror: a provider without directions scrolls from the left") {
    // Its stops go from the left whatever the letters are, and so does what the field keeps in view.
    struct Plain : wb::MonoTestFont {
        std::vector<wb::CaretStop> caretStops(std::string_view t, std::string_view, float size, float) override {
            std::vector<wb::CaretStop> out;
            float x = 0;
            for (std::size_t i = 0; i < t.size(); x += 0.6f * size) {
                out.push_back({static_cast<std::uint32_t>(i), x});
                wb::detail::decodeUtf8(t, i);
            }
            out.push_back({static_cast<std::uint32_t>(t.size()), x});
            return out;
        }
    };
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.ctx.setFontProvider(std::make_unique<Plain>());
        f.field(std::string(40, 'A'));
        f.tf->focus();
        f.key(Key::Home);
        CHECK(f.caretX() == Approx(0));
        for (int i = 1; i <= 4; ++i) {
            f.type("B");
            CHECK(f.caretX() == Approx(kCell * static_cast<float>(i)));
        }
        // In the middle, further on than the box is wide, what is before the caret stays.
        f.key(Key::End);
        f.tf->setSelection(60, 60);
        const float at = f.caretX();
        REQUIRE(at < kWidth - 2 * kCell);
        f.type("B");
        CHECK(f.caretX() == Approx(at + kCell));
    }
}

TEST_CASE("text field mirror: a placeholder that does not fit shows its start") {
    for (const LayoutDirection d : kBoth)
        for (const Align a : kAligns) {
            Rig f(d);
            f.field("");
            f.tf->setTextAlign(a);
            f.tf->setPlaceholder(std::string(40, 'a'));
            CHECK(f.shown().lo == Approx(0));
            f.tf->setPlaceholder(bidiText(std::string(40, 'A')));
            CHECK(f.shown().hi == Approx(kWidth));
        }
}

TEST_CASE("text field mirror: the caret at the right edge is whole at any scale") {
    for (const float scale : {1.f, 1.25f, 1.5f, 1.75f, 2.f, 3.f})
        for (const float width : {180.f, 180.4f, 181.f, 213.7f})
            for (const char* t : {"", "abc", "ABC"}) {
                CAPTURE(scale);
                CAPTURE(width);
                CAPTURE(t);
                Rig f(kRtl);
                f.win.setDpiScale(scale);
                f.field(t);
                f.tf->layout().preferred.w = width;
                f.tf->invalidateLayout();
                f.tf->focus();
                f.tf->setSelection(0, 0);
                if (t[0] == 'a') f.tf->setSelection(3, 3);
                f.ctx.update(0);
                const float edge = (f.box().x + f.box().w) * scale;
                const float wide = std::max(1.f, std::round(scale));
                int found = 0;
                for (const Rect& r : f.filled(kInk)) {
                    if (r.w != wide || r.h < 5) continue;
                    ++found;
                    CHECK(r.x + r.w <= edge + 0.02f);
                    CHECK(r.x + r.w > edge - 1.02f);
                    CHECK(r.x == std::round(r.x));
                }
                CHECK(found == 1);
            }
}

TEST_CASE("text field mirror: the direction changes under a selection and a composition") {
    Rig f(kLtr);
    f.field("abcd");
    f.tf->focus();
    f.tf->setSelection(1, 3);
    f.ctx.update(0);
    for (const LayoutDirection d : {kRtl, kLtr, kRtl}) {
        f.ctx.setLayoutDirection(d);
        f.ctx.update(0);
        const auto sel = f.filled(kSel);
        REQUIRE(sel.size() == 1);
        CHECK(sel[0].x - f.box().x == Approx(leftOf(Align::Start, d, 4 * kCell) + kCell));
        // The padding's left is at the start.
        CHECK(f.box().x - f.tf->bounds().x == Approx(d == kRtl ? 8 : 12));
    }
    f.compose("xy");
    f.ctx.setLayoutDirection(kLtr);
    f.ctx.update(0);
    CHECK(f.caretX() == Approx(3 * kCell));
    CHECK(f.shown().lo == Approx(0));
}

TEST_CASE("text field mirror: a number field's prefix, fill and number") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        auto& nf = f.put<wb::NumberField>(180, -25.0);
        nf.setPrefix("Xy").setRange(-100, 200);
        nf.setStylePatch(wb::StylePatch{.padding = wb::Insets{12, 6, 8, 6}});
        f.ctx.update(0);
        f.tf = &nf;
        const Rect b = nf.bounds();
        const auto prefix = f.glyphs(kPrefixInk);
        REQUIRE(prefix.size() == 2);
        // 12 of padding, two letters, then the built-in 6 before the number.
        const float at = d == kRtl ? b.x + b.w - 12 - 2 * kCell : b.x + 12;
        CHECK(prefix.at(0).lo == Approx(at));
        CHECK(prefix.at(1).hi == Approx(at + 2 * kCell));
        CHECK(f.box().w == Approx(180 - 12 - 8 - 2 * kCell - 6));
        CHECK(f.box().x == Approx(d == kRtl ? b.x + 8 : b.x + 12 + 2 * kCell + 6));
        const auto number = f.glyphs();  // "-25"
        REQUIRE(number.size() == 3);
        CHECK(number.at(0).lo < number.at(1).lo);
        CHECK(number.at(1).lo < number.at(2).lo);
        if (d == kRtl) CHECK(number.at(2).hi == Approx(f.box().x + f.box().w));
        else CHECK(number.at(0).lo == Approx(f.box().x));
        // A quarter of the box, from the start.
        const auto fill = f.filled(nf.theme().resolve("NumberField", "", {}, "fill").background);
        REQUIRE(fill.size() == 1);
        CHECK(fill[0].w == Approx(f.box().w / 4));
        CHECK(fill[0].x == Approx(d == kRtl ? f.box().x + f.box().w * 0.75f : f.box().x));
        // To the right is up.
        for (const float dx : {40.f, -40.f}) {
            const double was = nf.value();
            f.send(PointerAction::Down, b.center());
            f.send(PointerAction::Move, {b.center().x + dx, b.center().y});
            f.send(PointerAction::Up, {b.center().x + dx, b.center().y});
            if (dx > 0) CHECK(nf.value() > was);
            else CHECK(nf.value() < was);
        }
        // A hold on the prefix is not the text's.
        f.ctx.update(1);
        nf.focus();
        f.ctx.update(0);
        nf.setSelection(0, 0);
        f.send(PointerAction::Down, {at + 4, b.center().y}, PointerType::Touch);
        f.ctx.update(0.6);
        f.send(PointerAction::Up, {at + 4, b.center().y}, PointerType::Touch);
        CHECK(nf.selectedText().empty());
        CHECK_FALSE(f.bar());
        // Beside the number, at the field's other end, it is.
        const float far = d == kRtl ? f.box().x + 4 : f.box().x + f.box().w - 4;
        f.ctx.update(1);
        f.send(PointerAction::Down, {far, b.center().y}, PointerType::Touch);
        f.ctx.update(0.6);
        f.send(PointerAction::Up, {far, b.center().y}, PointerType::Touch);
        CHECK(f.bar());
    }
}

TEST_CASE("text field mirror: a number field's suffix") {
    constexpr wb::Color kSuffixInk{7, 143, 88, 255};
    for (const LayoutDirection d : kBoth) {
        for (const bool prefixed : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(prefixed);
            Rig f(d);
            auto& nf = f.put<wb::NumberField>(180, -25.0);
            nf.setSuffix("kg").setPrefix(prefixed ? "X" : "").setRange(-100, 200);
            nf.setStylePatch(wb::StylePatch{.padding = wb::Insets{12, 6, 8, 6}});
            nf.setStylePatch("suffix", {}, wb::StylePatch{.foreground = kSuffixInk, .fontSize = 10.f});
            f.ctx.update(0);
            f.tf = &nf;
            const Rect b = nf.bounds();
            const float before = prefixed ? kCell + 6.f : 0.f;
            // 8 of padding at the end, and the built-in 6 between the number and the two letters.
            const float at = d == kRtl ? b.x + 8 : b.x + b.w - 8 - 2 * kCell;
            const auto inPlace = [&] {
                const auto suffix = f.glyphs(kSuffixInk);
                REQUIRE(suffix.size() == 2);
                CHECK(suffix.at(0).lo == Approx(at));
                CHECK(suffix.at(1).hi == Approx(at + 2 * kCell));
                CHECK(f.glyphs(kPrefixInk).size() == (prefixed ? 1u : 0u));
            };
            inPlace();
            CHECK(f.box().w == Approx(180 - 12 - 8 - 2 * kCell - 6 - before));
            CHECK(f.box().x == Approx(d == kRtl ? b.x + 8 + 2 * kCell + 6 : b.x + 12 + before));
            const auto fill = f.filled(nf.theme().resolve("NumberField", "", {}, "fill").background);
            REQUIRE(fill.size() == 1);
            CHECK(fill[0].w == Approx(f.box().w / 4));
            CHECK(fill[0].x == Approx(d == kRtl ? f.box().x + f.box().w * 0.75f : f.box().x));
            // Mixed, typed in and emptied, it stays.
            nf.setMixed(true);
            f.ctx.update(0);
            inPlace();
            nf.setValue(5);
            nf.focus();
            nf.selectAll();
            f.type("12");
            inPlace();
            nf.selectAll();
            f.key(Key::Backspace);
            CHECK(nf.text().empty());
            inPlace();
            f.type("5");
            // A hold on it is not the text's.
            nf.setSelection(0, 0);
            f.ctx.update(1);
            f.send(PointerAction::Down, {at + 4, b.center().y}, PointerType::Touch);
            f.ctx.update(0.6);
            f.send(PointerAction::Up, {at + 4, b.center().y}, PointerType::Touch);
            CHECK(nf.selectedText().empty());
            CHECK_FALSE(f.bar());
        }
    }
}

TEST_CASE("text field mirror: a number field too narrow for its prefix or suffix cuts it at its bounds") {
    constexpr wb::Color kAffixInk{7, 143, 88, 255};
    for (const LayoutDirection d : kBoth) {
        for (const bool atEnd : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(atEnd);
            Rig f(d);
            auto& nf = f.put<wb::NumberField>(30, 5.0);
            if (atEnd) nf.setSuffix("abcdef");
            else nf.setPrefix("abcdef");
            nf.setStylePatch(wb::StylePatch{.padding = wb::Insets{8, 6, 8, 6}});
            nf.setStylePatch(atEnd ? "suffix" : "prefix", {}, wb::StylePatch{.foreground = kAffixInk, .fontSize = 10.f});
            f.ctx.update(0);
            // The clips of the commands that draw it.
            const auto clips = [&] {
                std::vector<Rect> out;
                const wb::DrawList& dl = f.ctx.paintWindow(f.win);
                for (const auto& cmd : dl.commands)
                    for (std::uint32_t i = 0; i < cmd.indexCount; ++i)
                        if (dl.vertices[dl.indices[cmd.indexOffset + i]].color == kAffixInk.packABGR()) {
                            out.push_back(cmd.clip);
                            break;
                        }
                return out;
            };
            const Rect b = nf.bounds();
            REQUIRE(b.w == 30);
            const auto narrow = clips();
            REQUIRE_FALSE(narrow.empty());
            for (const Rect& c : narrow) {
                CHECK(c.x >= b.x);
                CHECK(c.x + c.w <= b.x + b.w);
                CHECK(c.w > 0);
            }
            // In a field just wide enough nothing is clipped: 8, the six letters, 6, 8.
            nf.layout().preferred.w = 8 + 6 * kCell + 6 + 8;
            f.ctx.update(0);
            const auto wide = clips();
            REQUIRE(wide.size() == 1);
            CHECK(wide[0].x == 0);
            CHECK(wide[0].w == 500);
        }
    }
}

TEST_CASE("text field mirror: dragging a number's label to the right raises it") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        auto& nf = f.put<wb::NumberField>(180, 5.0);
        auto& label = f.canvas.add<wb::DragLabel>("Speed", &nf);
        label.layout().offsets = {40, 20, 0, 0};
        f.ctx.update(0);
        const Vec2 at = label.bounds().center();
        for (const float dx : {30.f, -30.f}) {
            const double was = nf.value();
            f.send(PointerAction::Down, at);
            f.send(PointerAction::Move, {at.x + dx, at.y});
            f.send(PointerAction::Up, {at.x + dx, at.y});
            if (dx > 0) CHECK(nf.value() > was);
            else CHECK(nf.value() < was);
        }
    }
}

TEST_CASE("text field mirror: the arrows of a combo box and a dropdown") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        const std::vector<std::string> items{"Small", "Medium", "Large"};
        auto& combo = f.put<wb::ComboBox>(180, items, "Medium");
        auto& drop = f.canvas.add<wb::Dropdown>(items);
        drop.layout().offsets = {150, 20, 0, 0};
        drop.layout().preferred.w = 180;
        drop.setSelected(0);
        drop.setStylePatch(wb::StylePatch{.padding = wb::Insets{16, 6, 30, 6}});
        combo.setStylePatch(wb::StylePatch{.padding = wb::Insets{12, 6, 8, 6}});
        f.ctx.update(0);
        // The arrows' boxes: the only thing drawn in that colour.
        const auto arrow = [&](const wb::Widget& w) {
            Box out{1e6f, -1e6f};
            const wb::DrawList& dl = f.ctx.paintWindow(f.win);
            for (const wb::Vertex& v : dl.vertices)
                if ((v.color & 0xFFFFFFu) == (kArrowInk.packABGR() & 0xFFFFFFu) && w.bounds().contains(v.pos))
                    out = {std::min(out.lo, v.pos.x), std::max(out.hi, v.pos.x)};
            REQUIRE(out.hi > out.lo);
            return (out.lo + out.hi) / 2;
        };
        const Rect cb = combo.bounds(), db = drop.bounds();
        const float room = wb::ComboBox::kArrowWidth;
        const float comboArrow = d == kRtl ? cb.x + 8 + room / 2 : cb.x + cb.w - 8 - room / 2;
        CHECK(arrow(combo) == Approx(comboArrow).epsilon(0.002));
        CHECK(arrow(drop) == Approx(d == kRtl ? db.x + 17 : db.x + db.w - 17).epsilon(0.002));
        // The dropdown's text starts after its own padding.
        Box text{1e6f, -1e6f};
        for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices)
            if (v.uv.x >= ByteFont::kFirst && db.contains(v.pos)) text = {std::min(text.lo, v.pos.x), std::max(text.hi, v.pos.x)};
        if (d == kRtl) CHECK(text.hi == Approx(db.x + db.w - 16));
        else CHECK(text.lo == Approx(db.x + 16));
        // A press on the arrow opens the list, and one at the other side goes to the text.
        const float y = cb.center().y;
        const float edge = d == kRtl ? cb.x + 2 : cb.x + cb.w - 2, other = d == kRtl ? cb.x + cb.w - 2 : cb.x + 2;
        f.send(PointerAction::Move, {edge, y});
        CHECK(combo.cursor() == wb::PlatformBackend::Cursor::Arrow);
        f.send(PointerAction::Down, {edge, y});
        f.send(PointerAction::Up, {edge, y});
        CHECK(combo.isOpen());
        CHECK(combo.highlighted() == std::optional<std::size_t>{1});
        f.key(Key::Down);
        CHECK(combo.highlighted() == std::optional<std::size_t>{2});
        f.key(Key::Up);
        f.key(Key::Enter);
        CHECK(combo.text() == "Medium");
        CHECK_FALSE(combo.isOpen());
        f.send(PointerAction::Move, {other, y});
        CHECK(combo.cursor() == wb::PlatformBackend::Cursor::IBeam);
        f.ctx.update(1);
        f.send(PointerAction::Down, {other, y});
        f.send(PointerAction::Up, {other, y});
        CHECK_FALSE(combo.isOpen());
        CHECK(combo.caret() == (d == kRtl ? 6u : 0u));
        // A touch hold on the arrow is not the text's.
        combo.setSelection(0, 0);
        f.send(PointerAction::Down, {edge, y}, PointerType::Touch);
        f.ctx.update(0.6);
        f.send(PointerAction::Up, {edge, y}, PointerType::Touch);
        CHECK(combo.selectedText().empty());
        CHECK_FALSE(f.bar());
    }
}

TEST_CASE("text field mirror: the edit bar stands over all of a selection in both directions") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.field("abcdefgh IJ klmnop");  // "abcdefgh JI klmnop": the ends of "abcdefgh IJ" are at 0 and 9
        const float x = leftOf(Align::Start, d, 18 * kCell);
        f.ctx.update(1);
        f.ptr(PointerAction::Down, x + kCell * 3, PointerType::Touch);
        f.ctx.update(0.6);
        f.ptr(PointerAction::Move, x + kCell * 9.8f, PointerType::Touch);
        f.ptr(PointerAction::Up, x + kCell * 9.8f, PointerType::Touch);
        REQUIRE(f.tf->selectedText() == bidiText("abcdefgh IJ"));
        REQUIRE(f.bar());
        CHECK(std::abs(f.bar()->bounds().center().x - (f.box().x + x + kCell * 5.5f)) < 1);
    }
}

TEST_CASE("text field mirror: the edit bar's buttons go from the start") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        f.field("abcd efgh");
        f.platform.clipboard = "z";
        int more = 0;
        auto& menu = f.win.overlay().add<wb::Menu>();
        menu.addAction("One", [&more] { ++more; });
        f.tf->setContextMenu(&menu);
        const float x = leftOf(Align::Start, d, 9 * kCell);
        const auto hold = [&] {
            f.tf->setSelection(0, 0);  // no handle in the way
            f.ctx.update(1);
            f.ptr(PointerAction::Down, x + kCell * 1.5f, PointerType::Touch);
            f.ctx.update(0.6);
            f.ptr(PointerAction::Up, x + kCell * 1.5f, PointerType::Touch);
            REQUIRE(f.tf->selectedText() == "abcd");
            REQUIRE(f.bar());
        };
        hold();
        EditBar& bar = *f.bar();
        REQUIRE(bar.items().size() == 5);
        for (std::size_t i = 0; i + 1 < 5; ++i) {
            const Rect a = bar.itemRect(i), b = bar.itemRect(i + 1);
            if (d == kRtl) CHECK(b.x + b.w + 1 == Approx(a.x));  // the line between is 1 wide
            else CHECK(a.x + a.w + 1 == Approx(b.x));
        }
        std::vector<float> lines, between;
        for (const Rect& r : f.filled(bar.theme().resolve("EditBar", "", {}, "separator").background))
            if (r.w == 1) lines.push_back(r.x);
        for (std::size_t i = 0; i + 1 < 5; ++i)
            between.push_back(std::min(bar.itemRect(i).x, bar.itemRect(i + 1).x) + bar.itemRect(d == kRtl ? i + 1 : i).w);
        REQUIRE(lines.size() == between.size());
        for (std::size_t i = 0; i < lines.size(); ++i) CHECK(lines[i] == Approx(between[i]));
        const float first = bar.itemRect(0).center().x, last = bar.itemRect(4).center().x;
        CHECK((d == kRtl) == (first > last));
        // The second button copies.
        const auto tap = [&](Vec2 p) {
            f.send(PointerAction::Down, p, PointerType::Touch);
            f.send(PointerAction::Up, p, PointerType::Touch);
        };
        tap(bar.itemRect(1).center());
        CHECK(f.platform.clipboard == "abcd");
        // More opens the menu at the corner where the bar starts.
        hold();
        const Rect was = f.bar()->bounds();
        tap(f.bar()->itemRect(4).center());
        REQUIRE(menu.isOpen());
        if (d == kRtl) CHECK(menu.bounds().x + menu.bounds().w == Approx(was.x + was.w));
        else CHECK(menu.bounds().x == Approx(was.x));
    }
}
