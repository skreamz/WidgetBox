// Dialogs, toasts, screens and the file dialog in a right-to-left layout: what the mirror test
// (test_mirror.cpp) does not compare. Which edge of a dialog a press takes and with which cursor, places that
// are the window's own, a switch of the direction under way, and the keys of the file dialog.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::Color;
using wb::Insets;
using wb::Key;
using wb::LayoutDirection;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::SlideFrom;
using wb::Vec2;
using Cursor = wb::PlatformBackend::Cursor;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
// Colours that only the part they are for has.
constexpr Color kTitle{31, 202, 41, 255}, kGrip{71, 11, 91, 255}, kAccent{41, 51, 191, 255}, kX{201, 11, 21, 255},
    kToastText{211, 201, 31, 255};
constexpr Insets kCard{24, 12, 8, 14}, kTitlePad{10, 2, 4, 6}, kToast{20, 10, 6, 8};
constexpr wb::TextureId kGripPicture{77};

LayoutDirection opposite(LayoutDirection d) { return d == kRtl ? kLtr : kRtl; }
// Glyphs do not fill their cells, so a text's place is told to within a unit.
bool near(Rect a, Rect b, float by = 0.02f) {
    return std::abs(a.x - b.x) <= by && std::abs(a.y - b.y) <= by && std::abs(a.w - b.w) <= by && std::abs(a.h - b.h) <= by;
}

struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    LayoutDirection dir;

    explicit Fixture(LayoutDirection d, wb::Size size = {800, 600}) : win(ctx.createWindow({.size = size})), dir(d) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"Dialog", "", {}, "card"}, {.padding = kCard});
        theme->rule({"Dialog", "", {}, "title"}, {.foreground = kTitle, .padding = kTitlePad});
        theme->rule({"Dialog", "", {}, "grip"}, {.foreground = kGrip});
        theme->rule({"Toast"}, {.foreground = kToastText, .padding = kToast});
        theme->rule({"Toast", "", {}, "accent"}, {.background = kAccent});
        theme->rule({"Toast", "", {}, "close"}, {.foreground = kX});
        theme->rule({"Toast", "", wb::WidgetState::Hovered, "close"}, {.foreground = kX});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    bool rtl() const { return dir == kRtl; }
    // A point or a place of the left-to-right window, reflected right to left.
    Vec2 at(Vec2 p) const { return rtl() ? Vec2{win.layoutSize().w - p.x, p.y} : p; }
    Rect at(Rect r) const { return wb::detail::mirrorIf(rtl(), {0, 0, win.layoutSize().w, 0}, r); }
    void pointer(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, 1, a == PointerAction::Down ? 1 : 0});
        ctx.update(0);
    }
    void click(Vec2 p) {
        ctx.update(1);
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void turn(LayoutDirection d) {
        dir = d;
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    // The vertices drawn in `c`, or with `t`, in layout units.
    std::vector<Vec2> points(std::optional<Color> c, wb::TextureId t = {}) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        std::vector<Vec2> out;
        for (const wb::DrawCmd& cmd : dl.commands)
            for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
                const wb::Vertex& v = dl.vertices[dl.indices[i]];
                if (c ? v.color == c->packABGR() : cmd.texture == t) out.push_back(v.pos);
            }
        return out;
    }
    Rect drawn(std::optional<Color> c, wb::TextureId t = {}) {
        const std::vector<Vec2> all = points(c, t);
        REQUIRE_FALSE(all.empty());
        const auto [l, r] = std::ranges::minmax(all, {}, &Vec2::x);
        const auto [u, d] = std::ranges::minmax(all, {}, &Vec2::y);
        return {l.x, u.y, r.x - l.x, d.y - u.y};
    }
    wb::Dialog& dialog(wb::Size card = {400, 240}) {
        auto& d = win.overlay().add<wb::Dialog>("Title");
        d.setMovable(true).setResizable(true).setCardSize(card);
        d.add<wb::Panel>().layout().preferred = wb::Size{60, 20};
        d.addButton("Cancel", 0);
        d.addButton("OK", 1, true);
        d.open();
        ctx.update(0);
        return d;
    }
};

Cursor turned(Cursor c) {
    return c == Cursor::ResizeNWSE ? Cursor::ResizeNESW : c == Cursor::ResizeNESW ? Cursor::ResizeNWSE : c;
}

}  // namespace

