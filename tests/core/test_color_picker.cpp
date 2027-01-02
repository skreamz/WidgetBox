// Colours: HSV and hex helpers, ColorPicker (area, strips, fields, hex, previews) and ColorButton.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ColorButton;
using wb::ColorF;
using wb::ColorPicker;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;

// Every descendant of w (depth first, in child order) that is a T.
template <class T>
void collect(wb::Widget& w, std::vector<T*>& out) {
    for (auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

// The picker's channel fields, in order (three colour channels, alpha, intensity).
std::vector<wb::NumberField*> fields(ColorPicker& p) { return all<wb::NumberField>(p); }

// The picker's hex field: its one plain TextField.
wb::TextField* hexField(ColorPicker& p) {
    for (wb::TextField* t : all<wb::TextField>(p))
        if (t->typeName() == "TextField") return t;
    return nullptr;
}

wb::Widget* byType(wb::Widget& root, std::string_view type, std::string_view tag = {}) {
    for (wb::Widget* w : all<wb::Widget>(root))
        if (w->typeName() == type && (tag.empty() || w->tag() == tag)) return w;
    return nullptr;
}

wb::Widget* byLabel(wb::Widget& root, std::string_view label) {
    for (wb::Widget* w : all<wb::Widget>(root))
        if (w->label() == label) return w;
    return nullptr;
}

std::vector<wb::Popup*> openPopups(wb::Window& w) {
    std::vector<wb::Popup*> out;
    for (auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) out.push_back(p);
    return out;
}

bool near(ColorF a, ColorF b, float eps = 1e-3f) {
    return std::fabs(a.r - b.r) <= eps && std::fabs(a.g - b.g) <= eps && std::fabs(a.b - b.b) <= eps &&
           std::fabs(a.a - b.a) <= eps;
}

// What a picker's or a button's session signals emitted.
struct Rec {
    int begun = 0;
    std::vector<ColorF> colors;
    std::vector<bool> ended;
    template <class W>
    void attach(W& w) {
        w.onEditBegun([this] { ++begun; })
            .onColorChanged([this](ColorF c) { colors.push_back(c); })
            .onEditEnded([this](bool c) { ended.push_back(c); });
    }
    bool silent() const { return begun == 0 && colors.empty() && ended.empty(); }
};

// The order of a picker's session signals: B (begun), C (changed), E or e (ended committed or not).
struct Log {
    std::string s;
    void attach(ColorPicker& p) {
        p.onEditBegun([this] { s += 'B'; })
            .onColorChanged([this](ColorF) { s += 'C'; })
            .onEditEnded([this](bool c) { s += c ? 'E' : 'e'; });
    }
};

struct Base {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    explicit Base(wb::Size size) : win(ctx.createWindow({.size = size})) { ctx.setPlatform(&platform); }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p);
        ptr(PointerAction::Up, p);
        ctx.update(1);  // past the double-click interval
    }
    // Replaces a text field's text by typing, then presses Enter.
    void enter(wb::TextField& t, std::string s) {
        t.focus();
        ctx.update(0);
        t.selectAll();
        type(std::move(s));
        key(Key::Enter);
    }
};

// A ColorPicker at the window's top-left.
struct PickerFixture : Base {
    ColorPicker& picker;
    Rec rec;
    PickerFixture() : Base({420, 640}), picker(win.root().add<ColorPicker>()) {
        picker.layout().crossAlign = wb::Align::Start;
        rec.attach(picker);
        ctx.update(0);
    }
};

// A ColorButton above a Button, at the window's top-left.
struct ButtonFixture : Base {
    wb::Column& col;
    ColorButton& cb;
    wb::Button& other;
    int otherClicks = 0;
    Rec rec;
    explicit ButtonFixture(wb::Size size = {500, 700})
        : Base(size), col(win.root().add<wb::Column>()), cb(col.add<ColorButton>(ColorF{1, 0, 0, 1})),
          other(col.add<wb::Button>("other")) {
        cb.layout().crossAlign = wb::Align::Start;
        other.layout().crossAlign = wb::Align::Start;
        if (size.h > 600) other.layout().margin.top = size.h - 100;  // below the open popup
        other.onClick([this] { ++otherClicks; });
        rec.attach(cb);
        ctx.update(0);
    }
    void openByClick() {
        click(cb.bounds().center());
        REQUIRE(cb.isOpen());
        REQUIRE(cb.picker());
    }
    // A press and release on the picker's hue strip at fraction t of its width (hue t * 360).
    void changeHue(float t = 0.5f) {
        const wb::Rect h = cb.picker()->hueRect();
        click({h.x + h.w * t, h.center().y});
    }
};

bool hasColor(const wb::DrawList& dl, wb::Color c) {
    for (const wb::Vertex& v : dl.vertices)
        if (v.color == c.packABGR()) return true;
    return false;
}

}  // namespace

TEST_CASE("ColorF converts from and to Color") {
    CHECK(ColorF::from(wb::Color{255, 0, 51, 204}) == ColorF{1, 0, 0.2f, 0.8f});
    CHECK(ColorF{1, 0.5f, 0, 1}.toColor() == wb::Color{255, 128, 0, 255});
    CHECK(ColorF{4, -1, 0.25f, 2}.toColor() == wb::Color{255, 0, 64, 255});
}

TEST_CASE("toHsv and fromHsv round-trip the primaries and greys") {
    const wb::Hsv red = wb::toHsv({1, 0, 0, 1});
    CHECK(red.h == doctest::Approx(0));
    CHECK(red.s == doctest::Approx(1));
    CHECK(red.v == doctest::Approx(1));
    CHECK(wb::toHsv({0, 1, 0, 1}).h == doctest::Approx(120));
    CHECK(wb::toHsv({0, 0, 1, 1}).h == doctest::Approx(240));
    const wb::Hsv grey = wb::toHsv({0.5f, 0.5f, 0.5f, 1});
    CHECK(grey.s == 0);
    CHECK(grey.v == doctest::Approx(0.5));
    CHECK(near(wb::fromHsv({60, 1, 1}, 0.5f), {1, 1, 0, 0.5f}));
    CHECK(near(wb::fromHsv({360, 1, 1}), {1, 0, 0, 1}));
    int bad = 0;
    for (int r = 0; r <= 16; ++r)
        for (int g = 0; g <= 16; ++g)
            for (int b = 0; b <= 16; ++b) {
                auto ch = [](int i) { return static_cast<float>(std::lround(i * 255.0 / 16)) / 255.f; };
                const ColorF c{ch(r), ch(g), ch(b), 1};
                const wb::Hsv h = wb::toHsv(c);
                CHECK(h.h >= 0);
                CHECK(h.h < 360);
                if (!near(wb::fromHsv(h), c, 1.f / 255)) ++bad;
            }
    CHECK(bad == 0);
}

TEST_CASE("parseHexColor reads every form and formatHexColor writes upper case") {
    auto f80 = wb::parseHexColor("#f80");
    REQUIRE(f80);
    CHECK(near(*f80, {1, 0.533f, 0, 1}));
    auto withAlpha = wb::parseHexColor("336699cc");
    REQUIRE(withAlpha);
    CHECK(near(*withAlpha, {0.2f, 0.4f, 0.6f, 0.8f}));
    auto rgba = wb::parseHexColor("#F80c");
    REQUIRE(rgba);
    CHECK(rgba->a == doctest::Approx(0.8));
    auto six = wb::parseHexColor("#FF8000");
    REQUIRE(six);
    CHECK(near(*six, {1, 128.f / 255, 0, 1}));
    CHECK_FALSE(wb::parseHexColor("#12345"));
    CHECK_FALSE(wb::parseHexColor(""));
    CHECK_FALSE(wb::parseHexColor("#"));
    CHECK_FALSE(wb::parseHexColor("#12g"));
    CHECK_FALSE(wb::parseHexColor("##123"));
    CHECK(wb::formatHexColor({1, 0.5f, 0, 1}, false) == "#FF8000");
    CHECK(wb::formatHexColor({1, 0.5f, 0, 0.8f}, true) == "#FF8000CC");
    CHECK(wb::formatHexColor({2, -1, 0.2f, 1}, false) == "#FF0033");
}

TEST_CASE("a ColorPicker is a Generic widget with a preview and checker parts") {
    PickerFixture f;
    CHECK(f.picker.typeName() == "ColorPicker");
    CHECK(f.picker.role() == wb::Role::Generic);
    CHECK(f.picker.alphaEnabled());
    CHECK_FALSE(f.picker.hdr());
    CHECK(f.picker.color() == ColorF{0, 0, 0, 1});
    REQUIRE(byType(f.picker, "ColorArea"));
    REQUIRE(byType(f.picker, "ColorStrip", "hue"));
    REQUIRE(byType(f.picker, "ColorStrip", "alpha"));
    CHECK(byType(f.picker, "ColorArea")->focusable());
    CHECK(f.picker.areaRect().w > 100);
    CHECK(f.picker.hueRect().h > 0);
    CHECK(f.picker.alphaRect().h > 0);
    f.picker.setColor({1, 0.5f, 0, 1});
    f.ctx.update(0);
    CHECK(f.rec.silent());
    REQUIRE(hexField(f.picker));
    CHECK(hexField(f.picker)->text() == "#FF8000FF");
    CHECK(hexField(f.picker)->textDirection() == wb::TextDirection::LeftToRight);
    f.picker.setAlphaEnabled(false);
    f.ctx.update(0);
    CHECK(hexField(f.picker)->text() == "#FF8000");
    CHECK(f.picker.alphaRect().w == 0);
}

TEST_CASE("a press in the area sets saturation and value and drags as one session") {
    PickerFixture f;
    f.picker.setColor({0.5f, 0.25f, 0.25f, 1});  // hue 0
    f.ctx.update(0);
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + a.w - 0.25f, a.y + 0.25f});
    CHECK(f.rec.begun == 1);
    CHECK(near(f.picker.color(), {1, 0, 0, 1}, 0.01f));
    f.ptr(PointerAction::Move, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    f.ptr(PointerAction::Move, {a.x - 30, a.y + a.h + 30});  // past the corner: captured, clamped
    CHECK(f.picker.color() == ColorF{0, 0, 0, 1});
    CHECK(f.rec.ended.empty());
    f.ptr(PointerAction::Up, {a.x - 30, a.y + a.h + 30});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    REQUIRE(f.rec.colors.size() >= 2);
    CHECK(f.rec.colors.back() == f.picker.color());
}

TEST_CASE("dragging the value to zero keeps the hue") {
    PickerFixture f;
    f.picker.setColor(wb::fromHsv({120, 1, 1}));
    f.ctx.update(0);
    CHECK(f.picker.hue() == doctest::Approx(120));
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    f.ptr(PointerAction::Move, {a.x + a.w * 0.5f, a.y + a.h + 20});  // value 0: black
    CHECK(f.picker.color() == ColorF{0, 0, 0, 1});
    CHECK(f.picker.hue() == doctest::Approx(120));
    f.ptr(PointerAction::Move, {a.x + a.w + 20, a.y - 20});  // back to full saturation and value
    f.ptr(PointerAction::Up, {a.x + a.w + 20, a.y - 20});
    CHECK(near(f.picker.color(), {0, 1, 0, 1}));
    CHECK(f.picker.hue() == doctest::Approx(120));
    // setColor with a grey keeps the hue too.
    f.picker.setColor({0.3f, 0.3f, 0.3f, 1});
    CHECK(f.picker.hue() == doctest::Approx(120));
}

TEST_CASE("the hue strip and the alpha strip set hue and alpha") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    const wb::Rect h = f.picker.hueRect();
    f.ptr(PointerAction::Down, h.center());
    CHECK(f.picker.hue() == doctest::Approx(180).epsilon(0.02));
    CHECK(near(f.picker.color(), {0, 1, 1, 1}, 0.05f));
    f.ptr(PointerAction::Move, {h.x - 50, h.center().y});  // captured, clamped to 0
    CHECK(f.picker.hue() == doctest::Approx(0));
    f.ptr(PointerAction::Up, {h.x - 50, h.center().y});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    const wb::Rect al = f.picker.alphaRect();
    f.ptr(PointerAction::Down, {al.x + al.w * 0.25f, al.center().y});
    f.ptr(PointerAction::Up, {al.x + al.w * 0.25f, al.center().y});
    CHECK(f.picker.color().a == doctest::Approx(0.25).epsilon(0.03));
    CHECK(f.picker.color().r == doctest::Approx(1));
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended == std::vector<bool>{true, true});
}