TEST_CASE("overlays mirror: a dialog's title, content and buttons start at its card's starting side") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        wb::Dialog& dialog = f.dialog();
        const Rect card = dialog.cardRect();
        CHECK(near(card, {200, 180, 400, 240}));
        const Rect title = f.at(f.drawn(kTitle));
        CHECK(std::abs(title.x - (200 + kCard.left + kTitlePad.left)) < 1);
        CHECK(near(f.at(dialog.children()[0]->bounds()), {200 + kCard.left, dialog.children()[0]->bounds().y, 400 - 32, 20}));
        const auto buttons = dialog.children()[1]->children();
        const Rect cancel = f.at(buttons[0]->bounds()), ok = f.at(buttons[1]->bounds());
        CHECK(ok.x + ok.w == Approx(600 - kCard.right));
        CHECK(cancel.x + cancel.w == Approx(ok.x - 8));
    }
}

TEST_CASE("overlays mirror: a dialog's title that does not fit shows the start of its paragraph") {
    const std::string hebrew = "\xD7\x90\xD7\x91\xD7\x92\xD7\x93";
    for (const LayoutDirection d : kBoth)
        for (const bool reads : {false, true}) {  // from the right
            CAPTURE(static_cast<int>(d));
            CAPTURE(reads);
            Fixture f(d);
            wb::Dialog& dialog = f.dialog({240, 200});
            std::string text;
            for (int i = 0; i < 20; ++i) text += reads ? hebrew + " " : "word ";
            dialog.setTitle(text + (reads ? hebrew : "end"));
            f.ctx.update(0);
            const Rect card = dialog.cardRect(), all = f.drawn(kTitle);
            const Insets pad = wb::detail::sided(kCard, f.rtl()), in = wb::detail::sided(kTitlePad, f.rtl());
            if (reads) CHECK(std::abs(all.x + all.w - (card.x + card.w - pad.right - in.right)) < 1);
            else CHECK(std::abs(all.x - (card.x + pad.left + in.left)) < 1);
            CHECK(all.w > card.w);
        }
}

TEST_CASE("overlays mirror: every point around a dialog's card has the reflected cursor") {
    Fixture l(kLtr), r(kRtl);
    wb::Dialog &dl = l.dialog(), &dr = r.dialog();
    const Rect c = dl.cardRect();
    REQUIRE(near(dr.cardRect(), c));
    int resizes = 0;
    for (float y = c.y - 8; y <= c.y + c.h + 8; y += 1.5f)
        for (float x = c.x - 8.25f; x <= c.x + c.w + 8; x += x < c.x + 40 || x > c.x + c.w - 40 ? 1.5f : 40.f) {
            if (y > c.y + 30 && y < c.y + c.h - 30 && std::fmod(y, 12.f) > 1.5f) continue;
            l.pointer(PointerAction::Move, {x, y});
            r.pointer(PointerAction::Move, r.at(Vec2{x, y}));
            const Cursor a = l.plat.cursor, b = r.plat.cursor;
            if (b != turned(a)) {
                CAPTURE(x);
                CAPTURE(y);
                CHECK(static_cast<int>(b) == static_cast<int>(turned(a)));
            }
            resizes += a != Cursor::Arrow;
        }
    CHECK(resizes > 500);
}

TEST_CASE("overlays mirror: a dialog's edges are resized where they are, and the title moves it with the pointer") {
    struct Grab {
        Vec2 from;      // of the card, from its left top corner
        Rect change;    // of the card's rect when the pointer moves by {-30, -20}
        Cursor cursor;  // with the press
    };
    const Vec2 by{-30, -20};
    const Grab grabs[] = {{{-3, 120}, {-30, 0, 30, 0}, Cursor::ResizeH},     {{403, 120}, {0, 0, -30, 0}, Cursor::ResizeH},
                          {{200, -3}, {0, -20, 0, 20}, Cursor::ResizeV},     {{200, 243}, {0, 0, 0, -20}, Cursor::ResizeV},
                          {{-3, -3}, {-30, -20, 30, 20}, Cursor::ResizeNWSE}, {{403, -3}, {0, -20, -30, 20}, Cursor::ResizeNESW},
                          {{-3, 243}, {-30, 0, 30, -20}, Cursor::ResizeNESW}, {{403, 243}, {0, 0, -30, -20}, Cursor::ResizeNWSE},
                          {{200, 14}, {-30, -20, 0, 0}, Cursor::Move}};
    for (const LayoutDirection d : kBoth)
        for (const PointerType type : {PointerType::Mouse, PointerType::Touch})
            for (const Grab& g : grabs) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(g.from.x);
                CAPTURE(g.from.y);
                Fixture f(d);
                wb::Dialog& dialog = f.dialog();
                const Rect c = dialog.cardRect();
                const Vec2 from = Vec2{c.x, c.y} + g.from;
                f.pointer(PointerAction::Down, from, type);
                if (type == PointerType::Mouse) CHECK(static_cast<int>(f.plat.cursor) == static_cast<int>(g.cursor));
                f.pointer(PointerAction::Move, from + by, type);
                f.pointer(PointerAction::Up, from + by, type);
                CHECK(near(dialog.cardRect(), {c.x + g.change.x, c.y + g.change.y, c.w + g.change.w, c.h + g.change.h}));
            }
}

TEST_CASE("overlays mirror: a dialog's grip is in the corner at its end, turned round") {
    Fixture l(kLtr), r(kRtl);
    wb::Dialog &dl = l.dialog(), &dr = r.dialog();
    const Rect c = dl.cardRect();
    // Its lines rise away from the corner: the points of one are the other's, reflected.
    std::vector<Vec2> a = l.points(kGrip), b = r.points(kGrip);
    REQUIRE_FALSE(a.empty());
    REQUIRE(a.size() == b.size());
    for (const Vec2 p : a) {
        const Vec2 want = r.at(p);
        CHECK(std::ranges::any_of(b, [&](Vec2 q) { return std::abs(q.x - want.x) < 0.02f && std::abs(q.y - want.y) < 0.02f; }));
    }
    CHECK(l.drawn(kGrip).x > c.x + c.w - 20);
    CHECK(r.drawn(kGrip).x + r.drawn(kGrip).w < c.x + 20);
    // It takes a press inside the card there: the corner follows the pointer.
    for (Fixture* f : {&l, &r}) {
        const Vec2 grip = f->at(Vec2{c.x + c.w - 4, c.y + c.h - 4});
        f->pointer(PointerAction::Down, grip);
        f->pointer(PointerAction::Move, f->at(Vec2{c.x + c.w + 16, c.y + c.h + 6}));
        f->pointer(PointerAction::Up, f->at(Vec2{c.x + c.w + 16, c.y + c.h + 6}));
    }
    CHECK(near(dl.cardRect(), {200, 180, 420, 250}));
    CHECK(near(dr.cardRect(), {180, 180, 420, 250}));
    // A theme's picture for it is turned too, as an arrow's is.
    wb::NineSlice picture;
    picture.texture = kGripPicture;
    picture.textureSize = {9, 9};
    for (Fixture* f : {&l, &r}) {
        (f == &l ? dl : dr).setSkin("grip", {}, wb::PartSkin{.mark = picture});
        f->ctx.update(0);
        const wb::DrawList& list = f->ctx.paintWindow(f->win);
        float at0 = 0, at1 = 0;
        for (const wb::DrawCmd& cmd : list.commands)
            for (std::uint32_t i = cmd.indexOffset; cmd.texture == kGripPicture && i < cmd.indexOffset + cmd.indexCount; ++i) {
                const wb::Vertex& v = list.vertices[list.indices[i]];
                (v.uv.x < 0.5f ? at0 : at1) = v.pos.x;
            }
        CHECK((at0 < at1) == (f == &l));
    }
}