TEST_CASE("the colour area and strips move with the arrow keys") {
    PickerFixture f;
    f.picker.setColor(wb::fromHsv({0, 0.5f, 0.5f}));
    f.ctx.update(0);
    wb::Widget* area = byType(f.picker, "ColorArea");
    REQUIRE(area);
    area->focus();
    f.ctx.update(0);
    REQUIRE(area->hasFocus());
    f.key(Key::Right);
    CHECK(wb::toHsv(f.picker.color()).s == doctest::Approx(0.51).epsilon(1e-3));
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.key(Key::Right, {.shift = true});
    CHECK(wb::toHsv(f.picker.color()).s == doctest::Approx(0.61).epsilon(1e-3));
    f.key(Key::Up);
    CHECK(wb::toHsv(f.picker.color()).v == doctest::Approx(0.51).epsilon(1e-3));
    f.key(Key::Down, {.shift = true});
    CHECK(wb::toHsv(f.picker.color()).v == doctest::Approx(0.41).epsilon(1e-3));
    f.key(Key::Left);
    CHECK(wb::toHsv(f.picker.color()).s == doctest::Approx(0.60).epsilon(1e-3));
    CHECK(f.rec.begun == 5);
    CHECK(f.rec.ended.size() == 5);
    // At the edge a press changes nothing and opens no session.
    f.picker.setColor(wb::fromHsv({0, 1, 0.5f}));
    f.key(Key::Right);
    CHECK(f.rec.begun == 5);
    // The hue strip: 1 a press, 10 with Shift.
    wb::Widget* hue = byType(f.picker, "ColorStrip", "hue");
    REQUIRE(hue);
    hue->focus();
    f.ctx.update(0);
    f.key(Key::Right);
    CHECK(f.picker.hue() == doctest::Approx(1));
    f.key(Key::Right, {.shift = true});
    CHECK(f.picker.hue() == doctest::Approx(11));
    CHECK(f.rec.begun == 7);
    // The alpha strip: 0.01 a press, 0.1 with Shift.
    wb::Widget* alpha = byType(f.picker, "ColorStrip", "alpha");
    REQUIRE(alpha);
    alpha->focus();
    f.ctx.update(0);
    f.key(Key::Left);
    CHECK(f.picker.color().a == doctest::Approx(0.99));
    f.key(Key::Left, {.shift = true});
    CHECK(f.picker.color().a == doctest::Approx(0.89));
    CHECK(f.rec.begun == 9);
    CHECK(f.rec.ended.size() == 9);
}

TEST_CASE("typing a hex value applies it as one session and a bad one reverts") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    wb::TextField* hex = hexField(f.picker);
    REQUIRE(hex);
    f.enter(*hex, "#00ff00");
    CHECK(f.picker.color() == ColorF{0, 1, 0, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.colors == std::vector<ColorF>{{0, 1, 0, 1}});
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(hex->text() == "#00FF00FF");
    // A bad entry reverts and emits nothing.
    f.enter(*hex, "zzz");
    CHECK(hex->text() == "#00FF00FF");
    CHECK(f.picker.color() == ColorF{0, 1, 0, 1});
    CHECK(f.rec.begun == 1);
    // The same colour again emits nothing.
    f.enter(*hex, "0f0");
    CHECK(f.rec.begun == 1);
    // An alpha entry sets alpha.
    f.enter(*hex, "#0000FF80");
    CHECK(near(f.picker.color(), {0, 0, 1, 128.f / 255}));
    CHECK(f.rec.begun == 2);
    // Blur commits too.
    hex->focus();
    f.ctx.update(0);
    hex->selectAll();
    f.type("#FFFFFF");
    wb::Widget* area = byType(f.picker, "ColorArea");
    area->focus();
    f.ctx.update(0);
    CHECK(near(f.picker.color(), {1, 1, 1, 128.f / 255}));
    CHECK(f.rec.begun == 3);
    CHECK(f.rec.ended.size() == 3);
}

TEST_CASE("the RGB fields edit the channels and HSV mode shows H S V") {
    PickerFixture f;
    f.picker.setColor({0, 0, 0, 1});
    f.ctx.update(0);
    auto nf = fields(f.picker);
    REQUIRE(nf.size() >= 4);
    auto labels = all<wb::DragLabel>(f.picker);
    REQUIRE(labels.size() >= 4);
    CHECK(labels[0]->text() == "R");
    CHECK(labels[1]->text() == "G");
    CHECK(labels[2]->text() == "B");
    CHECK(labels[3]->text() == "A");
    for (int i = 0; i < 4; ++i) {
        CHECK(nf[static_cast<std::size_t>(i)]->prefix().empty());
        CHECK(labels[static_cast<std::size_t>(i)]->target() == nf[static_cast<std::size_t>(i)]);
    }
    f.enter(*nf[0], "255");
    CHECK(f.picker.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.enter(*nf[2], "51");
    CHECK(f.picker.color() == ColorF{1, 0, 0.2f, 1});
    f.enter(*nf[3], "50");
    CHECK(f.picker.color().a == doctest::Approx(0.5));
    CHECK(f.rec.begun == 3);
    CHECK(hexField(f.picker)->text() == "#FF003380");
    // Switch the mode Dropdown to HSV from the keyboard.
    auto drops = all<wb::Dropdown>(f.picker);
    REQUIRE(drops.size() == 1);
    CHECK(drops[0]->items() == std::vector<std::string>{"RGB", "HSV"});
    drops[0]->focus();
    f.ctx.update(0);
    f.key(Key::Enter);
    REQUIRE(drops[0]->isOpen());
    f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(drops[0]->selected() == 1u);
    f.ctx.update(0);
    CHECK(labels[0]->text() == "H");
    CHECK(labels[1]->text() == "S");
    CHECK(labels[2]->text() == "V");
    CHECK(nf[0]->prefix().empty());
    CHECK(nf[0]->value() == doctest::Approx(348).epsilon(0.002));
    CHECK(nf[1]->value() == doctest::Approx(100));
    CHECK(nf[2]->value() == doctest::Approx(100));
    CHECK(f.rec.begun == 3);  // switching the mode is not an edit
    f.enter(*nf[2], "50");
    CHECK(near(f.picker.color(), {0.5f, 0, 0.1f, 0.5f}, 0.002f));
    CHECK(f.rec.begun == 4);
}

TEST_CASE("HDR keeps components above one through the intensity field") {
    PickerFixture f;
    f.picker.setHdr(true);
    CHECK(f.picker.hdr());
    f.picker.setColor({4, 2, 1, 1});
    f.ctx.update(0);
    CHECK(f.picker.color() == ColorF{4, 2, 1, 1});
    auto nf = fields(f.picker);
    REQUIRE(nf.size() == 5);
    wb::NumberField* intensity = nf[4];
    CHECK(intensity->parent()->visible());
    CHECK(intensity->value() == doctest::Approx(2));
    // The area and fields show the base colour {1, 0.5, 0.25}.
    CHECK(nf[0]->value() == doctest::Approx(255));
    CHECK(nf[1]->value() == doctest::Approx(128));
    CHECK(nf[2]->value() == doctest::Approx(64));
    f.enter(*intensity, "3");
    CHECK(near(f.picker.color(), {8, 4, 2, 1}));
    CHECK(f.rec.begun == 1);
    // The base colour edits keep the intensity.
    f.enter(*nf[1], "0");
    CHECK(near(f.picker.color(), {8, 0, 2, 1}));
    // Without HDR the intensity field hides and a colour is clamped to one.
    f.picker.setHdr(false);
    f.ctx.update(0);
    CHECK_FALSE(intensity->parent()->visible());
    f.picker.setColor({4, 2, 1, 1});
    CHECK(f.picker.color() == ColorF{1, 1, 1, 1});
}

TEST_CASE("a click on the old preview restores the original") {
    PickerFixture f;
    f.picker.setOriginal({0, 0, 1, 1});
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    wb::Widget* old = byLabel(f.picker, "Original");
    wb::Widget* now = byLabel(f.picker, "Current");
    REQUIRE(old);
    REQUIRE(now);
    CHECK(old->bounds().w > 0);
    f.click(now->bounds().center());  // the new preview does nothing
    CHECK(f.rec.silent());
    f.click(old->bounds().center());
    CHECK(f.picker.color() == ColorF{0, 0, 1, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.colors == std::vector<ColorF>{{0, 0, 1, 1}});
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.click(old->bounds().center());  // already the original: nothing
    CHECK(f.rec.begun == 1);
}

TEST_CASE("a picker's swatches apply their colour") {
    PickerFixture f;
    f.picker.setSwatches({{0, 1, 0, 1}, {0.2f, 0.4f, 0.6f, 1}});
    f.ctx.update(0);
    std::vector<wb::Button*> swatches;
    for (wb::Button* b : all<wb::Button>(f.picker))
        if (b->label() == "Swatch") swatches.push_back(b);
    REQUIRE(swatches.size() == 2);
    f.click(swatches[1]->bounds().center());
    CHECK(f.picker.color() == ColorF{0.2f, 0.4f, 0.6f, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
}

TEST_CASE("a ColorButton is a focusable Button-role swatch") {
    ButtonFixture f;
    CHECK(f.cb.typeName() == "ColorButton");
    CHECK(f.cb.role() == wb::Role::Button);
    CHECK(f.cb.focusable());
    CHECK(f.cb.bounds().w == doctest::Approx(46));
    CHECK(f.cb.bounds().h == doctest::Approx(28));
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.picker() == nullptr);
    // Space opens it from the keyboard, as a button.
    f.cb.focus();
    f.ctx.update(0);
    f.key(Key::Space);
    CHECK(f.cb.isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.rec.silent());
    CHECK(f.cb.hasFocus());
}

TEST_CASE("a ColorButton opened from the keyboard is operable from the keyboard") {
    ButtonFixture f;
    f.cb.focus();
    f.ctx.update(0);
    f.key(Key::Enter);
    REQUIRE(f.cb.isOpen());
    // Focus moves to the colour area: the arrows edit, Enter commits and focus returns.
    wb::Widget* area = byType(*f.cb.picker(), "ColorArea");
    REQUIRE(area);
    CHECK(area->hasFocus());
    f.key(Key::Left);
    CHECK(f.rec.begun == 1);
    CHECK(near(f.cb.color(), {1, 0.01f, 0.01f, 1}, 0.002f));
    f.key(Key::Enter);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.cb.hasFocus());
    // Enter on the mode Dropdown in the popup opens its list instead of closing the popup.
    f.key(Key::Enter);
    REQUIRE(f.cb.isOpen());
    auto drops = all<wb::Dropdown>(*f.cb.picker());
    REQUIRE(drops.size() == 1);
    drops[0]->focus();
    f.ctx.update(0);
    f.key(Key::Enter);
    CHECK(f.cb.isOpen());
    CHECK(drops[0]->isOpen());
    f.key(Key::Escape);  // the list first
    CHECK(f.cb.isOpen());
    CHECK_FALSE(drops[0]->isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.rec.ended == std::vector<bool>{true});
    // A click opens it without moving focus.
    f.click(f.other.bounds().center());
    f.openByClick();
    CHECK_FALSE(byType(*f.cb.picker(), "ColorArea")->hasFocus());
}

TEST_CASE("ColorButton opens a picker below and Escape restores the colour") {
    ButtonFixture f;
    f.openByClick();
    auto popups = openPopups(f.win);
    REQUIRE(popups.size() == 1);
    CHECK(popups[0]->bounds().y >= f.cb.bounds().y + f.cb.bounds().h);
    CHECK(f.cb.picker()->color() == ColorF{1, 0, 0, 1});
    f.changeHue();
    CHECK(f.rec.begun == 1);
    REQUIRE_FALSE(f.rec.colors.empty());
    CHECK(f.cb.color() == f.rec.colors.back());
    CHECK(near(f.cb.color(), {0, 1, 1, 1}, 0.05f));
    CHECK(f.rec.ended.empty());  // the picker's own session does not end the button's
    f.changeHue(0.25f);
    CHECK(f.rec.begun == 1);
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.colors.back() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.ended == std::vector<bool>{false});
    CHECK(f.rec.begun == 1);
    // Re-opening shows the restored colour.
    f.openByClick();
    CHECK(f.cb.picker()->color() == ColorF{1, 0, 0, 1});
}

TEST_CASE("a click outside commits the ColorButton's edit") {
    ButtonFixture f;
    f.openByClick();
    f.changeHue();
    const ColorF chosen = f.cb.color();
    CHECK_FALSE(chosen == ColorF{1, 0, 0, 1});
    f.click(f.other.bounds().center());
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.otherClicks == 0);  // light dismiss consumes the press
    CHECK(f.cb.color() == chosen);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.rec.colors.back() == chosen);
    // Enter in the popup commits too.
    f.openByClick();
    f.changeHue(0.25f);
    wb::Widget* area = byType(*f.cb.picker(), "ColorArea");
    area->focus();
    f.ctx.update(0);
    f.key(Key::Enter);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.rec.ended == std::vector<bool>{true, true});
    // close(true) from code too.
    f.openByClick();
    f.changeHue(0.75f);
    f.cb.picker()->setColor({0, 0, 0, 1});  // setColor emits nothing
    f.cb.close(true);
    CHECK(f.rec.ended == std::vector<bool>{true, true, true});
    CHECK(f.rec.begun == 3);
}