TEST_CASE("overlays mirror: a dialog keeps its place when the direction changes, also in a drag") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        wb::Dialog& dialog = f.dialog();
        const Rect c = dialog.cardRect();
        const Vec2 title{c.x + 200, c.y + 14};
        f.pointer(PointerAction::Down, title);
        f.pointer(PointerAction::Move, title + Vec2{-90, 40});
        CHECK(near(dialog.cardRect(), {c.x - 90, c.y + 40, c.w, c.h}));
        f.turn(opposite(d));
        CHECK(near(dialog.cardRect(), {c.x - 90, c.y + 40, c.w, c.h}));  // where the user has it
        f.pointer(PointerAction::Move, title + Vec2{-70, 45});
        CHECK(near(dialog.cardRect(), {c.x - 70, c.y + 45, c.w, c.h}));  // still under the pointer
        f.pointer(PointerAction::Up, title + Vec2{-70, 45});
        const Rect moved = dialog.cardRect();
        // What is in it is as in a dialog that opened so.
        const Rect ok = dialog.children()[1]->children()[1]->bounds();
        if (f.rtl()) CHECK(ok.x == Approx(moved.x + kCard.right));
        else CHECK(ok.x + ok.w == Approx(moved.x + moved.w - kCard.right));
        // An edge that is held stays under the pointer as well.
        const Vec2 left{moved.x - 2, moved.y + 100};
        f.pointer(PointerAction::Down, left);
        f.pointer(PointerAction::Move, left + Vec2{-20, 0});
        f.turn(d);
        CHECK(near(dialog.cardRect(), {moved.x - 20, moved.y, moved.w + 20, moved.h}));
        f.pointer(PointerAction::Move, left + Vec2{-26, 0});
        f.pointer(PointerAction::Up, left + Vec2{-26, 0});
        CHECK(near(dialog.cardRect(), {moved.x - 26, moved.y, moved.w + 26, moved.h}));
    }
}

TEST_CASE("overlays mirror: toasts stand at the side that their placement names from the start") {
    const Insets inset{50, 20, 10, 30};  // the window's own sides, whatever the direction
    for (const LayoutDirection d : kBoth)
        for (const Align across : {Align::Start, Align::Center, Align::End, Align::Fill})
            for (const Align down : {Align::Start, Align::Center, Align::End}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(static_cast<int>(across));
                CAPTURE(static_cast<int>(down));
                Fixture f(d);
                wb::setToastPlacement(f.win, {.horizontal = across, .vertical = down, .inset = inset});
                wb::Toast& first = wb::notify(f.win, "one", {.seconds = 0});
                wb::Toast& second = wb::notify(f.win, "two", {.seconds = 0});
                f.ctx.update(0);
                const Align side = wb::detail::sided(across == Align::Fill ? Align::End : across, f.rtl());
                const float x = side == Align::Start ? 50.f : side == Align::End ? 800.f - 10 - 360 : 50.f + (740 - 360) * 0.5f;
                CHECK(first.bounds().x == Approx(x));
                CHECK(second.bounds().x == Approx(x));
                CHECK((second.bounds().y < first.bounds().y) == (down == Align::Start));
                // Those that show move with the direction.
                f.turn(opposite(d));
                const Align other = wb::detail::sided(side, true);
                CHECK(first.bounds().x ==
                      Approx(other == Align::Start ? 50.f : other == Align::End ? 430.f : 50.f + (740 - 360) * 0.5f));
            }
    // The default is the bottom corner at the end.
    Fixture f(kRtl);
    wb::Toast& t = wb::notify(f.win, "Saved");
    f.ctx.update(0);
    CHECK(near(t.bounds(), {16, 600 - 16 - t.bounds().h, 360, t.bounds().h}));
}

TEST_CASE("overlays mirror: a toast's bar is at its start, its action and x at its end") {
    Rect bar, text, x, action;
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d);
        int undone = 0, closed = 0;
        wb::Toast& t = wb::notify(f.win, "Moved", {.seconds = 0, .actionText = "Undo", .action = [&undone] { ++undone; }});
        t.onClosed([&closed] { ++closed; });
        f.ctx.update(0);
        const Rect b = f.at(t.bounds());
        if (d == kLtr) {
            bar = f.drawn(kAccent), text = f.drawn(kToastText), x = f.drawn(kX), action = t.children()[0]->bounds();
            CHECK(std::abs(text.x - (b.x + kToast.left + 3 + 8)) < 1);
            CHECK(bar.x == Approx(b.x + kToast.left));
            CHECK(x.center().x == Approx(b.x + b.w - kToast.right - 8));
            CHECK(action.x + action.w == Approx(b.x + b.w - kToast.right - 16 - 8));
        } else {
            CHECK(near(f.at(f.drawn(kAccent)), bar));
            CHECK(near(f.at(f.drawn(kToastText)), text, 1));  // glyphs stand on whole units
            CHECK(near(f.at(f.drawn(kX)), x));
            CHECK(near(f.at(t.children()[0]->bounds()), action));
        }
        // A press on the x that a switch takes away from under the pointer closes nothing.
        f.pointer(PointerAction::Down, f.at(x.center()));
        const Vec2 held = f.at(x.center());
        f.turn(opposite(d));
        f.pointer(PointerAction::Up, held);
        CHECK(closed == 0);
        f.turn(d);
        f.click(f.at(Vec2{b.x + 100, b.center().y}));
        CHECK(closed == 0);
        f.click(f.at(action.center()));
        CHECK(undone == 1);
        CHECK(closed == 1);
        wb::Toast& again = wb::notify(f.win, "Again", {.seconds = 0});
        int gone = 0;
        again.onClosed([&gone] { ++gone; });
        f.ctx.update(0);
        const Rect a = f.at(again.bounds());
        f.click(f.at(Vec2{a.x + kToast.left + 4, a.y + 18}));
        CHECK(gone == 0);
        f.click(f.at(Vec2{a.x + a.w - kToast.right - 8, a.y + 18}));
        CHECK(gone == 1);
    }
}

namespace {

struct Screens : Fixture {
    wb::ScreenStack& stack;
    wb::Column& first;
    explicit Screens(LayoutDirection d) : Fixture(d), stack(win.root().add<wb::ScreenStack>()), first(stack.push<wb::Column>()) {
        first.add<wb::Button>("first");
        ctx.update(0);
    }
    wb::ScreenTransition slide(SlideFrom from) const {
        return {.kind = wb::ScreenTransition::Kind::Slide, .seconds = 1, .ease = wb::Ease::Linear, .from = from};
    }
};

}  // namespace

TEST_CASE("overlays mirror: what leaves with an animation is drawn as it was laid out when the direction changes") {
    // An exit that moves nothing: what is drawn stays where it is until it ends.
    auto still = std::make_shared<wb::Animation>();
    still->name = "still";
    still->tracks.push_back({.property = wb::AnimProperty::TranslateY, .duration = 0.4f,
                             .keys = {wb::AnimationKey{.at = 0, .value = 0.f}, wb::AnimationKey{.at = 1, .value = 0.f}}});
    for (const LayoutDirection d : kBoth)
        for (const bool atOnce : {false, true})  // turned in the update that closes it, or in one after
            for (const char* what : {"dialog", "toast", "menu", "popup"}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(atOnce);
                CAPTURE(std::string(what));
                Fixture f(d);
                auto theme = std::make_shared<wb::Theme>(f.ctx.theme());
                for (const char* type : {"Dialog", "Toast", "Menu", "Popup"}) theme->rule({type}, {.onDisappear = still});
                theme->rule({"MenuItem"}, {.foreground = kTitle});
                theme->rule({"MenuItem", "", {}, "arrow"}, {.foreground = kGrip});
                theme->rule({"Label"}, {.foreground = kTitle});
                f.ctx.setTheme(theme);
                auto& at = f.win.root().add<wb::Canvas>();
                wb::Widget* w = nullptr;
                std::function<void()> close, open;
                std::vector<Color> colors{kTitle};
                const std::string_view kind = what;
                if (kind == "dialog") {
                    auto& dlg = f.dialog();
                    w = &dlg;
                    close = [&dlg] { dlg.close(0); };
                    open = [&dlg] { dlg.open(); };
                    colors.push_back(kGrip);
                } else if (kind == "toast") {
                    auto& t = wb::notify(f.win, "Saved", {.seconds = 0, .actionText = "Undo", .action = [] {}, .closable = true});
                    w = &t;
                    close = [&t] { t.close(); };
                    colors = {kToastText, kX, kAccent};
                } else if (kind == "menu") {
                    auto& m = f.win.overlay().add<wb::Menu>();
                    m.addAction("Leaf, longer than the other", [] {});
                    m.addSubmenu("More").addAction("Other", [] {});
                    m.showAt(at, {300, 200});
                    w = &m;
                    close = [&m] { m.close(); };
                    open = [&m, &at] { m.showAt(at, {300, 200}); };
                    colors.push_back(kGrip);
                } else {
                    auto& p = f.win.overlay().add<wb::Popup>();
                    auto& row = p.add<wb::Row>();
                    row.add<wb::Label>("one").layout().preferred.w = 80;
                    row.add<wb::Label>("three");
                    p.openAt(at, {300, 200});
                    w = &p;
                    close = [&p] { p.close(); };
                    open = [&p, &at] { p.openAt(at, {300, 200}); };
                }
                f.ctx.update(0);
                f.ctx.update(1);
                std::vector<Rect> before;
                for (const Color& c : colors) before.push_back(f.drawn(c));
                close();
                if (!atOnce) f.ctx.update(0.05);
                f.ctx.setLayoutDirection(opposite(d));
                f.ctx.update(0.05);
                REQUIRE(w->exiting());
                for (std::size_t i = 0; i < colors.size(); ++i) {
                    CAPTURE(i);
                    CHECK(near(f.drawn(colors[i]), before[i]));
                }
                if (!open) continue;
                // Opened again before it has gone, it is laid out the new way.
                open();
                f.ctx.update(0);
                f.ctx.update(0);
                CHECK_FALSE(w->exiting());
                CHECK(w->layoutDirection() == opposite(d));
                const Rect now = f.drawn(kTitle);
                f.ctx.setTheme(std::make_shared<wb::Theme>(*theme));  // all laid out anew
                f.ctx.update(0);
                CHECK(near(f.drawn(kTitle), now));
            }
}