TEST_CASE("opening and closing a ColorButton without a change emits nothing") {
    ButtonFixture f;
    f.openByClick();
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    f.openByClick();
    f.click(f.other.bounds().center());
    CHECK_FALSE(f.cb.isOpen());
    f.openByClick();
    f.click(f.cb.bounds().center());  // the button again: a press outside the popup
    CHECK_FALSE(f.cb.isOpen());
    f.openByClick();
    f.cb.close(false);
    f.openByClick();
    f.cb.close(true);
    f.ctx.update(0);
    CHECK(f.rec.silent());
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
}

TEST_CASE("Escape while typing in the picker's hex field cancels the whole popup edit") {
    ButtonFixture f;
    f.openByClick();
    const wb::Rect a = f.cb.picker()->areaRect();
    f.click({a.x + a.w * 0.25f, a.y + a.h * 0.75f});
    REQUIRE(f.rec.begun == 1);
    wb::TextField* hex = hexField(*f.cb.picker());
    REQUIRE(hex);
    hex->focus();
    f.ctx.update(0);
    hex->selectAll();
    f.type("#0000FF");
    f.key(Key::Escape);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.ended == std::vector<bool>{false});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.colors.back() == ColorF{1, 0, 0, 1});
    // The same for a channel field's typed entry.
    f.openByClick();
    f.changeHue();
    REQUIRE(f.rec.begun == 2);
    wb::NumberField* g = fields(*f.cb.picker())[1];
    g->focus();
    f.ctx.update(0);
    g->selectAll();
    f.type("7");
    f.key(Key::Escape);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.ended == std::vector<bool>{false, false});
    CHECK(f.rec.begun == 2);
}

TEST_CASE("a click outside commits a hex entry typed in the ColorButton's picker") {
    ButtonFixture f;
    f.openByClick();
    wb::TextField* hex = hexField(*f.cb.picker());
    REQUIRE(hex);
    hex->focus();
    f.ctx.update(0);
    hex->selectAll();
    f.type("#0000FF");
    f.click(f.other.bounds().center());
    f.ctx.update(0);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.color() == ColorF{0, 0, 1, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    // A channel field's entry too.
    f.openByClick();
    wb::NumberField* g = fields(*f.cb.picker())[1];
    g->focus();
    f.ctx.update(0);
    g->selectAll();
    f.type("255");
    f.click(f.other.bounds().center());
    f.ctx.update(0);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.color() == ColorF{0, 1, 1, 1});
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended == std::vector<bool>{true, true});
}

TEST_CASE("a ColorButton popup in a small window stays inside it") {
    ButtonFixture f({200, 150});
    f.openByClick();
    auto popups = openPopups(f.win);
    REQUIRE(popups.size() == 1);
    const wb::Rect r = popups[0]->bounds();
    const wb::Rect c = f.win.contentRect();
    CHECK(r.w > 0);
    CHECK(r.h > 0);
    CHECK(r.x >= c.x);
    CHECK(r.y >= c.y);
    CHECK(r.x + r.w <= c.x + c.w + 1e-3f);
    CHECK(r.y + r.h <= c.y + c.h + 1e-3f);
}

TEST_CASE("a mixed ColorButton draws the hatch until a colour is set") {
    ButtonFixture f;
    f.ctx.update(0);
    CHECK(hasColor(f.ctx.paintWindow(f.win), wb::Color{255, 0, 0, 255}));
    f.cb.setMixed(true);
    f.ctx.update(0);
    CHECK(f.cb.mixed());
    CHECK_FALSE(hasColor(f.ctx.paintWindow(f.win), wb::Color{255, 0, 0, 255}));
    f.cb.setColor({0, 0, 1, 1});
    f.ctx.update(0);
    CHECK_FALSE(f.cb.mixed());
    CHECK(hasColor(f.ctx.paintWindow(f.win), wb::Color{0, 0, 255, 255}));
    // A change in the popup clears it too.
    f.cb.setMixed(true);
    f.openByClick();
    f.changeHue();
    CHECK_FALSE(f.cb.mixed());
    CHECK(f.rec.silent() == false);
}

TEST_CASE("a translucent ColorButton shows its checker and an opaque half") {
    ButtonFixture f;
    f.cb.setColor({0, 0, 1, 0.5f});
    f.ctx.update(0);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    CHECK(hasColor(dl, wb::Color{0, 0, 255, 255}));
    CHECK(hasColor(dl, wb::Color{0, 0, 255, 128}));
}

TEST_CASE("removing a ColorButton while its popup is open is safe") {
    {
        ButtonFixture f;
        f.openByClick();
        f.changeHue();
        f.cb.remove();
        f.ctx.update(0);
        CHECK(openPopups(f.win).empty());
        CHECK(f.rec.ended.empty());
    }
    {
        // From its own colorChanged handler, mid-drag in the area.
        ButtonFixture f;
        bool removed = false;
        f.cb.onColorChanged([&](ColorF) {
            if (!removed) {
                removed = true;
                f.cb.remove();
            }
        });
        f.openByClick();
        const wb::Rect a = f.cb.picker()->areaRect();
        f.ptr(PointerAction::Down, a.center());
        f.ptr(PointerAction::Move, {a.x + 5, a.y + 5});
        f.ptr(PointerAction::Up, {a.x + 5, a.y + 5});
        f.key(Key::Escape);
        f.ctx.update(0);
        CHECK(removed);
        CHECK(openPopups(f.win).empty());
        CHECK(f.rec.ended.empty());
    }
}

TEST_CASE("Escape during an area drag restores the colour and ends uncommitted") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + 10, a.y + a.h - 10});
    REQUIRE_FALSE(f.picker.color() == ColorF{1, 0, 0, 1});
    f.key(Key::Escape);
    CHECK(f.picker.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.colors.back() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.ended == std::vector<bool>{false});
    f.ptr(PointerAction::Move, {a.x + 20, a.y + 20});  // the rest of the press does nothing
    f.ptr(PointerAction::Up, {a.x + 20, a.y + 20});
    CHECK(f.picker.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{false});
}

TEST_CASE("Escape during a drag in a ColorButton's picker cancels only the drag") {
    ButtonFixture f;
    f.openByClick();
    const wb::Rect h = f.cb.picker()->hueRect();
    f.ptr(PointerAction::Down, h.center());
    CHECK(f.rec.begun == 1);
    f.key(Key::Escape);
    CHECK(f.cb.isOpen());
    CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
    CHECK(f.rec.ended.empty());
    f.ptr(PointerAction::Up, h.center());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.rec.ended == std::vector<bool>{false});
}

TEST_CASE("hiding a picker mid-drag keeps the colour and ends the session from afterLayout") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + 10, a.y + a.h - 10});
    const ColorF reached = f.picker.color();
    f.picker.setVisible(false);
    CHECK(f.rec.ended.empty());  // no user code from the dropped capture
    f.ctx.update(0);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.picker.color() == reached);
    f.ptr(PointerAction::Up, {a.x + 10, a.y + a.h - 10});
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.rec.begun == 1);
}

TEST_CASE("a second press on a colour area without a release between is a session of its own") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    Log log;
    log.attach(f.picker);
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + 10, a.y + a.h - 10});
    CHECK(log.s == "BC");
    f.ptr(PointerAction::Down, {a.x + 60, a.y + 20});  // the release never came
    CHECK(log.s == "BCEBC");
    f.ctx.update(0);
    f.ptr(PointerAction::Move, {a.x + 80, a.y + 30});
    CHECK(log.s == "BCEBCC");  // the first session's end did not end this one
    f.ptr(PointerAction::Up, {a.x + 80, a.y + 30});
    CHECK(log.s == "BCEBCCE");
}

TEST_CASE("a press on another colour control without a release between is a session of its own") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    Log log;
    log.attach(f.picker);
    const wb::Rect a = f.picker.areaRect(), h = f.picker.hueRect(), al = f.picker.alphaRect();
    const auto in = [](wb::Rect r, float t) { return wb::Vec2{r.x + r.w * t, r.center().y}; };
    const auto sequence = [&](wb::Rect from, wb::Rect to) {
        f.ptr(PointerAction::Down, in(from, 0.4f));
        CHECK(log.s == "BC");
        f.ptr(PointerAction::Down, in(to, 0.25f));  // the first release never came
        CHECK(log.s == "BCEBC");
        f.ctx.update(0);
        f.ptr(PointerAction::Move, in(to, 0.75f));
        CHECK(log.s == "BCEBCC");
    };
    SUBCASE("area to hue strip") {
        sequence(a, h);
        CHECK(wb::toHsv(f.picker.color()).h == doctest::Approx(270).epsilon(0.02));
        f.ptr(PointerAction::Up, in(h, 0.75f));
    }
    SUBCASE("hue strip to area") {
        sequence(h, a);
        CHECK(wb::toHsv(f.picker.color()).s == doctest::Approx(0.75).epsilon(0.02));
        f.ptr(PointerAction::Up, in(a, 0.75f));
    }
    SUBCASE("hue strip to alpha strip") {
        sequence(h, al);
        CHECK(f.picker.color().a == doctest::Approx(0.75).epsilon(0.02));
        f.ptr(PointerAction::Up, in(al, 0.75f));
    }
    CHECK(log.s == "BCEBCCE");
    f.ctx.update(0);
    CHECK(log.s == "BCEBCCE");
}

TEST_CASE("in a ColorButton's popup a press after a lost release drags the other control") {
    ButtonFixture f;
    f.openByClick();
    ColorPicker& p = *f.cb.picker();
    Log log;
    log.attach(p);
    const wb::Rect a = p.areaRect(), h = p.hueRect();
    f.ptr(PointerAction::Down, a.center());
    f.ptr(PointerAction::Down, {h.x + h.w * 0.25f, h.center().y});
    f.ctx.update(0);
    f.ptr(PointerAction::Move, {h.x + h.w * 0.75f, h.center().y});
    CHECK(log.s == "BCEBCC");
    CHECK(f.cb.isOpen());
    CHECK(wb::toHsv(f.cb.color()).h == doctest::Approx(270).epsilon(0.02));
    f.ptr(PointerAction::Up, {h.x + h.w * 0.75f, h.center().y});
    CHECK(log.s == "BCEBCCE");
    // The button's own session goes on until the popup closes.
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.colors.size() == 3);
    CHECK(f.rec.ended.empty());
    f.cb.close(true);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.rec.ended == std::vector<bool>{true});
}