TEST_CASE("overlays mirror: a screen slides in from the side that is named, and out towards it") {
    CHECK(wb::ScreenTransition{}.from == SlideFrom::End);
    // The values that were there keep their numbers.
    CHECK(static_cast<int>(SlideFrom::Right) == 0);
    CHECK(static_cast<int>(SlideFrom::Bottom) == 3);
    CHECK(static_cast<int>(SlideFrom::Start) == 4);
    CHECK(static_cast<int>(SlideFrom::End) == 5);
    struct Side {
        SlideFrom from;
        Vec2 ltr, rtl;  // where the screen is half way, in halves of the stack
    };
    const Side sides[] = {{SlideFrom::Right, {1, 0}, {1, 0}},   {SlideFrom::Left, {-1, 0}, {-1, 0}},
                          {SlideFrom::Top, {0, -1}, {0, -1}},   {SlideFrom::Bottom, {0, 1}, {0, 1}},
                          {SlideFrom::Start, {-1, 0}, {1, 0}}, {SlideFrom::End, {1, 0}, {-1, 0}}};
    for (const LayoutDirection d : kBoth)
        for (const Side& side : sides) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(side.from));
            Screens f(d);
            f.stack.setTransition(f.slide(side.from));
            const Vec2 want = d == kRtl ? side.rtl : side.ltr;
            auto& screen = f.stack.push<wb::Column>();
            f.ctx.update(0);
            f.ctx.update(0.5);
            Vec2 now = screen.renderTransform().translate;
            CHECK(now.x == Approx(want.x * 400));
            CHECK(now.y == Approx(want.y * 300));
            f.ctx.update(1);
            f.ctx.update(0);
            CHECK(screen.renderTransform().translate == Vec2{});
            f.stack.pop();
            f.ctx.update(0);
            f.ctx.update(0.5);
            now = screen.renderTransform().translate;
            CHECK(now.x == Approx(want.x * 400));
            CHECK(now.y == Approx(want.y * 300));
        }
}

TEST_CASE("overlays mirror: a screen on its way when the direction changes is at rest at once") {
    for (const LayoutDirection d : kBoth)
        for (const SlideFrom from : {SlideFrom::End, SlideFrom::Start, SlideFrom::Left, SlideFrom::Top})
            for (const bool translucent : {false, true}) {
                CAPTURE(static_cast<int>(d));
                CAPTURE(static_cast<int>(from));
                CAPTURE(translucent);
                Screens f(d);
                auto& screen = f.stack.pushWith<wb::Column>({.coversBelow = !translucent, .enter = f.slide(from), .exit = f.slide(from)});
                screen.add<wb::Button>("over it");
                bool gone = false;
                screen.destroyed.connect([&gone] { gone = true; });
                f.ctx.update(0);
                f.ctx.update(0.4);
                CHECK(screen.renderTransform().translate != Vec2{});
                f.turn(opposite(d));
                CHECK(screen.renderTransform().translate == Vec2{});
                CHECK(screen.opacity() == 1);
                CHECK(f.first.visible() == translucent);
                f.ctx.update(2);
                CHECK(screen.renderTransform().translate == Vec2{});
                f.stack.pop();
                f.ctx.update(0);
                f.ctx.update(0.4);
                CHECK_FALSE(gone);
                f.turn(d);
                f.ctx.update(0);
                CHECK(gone);
                CHECK(f.first.visible());
                CHECK(f.first.renderTransform().translate == Vec2{});
                CHECK(f.stack.depth() == 1);
            }
}

TEST_CASE("overlays mirror: a change of direction ends no fade, and no slide whose stack keeps its own") {
    for (const bool fades : {true, false}) {
        CAPTURE(fades);
        Screens f(kLtr);
        if (!fades) f.stack.setLayoutDirection(kLtr);
        wb::ScreenTransition t = f.slide(SlideFrom::End);
        if (fades) t.kind = wb::ScreenTransition::Kind::Fade;
        f.stack.setTransition(t);
        auto& screen = f.stack.push<wb::Column>();
        f.ctx.update(0);
        f.ctx.update(0.5);
        f.turn(kRtl);
        CHECK(screen.opacity() == Approx(0.5f));
        CHECK(screen.renderTransform().translate.x == Approx(fades ? 0 : 400));
        f.ctx.update(1);
        f.ctx.update(0);
        CHECK(screen.opacity() == 1);
        CHECK_FALSE(f.first.visible());
    }
}

TEST_CASE("overlays mirror: a slide that starts before the first layout runs") {
    Fixture f(kRtl);
    auto& stack = f.win.root().add<wb::ScreenStack>();
    stack.push<wb::Column>();
    stack.setTransition({.kind = wb::ScreenTransition::Kind::Slide, .seconds = 1, .ease = wb::Ease::Linear});
    auto& screen = stack.push<wb::Column>();
    f.ctx.update(0);
    f.ctx.update(0.5);
    CHECK(screen.renderTransform().translate.x == Approx(-400));
}

TEST_CASE("overlays mirror: the file dialog's places, buttons and path") {
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addDirectory("/home/u/art").addFile("/home/u/notes.txt", 12).addFile("/home/u/12-30.txt", 1);
    fs->setPlaces({{"Home", "/home/u", wb::PlaceKind::Home}});
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d, {1000, 700});
        auto& dialog = f.win.overlay().add<wb::FileDialog>(fs, wb::FileDialogOptions{});
        dialog.open();
        f.ctx.update(0);
        f.ctx.update(0);
        const Rect card = f.at(dialog.cardRect());
        CHECK(f.at(dialog.placesView().bounds()).x == Approx(card.x + kCard.left));
        const Rect table = f.at(dialog.table().bounds());
        CHECK(table.x + table.w == Approx(card.x + card.w - kCard.right));
        const auto bar = dialog.children()[0]->children();
        CHECK(static_cast<wb::Button&>(*bar[0]).text() == "Back");
        CHECK(f.at(bar[0]->bounds()).x == Approx(card.x + kCard.left));
        CHECK(f.at(bar[1]->bounds()).x > f.at(bar[0]->bounds()).x);
        // A path and the names keep their own order, whichever side they stand at.
        CHECK(dialog.pathField().text() == "/home/u");
        CHECK(dialog.pathField().textDirection() == wb::TextDirection::LeftToRight);
        CHECK(dialog.entries().size() == 3);
    }
}

TEST_CASE("overlays mirror: Alt and the arrow towards the start go back in the file dialog") {
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addDirectory("/home/u/art");
    fs->setPlaces({{"Home", "/home/u", wb::PlaceKind::Home}});
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Fixture f(d, {1000, 700});
        auto& dialog = f.win.overlay().add<wb::FileDialog>(fs, wb::FileDialogOptions{});
        dialog.open();
        f.ctx.update(0);
        dialog.navigate("/home/u/art");
        f.ctx.update(0);
        const Key back = f.rtl() ? Key::Right : Key::Left, forward = f.rtl() ? Key::Left : Key::Right;
        f.key(forward, {.alt = true});
        CHECK(dialog.directory() == "/home/u/art");  // nothing to go to
        f.key(back, {.alt = true});
        CHECK(dialog.directory() == "/home/u");
        f.key(back, {.alt = true});
        CHECK(dialog.directory() == "/home/u");
        f.key(forward, {.alt = true});
        CHECK(dialog.directory() == "/home/u/art");
        // It goes by the direction in force.
        f.turn(opposite(d));
        f.key(forward, {.alt = true});
        CHECK(dialog.directory() == "/home/u");
    }
}