TEST_CASE("Escape then an immediate re-open does not apply the cancelled entry") {
    for (bool hex : {false, true}) {
        CAPTURE(hex);
        ButtonFixture f;
        f.cb.focus();
        f.ctx.update(0);
        f.key(Key::Enter);
        REQUIRE(f.cb.isOpen());
        wb::TextField* field = hex ? hexField(*f.cb.picker()) : fields(*f.cb.picker())[1];
        field->focus();
        f.ctx.update(0);
        field->selectAll();
        f.type(hex ? "#00FF00" : "255");
        // Escape and Enter (which re-opens: focus is back on the button) in one batch.
        for (Key k : {Key::Escape, Key::Enter}) {
            f.ctx.queueEvent(f.win.id(), wb::KeyEvent{k, true});
            f.ctx.queueEvent(f.win.id(), wb::KeyEvent{k, false});
        }
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.cb.isOpen());
        CHECK(f.rec.silent());
        CHECK(f.cb.color() == ColorF{1, 0, 0, 1});
        CHECK(f.cb.picker()->color() == ColorF{1, 0, 0, 1});
        f.cb.close(true);
        CHECK(f.rec.silent());
    }
}

TEST_CASE("a press outside and an immediate re-open commit the entry into the old session") {
    for (bool hex : {false, true}) {
        CAPTURE(hex);
        ButtonFixture f;
        f.openByClick();
        wb::TextField* field = hex ? hexField(*f.cb.picker()) : fields(*f.cb.picker())[1];
        field->focus();
        f.ctx.update(0);
        field->selectAll();
        f.type(hex ? "#00FF00" : "255");
        // A click outside, then a click on the button, in one batch.
        for (wb::Vec2 p : {f.other.bounds().center(), f.cb.bounds().center()}) {
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p});
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
        }
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.cb.isOpen());
        CHECK(f.cb.color() == (hex ? ColorF{0, 1, 0, 1} : ColorF{1, 1, 0, 1}));
        CHECK(f.rec.begun == 1);
        CHECK(f.rec.ended == std::vector<bool>{true});
        CHECK(f.cb.picker()->color() == f.cb.color());
        f.cb.close(true);
        CHECK(f.rec.begun == 1);
        CHECK(f.rec.ended == std::vector<bool>{true});
    }
}

TEST_CASE("the hue stays below 360") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    const wb::Rect h = f.picker.hueRect();
    f.ptr(PointerAction::Down, h.center());
    f.ptr(PointerAction::Move, {h.x + h.w + 30, h.center().y});
    f.ptr(PointerAction::Up, {h.x + h.w + 30, h.center().y});
    CHECK(f.picker.hue() < 360);
    CHECK(f.picker.hue() > 359.9f);
    wb::Widget* strip = byType(f.picker, "ColorStrip", "hue");
    strip->focus();
    f.ctx.update(0);
    f.key(Key::Right, {.shift = true});
    CHECK(f.picker.hue() < 360);
    // The H field cannot reach 360 either.
    auto drops = all<wb::Dropdown>(f.picker);
    drops[0]->focus();
    f.ctx.update(0);
    f.key(Key::Enter);
    f.key(Key::Down);
    f.key(Key::Enter);
    REQUIRE(drops[0]->selected() == 1u);
    f.enter(*fields(f.picker)[0], "400");
    CHECK(f.picker.hue() < 360);
    CHECK(fields(f.picker)[0]->maximum() < 360);
}

TEST_CASE("a typed channel entry is committed before an area drag starts") {
    PickerFixture f;
    f.picker.setColor({0, 0, 0, 1});
    f.ctx.update(0);
    Log log;
    log.attach(f.picker);
    wb::NumberField& r = *fields(f.picker)[0];
    r.focus();
    f.ctx.update(0);
    r.selectAll();
    f.type("200");  // no Enter
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    // The entry was its own session (hue 0); the drag's then began, and the colour is the
    // pointer's from the press on (the entry does not land under the pointer mid-drag).
    CHECK(log.s.starts_with("BCEBC"));
    CHECK(near(f.picker.color(), {0.5f, 0.25f, 0.25f, 1}, 0.01f));
    f.ptr(PointerAction::Move, {a.x + a.w * 0.6f, a.y + a.h * 0.5f});
    const ColorF reached = f.picker.color();
    CHECK(near(reached, {0.5f, 0.2f, 0.2f, 1}, 0.01f));
    f.ptr(PointerAction::Up, {a.x + a.w * 0.6f, a.y + a.h * 0.5f});
    f.ctx.update(0);
    CHECK(f.picker.color() == reached);
    CHECK(log.s.rfind('B') == 3);  // no session nested in the drag
    CHECK(log.s.find('E', 4) == log.s.size() - 1);
    CHECK(log.s.back() == 'E');
    CHECK_FALSE(f.picker.editing());
}

TEST_CASE("a typed hex entry is committed before an area drag starts") {
    PickerFixture f;
    f.picker.setColor({0, 0, 0, 1});
    f.ctx.update(0);
    Log log;
    log.attach(f.picker);
    wb::TextField* hex = hexField(f.picker);
    REQUIRE(hex);
    hex->focus();
    f.ctx.update(0);
    hex->selectAll();
    f.type("#00FF00");  // no Enter
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    CHECK(log.s.starts_with("BCEBC"));
    CHECK(f.picker.hue() == doctest::Approx(120));  // the hex applied, not dropped
    CHECK(near(f.picker.color(), {0.25f, 0.5f, 0.25f, 1}, 0.01f));
    f.ptr(PointerAction::Up, {a.x + a.w * 0.5f, a.y + a.h * 0.5f});
    f.ctx.update(0);
    CHECK(log.s.rfind('B') == 3);
    CHECK(log.s.find('E', 4) == log.s.size() - 1);
    CHECK(near(f.picker.color(), {0.25f, 0.5f, 0.25f, 1}, 0.01f));
}

TEST_CASE("a typed channel entry is committed before a click on the old preview restores the original") {
    PickerFixture f;
    f.picker.setOriginal({0, 0, 1, 1});
    f.picker.setColor({0, 0, 0, 1});
    f.ctx.update(0);
    Log log;
    log.attach(f.picker);
    wb::NumberField& r = *fields(f.picker)[0];
    r.focus();
    f.ctx.update(0);
    r.selectAll();
    f.type("200");  // no Enter
    f.click(byLabel(f.picker, "Original")->bounds().center());
    f.ctx.update(0);
    CHECK(log.s == "BCEBCE");
    CHECK(f.picker.color() == ColorF{0, 0, 1, 1});
    CHECK(r.text() == "0");
}

TEST_CASE("ColorPicker editing is true while a session is open") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    f.ctx.update(0);
    CHECK_FALSE(f.picker.editing());
    std::vector<bool> inBegun, inChanged;
    f.picker.onEditBegun([&] { inBegun.push_back(f.picker.editing()); })
        .onColorChanged([&](ColorF) { inChanged.push_back(f.picker.editing()); });
    // An area drag.
    const wb::Rect a = f.picker.areaRect();
    f.ptr(PointerAction::Down, {a.x + 10, a.y + 10});
    CHECK(f.picker.editing());
    f.ptr(PointerAction::Up, {a.x + 10, a.y + 10});
    CHECK_FALSE(f.picker.editing());
    // A one-shot edit (an arrow key on the area).
    byType(f.picker, "ColorArea")->focus();
    f.ctx.update(0);
    f.key(Key::Left);
    CHECK_FALSE(f.picker.editing());
    // A channel field's scrub through its DragLabel.
    wb::DragLabel& label = *all<wb::DragLabel>(f.picker)[1];
    const wb::Vec2 c = label.bounds().center();
    f.ptr(PointerAction::Down, c);
    f.ptr(PointerAction::Move, {c.x + 20, c.y});
    CHECK(f.picker.editing());
    f.ptr(PointerAction::Up, {c.x + 20, c.y});
    CHECK_FALSE(f.picker.editing());
    REQUIRE(inBegun.size() == 3);
    CHECK(inBegun == std::vector<bool>{true, true, true});
    CHECK(std::ranges::all_of(inChanged, [](bool b) { return b; }));
}

TEST_CASE("ColorButton editing is true from the first change until the session ends") {
    ButtonFixture f;
    CHECK_FALSE(f.cb.editing());
    f.openByClick();
    CHECK_FALSE(f.cb.editing());  // no change yet
    f.changeHue();
    CHECK(f.cb.editing());  // the picker's sub-session ended, the button's goes on
    CHECK_FALSE(f.cb.picker()->editing());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.editing());
    // Committed by a press outside.
    f.openByClick();
    f.changeHue(0.25f);
    CHECK(f.cb.editing());
    f.click(f.other.bounds().center());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK_FALSE(f.cb.isOpen());
    CHECK_FALSE(f.cb.editing());
    CHECK(f.rec.ended == std::vector<bool>{false, true});
}

TEST_CASE("a screen reader's SetText on the picker's hex field sets the colour, as one session") {
    for (const bool focused : {false, true}) {
        CAPTURE(focused);
        PickerFixture f;
        wb::TextField* hex = hexField(f.picker);
        REQUIRE(hex);
        if (focused) hex->focus();
        REQUIRE(wb::test::readerSetsText(f.ctx, *hex, "#00ff00"));
        CHECK(f.picker.color() == ColorF{0, 1, 0, 1});
        CHECK(hex->text() == "#00FF00FF");
        hex->focus();
        f.key(Key::Enter);
        f.key(Key::Escape);
        f.win.clearFocus();
        f.ctx.update(0);
        CHECK(f.rec.begun == 1);
        CHECK(f.rec.ended == std::vector<bool>{true});
        // Text that is no colour goes back, as at Enter.
        REQUIRE(wb::test::readerSetsText(f.ctx, *hex, "zzz"));
        CHECK(hex->text() == "#00FF00FF");
        CHECK(f.rec.begun == 1);
    }
}

TEST_CASE("text dragged out of the picker's hex field without the focus sets the colour") {
    PickerFixture f;
    f.picker.setColor({1, 0, 0, 1});
    auto& target = f.win.overlay().add<wb::Panel>();
    target.layout().preferred = wb::Size{30, 30};
    target.layout().margin = {380, 600, 0, 0};
    f.ctx.update(0);
    wb::TextField* hex = hexField(f.picker);
    REQUIRE(hex);
    target.setDropHandler({.over = [](const wb::DragEvent&) { return wb::DropAction::Move; },
                           .drop =
                               [&f](const wb::DragEvent&, wb::DropAction) {
                                   f.win.clearFocus();
                                   return true;
                               }});
    hex->focus();
    f.ctx.update(0);
    hex->setSelection(1, 3);  // of "#FF0000FF": "#0000FF" stays
    f.ctx.update(0);
    const wb::Vec2 from{hex->bounds().x + 8 + 8.4f * 1.5f, hex->bounds().center().y};
    const wb::Vec2 to = target.bounds().center();
    f.ptr(PointerAction::Down, from);
    f.ptr(PointerAction::Move, {from.x + 20, from.y + 20});
    f.ptr(PointerAction::Move, to);
    f.ptr(PointerAction::Up, to);
    f.ctx.update(0);
    CHECK(f.picker.color() == ColorF{0, 0, 1, 1});
    CHECK(hex->text() == "#0000FFFF");
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
}

TEST_CASE("the picker may be removed by a handler of an Enter that a host sends to its hex field") {
    PickerFixture f;
    wb::TextField* hex = hexField(f.picker);
    REQUIRE(hex);
    bool gone = false;
    f.picker.destroyed.connect([&gone] { gone = true; });
    SUBCASE("by colorChanged") { f.picker.onColorChanged([&f](const ColorF&) { f.picker.remove(); }); }
    SUBCASE("by editEnded") { f.picker.onEditEnded([&f](bool) { f.picker.remove(); }); }
    hex->focus();
    hex->selectAll();
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"#00ff00"});
    f.ctx.update(0);
    hex->handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});
    CHECK(gone);
}
