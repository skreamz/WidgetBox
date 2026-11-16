// The parts catalogue (Decisions "Parts catalogue"), as data: every image part and mark of the
// game-facing widgets, each with a factory that puts its widget in the state where it shows.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

#include "skin_paint.hpp"
#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// The colour a mark's shape is drawn in by the tests (its part's foreground, or border).
constexpr wb::Color kShape{1, 2, 3, 255};

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }

wb::NineSlice nine(std::uint32_t id, wb::Size size = {32, 32}) {
    wb::NineSlice n;
    n.texture = tex(id);
    n.textureSize = size;
    return n;
}

// A 400 x 300 window with a Column, on a copy of the dark theme the tests add rules to.
struct Scene {
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    Scene() {
        ctx.setAppleModifiers(false);
        ctx.setTheme(theme);
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
    wb::Command& command(std::string id, std::string label) {
        return ctx.commands().add(std::move(id), std::move(label));
    }
};

// The commands drawing texture `id`.
std::vector<std::size_t> commandsWith(const wb::DrawList& dl, wb::TextureId id) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < dl.commands.size(); ++i)
        if (dl.commands[i].texture == id && dl.commands[i].indexCount > 0) out.push_back(i);
    return out;
}

bool hasRgb(const wb::DrawList& dl, wb::Color c) {
    const std::uint32_t rgb = c.packABGR() & 0x00ffffffu;
    return std::ranges::any_of(dl.vertices, [&](const wb::Vertex& v) { return (v.color & 0x00ffffffu) == rgb; });
}

// The bounding box of a command's vertex positions and of their uvs.
struct Extent {
    wb::Rect pos, uv;
};
Extent extentOf(const wb::DrawList& dl, std::size_t cmd) {
    const wb::DrawCmd& c = dl.commands[cmd];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
    for (std::uint32_t i = 0; i < c.indexCount; ++i) {
        const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
        u0 = std::min(u0, v.uv.x);
        v0 = std::min(v0, v.uv.y);
        u1 = std::max(u1, v.uv.x);
        v1 = std::max(v1, v.uv.y);
    }
    return {{x0, y0, x1 - x0, y1 - y0}, {u0, v0, u1 - u0, v1 - v0}};
}

bool near(wb::Rect a, wb::Rect b, float eps = 1.f) {
    return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps && std::abs(a.w - b.w) <= eps &&
           std::abs(a.h - b.h) <= eps;
}

// ---- The factories ----

wb::Widget& checkedBox(Scene& s) { return s.col.add<wb::Checkbox>("Check", true); }
wb::Widget& mixedBox(Scene& s) { return s.col.add<wb::Checkbox>("Mixed").setIndeterminate(true); }
wb::Widget& checkedRadio(Scene& s) { return s.col.add<wb::Radio>("Radio", true); }
wb::Widget& slider(Scene& s) { return s.col.add<wb::Slider>(0.f, 1.f, 0.5f); }
wb::Widget& progress(Scene& s) { return s.col.add<wb::ProgressBar>().setValue(0.5f); }

// A 200 x 100 area holding a 300-high block: the vertical bar shows.
wb::Widget& scrolled(Scene& s) {
    auto& sa = s.col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    sa.add<wb::Widget>().layout().preferred.h = 300;
    s.ctx.update(0);
    sa.setScrollOffset({0, 50});
    return sa;
}

wb::Widget& dropdown(Scene& s) { return s.col.add<wb::Dropdown>(std::vector<std::string>{"One", "Two"}); }
wb::Widget& combo(Scene& s) {
    auto& c = s.col.add<wb::ComboBox>(std::vector<std::string>{"One", "Two"}, "Some text");
    c.selectAll();
    return c;
}
wb::Widget& textField(Scene& s) {
    auto& t = s.col.add<wb::TextField>("Some text");
    t.selectAll();
    return t;
}
wb::Widget& numberField(Scene& s) {
    auto& n = s.col.add<wb::NumberField>(5);
    n.setRange(0, 10);
    n.selectAll();
    return n;
}

// The bars of a ValueBar: the fill at 0.5; a hit from 0.8 to 0.3 (the lag); a heal from 0.3 to
// 0.8 (the gain), each 0.05 s in.
wb::Widget& valueFill(Scene& s) { return s.col.add<wb::ValueBar>().setValueImmediate(0.5f); }
wb::Widget& valueLag(Scene& s) {
    auto& v = s.col.add<wb::ValueBar>();
    s.ctx.update(0);
    v.setValueImmediate(0.8f).setValue(0.3f);
    s.ctx.update(0.05);
    return v;
}
wb::Widget& valueGain(Scene& s) {
    auto& v = s.col.add<wb::ValueBar>();
    s.ctx.update(0);
    v.setValueImmediate(0.3f).setValue(0.8f);
    s.ctx.update(0.05);
    return v;
}

// An open menu: a checked command, then a submenu.
wb::Widget& menu(Scene& s) {
    auto& anchor = s.col.add<wb::Button>("Anchor");
    anchor.layout().crossAlign = wb::Align::Start;
    auto& m = s.win.overlay().add<wb::Menu>();
    wb::Command& c = s.command("grid", "Grid");
    c.setCheckable(true).setChecked(true);
    wb::MenuItem& it = m.addCommand(c);
    m.addSubmenu("More").addAction("Inner", [] {});
    s.ctx.update(0);
    m.showBelow(anchor);
    s.ctx.update(0);
    s.ctx.update(1);
    return it;
}

// The same menu's submenu item (its arrow shows).
wb::Widget& submenuItem(Scene& s) {
    auto& checkedItem = static_cast<wb::MenuItem&>(menu(s));
    for (const auto& c : checkedItem.parent()->children())
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get()); it && it->submenu()) return *it;
    FAIL("no submenu item");
    return checkedItem;
}

// Three closable tabs, the first current, with the insert caret at 1.
wb::Widget& tabs(Scene& s) {
    auto& bar = s.col.add<wb::TabBar>();
    for (const char* t : {"First", "Second", "Third"}) bar.addTab({.text = t, .closable = true});
    bar.setInsertIndicator(1);
    return bar;
}
// A strip too narrow for its tabs: the overflow chevron shows.
wb::Widget& overflowingTabs(Scene& s) {
    auto& bar = s.col.add<wb::TabBar>();
    for (int i = 0; i < 12; ++i) bar.addTab({.text = "A long tab " + std::to_string(i)});
    return bar;
}

// Five icon buttons in a 100-wide toolbar: the overflow button shows.
wb::Widget& toolbarOverflow(Scene& s) {
    auto& bar = s.col.add<wb::Toolbar>();
    bar.layout().crossAlign = wb::Align::Start;
    bar.layout().preferred.w = 100;
    for (const char* id : {"a", "b", "c", "d", "e"})
        bar.addCommand(s.command(id, id).setIcon(wb::Icon{wb::TextureId{1}, {16, 16}}));
    s.ctx.update(0);
    REQUIRE(bar.overflowButton() != nullptr);
    return *bar.overflowButton();
}

wb::Widget& toast(Scene& s) {
    wb::Toast& t = wb::notify(s.win, "Saved", {.seconds = 0});
    s.ctx.update(0);
    s.ctx.update(1);
    return t;
}

wb::Widget& dialog(Scene& s) {
    auto& d = s.win.overlay().add<wb::Dialog>("Title");
    d.add<wb::Label>("Body");
    d.setResizable(true);
    d.open();
    s.ctx.update(0);
    s.ctx.update(1);
    return d;
}

wb::Widget& splitter(Scene& s) {
    auto& sp = s.col.add<wb::Splitter>();
    sp.layout().preferred = wb::Size{300, 100};
    sp.add<wb::Widget>();
    sp.add<wb::Widget>();
    return sp;
}

enum class Kind { Box, Mark };
enum class ShapeIn { Foreground, Border };

struct Entry {
    std::string_view type, part;
    Kind kind;
    wb::Widget& (*make)(Scene&);
    std::uint8_t states = 0;  // the rules' states (a built-in rule in that state would win)
    ShapeIn shape = ShapeIn::Foreground;
};

// The game-facing rows of the catalogue (Task 6).
const std::vector<Entry>& catalogue() {
    static const std::vector<Entry> entries{
        {"Checkbox", "indicator", Kind::Box, checkedBox, wb::Checked},
        {"Checkbox", "indicator", Kind::Mark, checkedBox, wb::Checked},
        {"Checkbox", "mixed", Kind::Box, mixedBox},
        {"Checkbox", "mixed", Kind::Mark, mixedBox},
        {"Radio", "indicator", Kind::Box, checkedRadio, wb::Checked},
        {"Radio", "indicator", Kind::Mark, checkedRadio, wb::Checked},
        {"Slider", "track", Kind::Box, slider},
        {"Slider", "fill", Kind::Box, slider},
        {"Slider", "thumb", Kind::Box, slider},
        {"ProgressBar", "fill", Kind::Box, progress},
        {"ScrollArea", "thumb", Kind::Box, scrolled},
        {"ScrollArea", "track", Kind::Box, scrolled},
        {"Dropdown", "arrow", Kind::Mark, dropdown},
        {"ComboBox", "arrow", Kind::Mark, combo},
        {"ComboBox", "selection", Kind::Box, combo},
        {"TextField", "selection", Kind::Box, textField},
        {"NumberField", "selection", Kind::Box, numberField},
        {"NumberField", "fill", Kind::Box, numberField},
        {"ValueBar", "fill", Kind::Box, valueFill},
        {"ValueBar", "lag", Kind::Box, valueLag},
        {"ValueBar", "gain", Kind::Box, valueGain},
        {"MenuItem", "check", Kind::Mark, menu},
        {"MenuItem", "arrow", Kind::Mark, submenuItem},
        {"TabBar", "", Kind::Box, tabs},
        {"TabBar", "tab", Kind::Box, tabs},
        {"TabBar", "indicator", Kind::Box, tabs},
        {"TabBar", "insert", Kind::Box, tabs},
        {"TabBar", "close", Kind::Box, tabs},
        {"TabBar", "close", Kind::Mark, tabs},
        {"TabBar", "overflow", Kind::Mark, overflowingTabs},
        {"ToolbarOverflow", "", Kind::Mark, toolbarOverflow},
        {"Toast", "accent", Kind::Box, toast},
        {"Toast", "close", Kind::Mark, toast},
        {"Dialog", "", Kind::Box, dialog},
        {"Dialog", "card", Kind::Box, dialog},
        {"Dialog", "grip", Kind::Mark, dialog},
        {"Splitter", "handle", Kind::Box, splitter},
        {"Splitter", "handle", Kind::Mark, splitter, 0, ShapeIn::Border},
    };
    return entries;
}

std::string nameOf(const Entry& e) {
    std::string n(e.type);
    if (!e.part.empty()) n += "::" + std::string(e.part);
    n += e.kind == Kind::Box ? " box" : " mark";
    return n;
}

wb::Selector selectorOf(const Entry& e) {
    return {.type = std::string(e.type), .states = e.states, .part = std::string(e.part)};
}

// The patch that gives the entry's image texture `id` (and `tint`, when set).
wb::StylePatch imagePatch(const Entry& e, std::uint32_t id, std::optional<wb::Color> tint = std::nullopt) {
    wb::StylePatch p;
    if (e.kind == Kind::Box) {
        p.skin = nine(id);
        p.skinTint = tint;
    } else {
        p.mark = nine(id);
        p.markTint = tint;
    }
    return p;
}

// The code skin that gives the entry's image texture `id`.
wb::PartSkin imageSkin(const Entry& e, std::uint32_t id) {
    if (e.kind == Kind::Box) return {.skin = nine(id)};
    return {.mark = nine(id)};
}

// The patch that draws the entry's mark shape in kShape.
wb::StylePatch shapePatch(const Entry& e) {
    wb::StylePatch p;
    if (e.shape == ShapeIn::Border) p.border = kShape;
    else p.foreground = kShape;
    return p;
}

}  // namespace

TEST_CASE("every catalogued part draws its skin") {
    std::uint32_t id = 100;
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), imagePatch(e, id));
            e.make(s);
            CHECK_FALSE(commandsWith(s.paint(), tex(id)).empty());
        }
    }
}

TEST_CASE("every catalogued part draws a code skin") {
    std::uint32_t id = 400;
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            wb::Widget& w = e.make(s);
            s.paint();
            w.setSkin(e.part, e.states, imageSkin(e, id));
            CHECK_FALSE(commandsWith(s.paint(), tex(id)).empty());
            // Removing it removes the image.
            w.setSkin(e.part, e.states, std::nullopt);
            CHECK(commandsWith(s.paint(), tex(id)).empty());
        }
    }
}

TEST_CASE("every catalogued mark draws its image and not its shape") {
    std::uint32_t id = 200;
    for (const Entry& e : catalogue()) {
        ++id;
        if (e.kind != Kind::Mark) continue;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), shapePatch(e));
            e.make(s);
            // The shape draws without an image.
            CHECK(hasRgb(s.paint(), kShape));
            s.theme->rule(selectorOf(e), imagePatch(e, id));
            const wb::DrawList& dl = s.paint();
            CHECK_FALSE(commandsWith(dl, tex(id)).empty());
            CHECK_FALSE(hasRgb(dl, kShape));
        }
    }
}

TEST_CASE("every catalogued part honours its tint") {
    std::uint32_t id = 300;
    const wb::Color tint{10, 200, 30, 255};
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), imagePatch(e, id, tint));
            e.make(s);
            const wb::DrawList& dl = s.paint();
            const auto cmds = commandsWith(dl, tex(id));
            REQUIRE_FALSE(cmds.empty());
            for (std::size_t c : cmds) {
                const wb::DrawCmd& cmd = dl.commands[c];
                for (std::uint32_t k = 0; k < cmd.indexCount; ++k)
                    CHECK(dl.vertices[dl.indices[cmd.indexOffset + k]].color == tint.packABGR());
            }
        }
    }
}

TEST_CASE("appending track keeps every existing part index") {
    using List = std::vector<std::string_view>;
    auto parts = [](const wb::Widget& w) {
        const auto p = wb::TestAccess::styleParts(w);
        return List(p.begin(), p.end());
    };
    auto prefix = [](const List& l, std::size_t n) {
        return List(l.begin(), l.begin() + static_cast<std::ptrdiff_t>(std::min(n, l.size())));
    };
    Scene s;
    // The 3c lists.
    const List scroll3c{"thumb"};
    const List scroll = parts(scrolled(s));
    CHECK(prefix(scroll, scroll3c.size()) == scroll3c);
    CHECK(scroll == List{"thumb", "track"});
    CHECK(parts(checkedBox(s)) == List{"indicator", "mixed"});
    CHECK(parts(checkedRadio(s)) == List{"indicator"});
    CHECK(parts(slider(s)) == List{"track", "fill", "thumb"});
    CHECK(parts(progress(s)) == List{"fill"});
    CHECK(parts(dropdown(s)) == List{"arrow", "placeholder"});
    CHECK(parts(combo(s)) == List{"selection", "placeholder", "arrow"});
    CHECK(parts(textField(s)) == List{"selection", "placeholder"});
    CHECK(parts(numberField(s)) == List{"selection", "placeholder", "prefix", "fill"});
    CHECK(parts(valueFill(s)) == List{"fill", "lag", "gain"});
    CHECK(parts(tabs(s)) == List{"tab", "close", "indicator", "overflow", "insert"});
    CHECK(parts(splitter(s)) == List{"handle"});
    Scene m;
    CHECK(parts(menu(m)) == List{"check", "shortcut", "arrow"});
    Scene t;
    CHECK(parts(toast(t)) == List{"accent", "close"});
    Scene d;
    CHECK(parts(dialog(d)) == List{"card", "title", "grip"});
}

TEST_CASE("a Slider fill reveals and a stretched fill follows the value") {
    Scene s;
    auto& sl = static_cast<wb::Slider&>(slider(s));
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skin = nine(50)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(50));
    REQUIRE(cmds.size() == 1);
    const Extent half = extentOf(dl, cmds[0]);
    const wb::Rect c = sl.bounds().inset(sl.style().padding);
    // Stretched over the fill: from the track's start to the thumb's centre.
    CHECK(half.pos.x == doctest::Approx(c.x));
    const float halfW = half.pos.w;
    CHECK(halfW == doctest::Approx(8 + 0.5f * (c.w - 16)));
    sl.setValue(1);
    const wb::DrawList& full = s.paint();
    const Extent whole = extentOf(full, commandsWith(full, tex(50))[0]);
    CHECK(whole.pos.w == doctest::Approx(c.w - 8));
    CHECK(whole.uv.w == doctest::Approx(half.uv.w));  // the whole image, stretched

    // Reveal: the skin lies over the whole track and is clipped to the fill.
    sl.setValue(0.5f);
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skinFit = wb::SkinFit::Reveal});
    const wb::DrawList& rv = s.paint();
    const auto rc = commandsWith(rv, tex(50));
    REQUIRE(rc.size() == 1);
    const Extent e = extentOf(rv, rc[0]);
    CHECK(e.pos.x == doctest::Approx(c.x));
    CHECK(e.pos.w == doctest::Approx(c.w));
    const wb::Rect clip = rv.commands[rc[0]].clip;
    CHECK(clip.x == doctest::Approx(c.x));
    CHECK(clip.w == doctest::Approx(halfW));
}

TEST_CASE("an indeterminate ProgressBar segment reveals its skin") {
    Scene s;
    auto& bar = s.col.add<wb::ProgressBar>().setIndeterminate(true);
    s.theme->rule({.type = "ProgressBar", .part = "fill"}, {.skin = nine(51), .skinFit = wb::SkinFit::Reveal});
    s.ctx.update(0);
    s.ctx.update(0.5);
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(51));
    REQUIRE(cmds.size() == 1);
    const wb::Rect c = bar.bounds().inset(bar.style().padding);
    const Extent e = extentOf(dl, cmds[0]);
    CHECK(e.pos.x == doctest::Approx(c.x));
    CHECK(e.pos.w == doctest::Approx(c.w));
    const wb::Rect clip = dl.commands[cmds[0]].clip;
    CHECK(clip.w > 0);
    CHECK(clip.w < c.w);
    CHECK(clip.x >= c.x - 0.5f);
}

TEST_CASE("ScrollArea's track draws under the thumb only while the bar shows") {
    Scene s;
    auto& sa = static_cast<wb::ScrollArea&>(scrolled(s));
    s.theme->rule({.type = "ScrollArea", .part = "track"}, {.skin = nine(52)});
    s.theme->rule({.type = "ScrollArea", .part = "thumb"}, {.skin = nine(53)});
    const wb::DrawList& dl = s.paint();
    const auto track = commandsWith(dl, tex(52)), thumb = commandsWith(dl, tex(53));
    REQUIRE(track.size() == 1);
    REQUIRE(thumb.size() == 1);
    CHECK(track[0] < thumb[0]);
    const Extent t = extentOf(dl, track[0]), th = extentOf(dl, thumb[0]);
    CHECK(t.pos.h > th.pos.h);
    CHECK(t.pos.x == doctest::Approx(th.pos.x));
    // Without overflow there is no bar, and no track.
    sa.children().front()->layout().preferred.h = 50;
    sa.children().front()->invalidateLayout();
    const wb::DrawList& none = s.paint();
    CHECK(commandsWith(none, tex(52)).empty());
    CHECK(commandsWith(none, tex(53)).empty());
}

// Whether a vertex of a command not drawing texture `except` lies strictly inside `r`.
bool drawsInside(const wb::DrawList& dl, wb::Rect r, wb::TextureId except) {
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture == except || c.effect == wb::Effect::Layer || c.effect == wb::Effect::Backdrop) continue;
        for (std::uint32_t k = 0; k < c.indexCount; ++k) {
            const wb::Vec2 v = dl.vertices[dl.indices[c.indexOffset + k]].pos;
            if (v.x > r.x && v.x < r.x + r.w && v.y > r.y && v.y < r.y + r.h) return true;
        }
    }
    return false;
}

TEST_CASE("the built-in themes leave ScrollArea's track transparent") {
    for (const auto& th : {wb::themes::dark(), wb::themes::light()}) {
        const wb::Style st = th->resolve("ScrollArea", "", 0, "track");
        CHECK(st.background.a == 0);
        CHECK_FALSE(st.skin);
    }
    // On the stock rules, nothing but the thumb draws in the bar's column (the track's extent
    // along the bar: the area's height). The thumb is found by a skin.
    Scene s;
    auto& sa = scrolled(s);
    s.theme->rule({.type = "ScrollArea", .part = "thumb"}, {.skin = nine(59)});
    const wb::DrawList& dl = s.paint();
    const auto thumb = commandsWith(dl, tex(59));
    REQUIRE(thumb.size() == 1);
    const wb::Rect t = extentOf(dl, thumb[0]).pos;
    // Widened by half a unit, so a fill exactly as wide as the thumb has its vertices inside.
    const wb::Rect column{t.x - 0.5f, sa.bounds().y, t.w + 1, sa.bounds().h};
    CHECK(t.h < column.h);
    CHECK_FALSE(drawsInside(dl, column, tex(59)));
    // A track rule does draw there.
    s.theme->rule({.type = "ScrollArea", .part = "track"}, {.background = wb::Color{9, 9, 9, 255}});
    CHECK(drawsInside(s.paint(), column, tex(59)));
}

TEST_CASE("a Dropdown arrow mark draws in the markBox of the chevron") {
    Scene s;
    dropdown(s);
    // The chevron's own extent: the stroked shape's vertices (the stroke and its fringe add at
    // most 2 units on each side).
    s.theme->rule({.type = "Dropdown", .part = "arrow"}, {.foreground = kShape});
    const wb::DrawList& plain = s.paint();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : plain.vertices)
        if ((v.color & 0x00ffffffu) == (kShape.packABGR() & 0x00ffffffu)) {
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    REQUIRE(x1 > x0);
    const wb::Rect shape{x0, y0, x1 - x0, y1 - y0};
    REQUIRE(shape.w > shape.h);  // a chevron wider than tall: the square is its width
    s.theme->rule({.type = "Dropdown", .part = "arrow"}, {.mark = nine(54)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(54));
    REQUIRE(cmds.size() == 1);
    const wb::Rect m = extentOf(dl, cmds[0]).pos;
    // A square with the chevron's centre, as wide as the chevron (less its stroke).
    CHECK(m.w == doctest::Approx(m.h));
    CHECK(m.w <= shape.w);
    CHECK(m.w >= shape.w - 4);
    CHECK(near(wb::Rect{m.x + m.w * 0.5f, 0, 0, 0}, wb::Rect{shape.x + shape.w * 0.5f, 0, 0, 0}, 0.5f));
    CHECK(near(wb::Rect{0, m.y + m.h * 0.5f, 0, 0}, wb::Rect{0, shape.y + shape.h * 0.5f, 0, 0}, 2.f));
    CHECK(m.x <= shape.x + 2);
    CHECK(m.x + m.w >= shape.x + shape.w - 2);
}

TEST_CASE("a glow on a Slider thumb layers the thumb only") {
    Scene s;
    auto& sl = slider(s);
    s.theme->rule({.type = "Slider", .part = "thumb"}, {.spread = wb::SpreadEffect{.radius = 4}});
    s.theme->rule({.type = "Slider", .part = "track"}, {.skin = nine(55)});
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skin = nine(56)});
    s.theme->rule({.type = "Slider", .part = "thumb"}, {.skin = nine(57)});
    const wb::DrawList& dl = s.paint();
    const std::uint64_t key = wb::detail::partLayerKey(sl.serial(), 3);
    std::size_t layer = 0;
    for (std::size_t i = 0; i < dl.layers.size(); ++i)
        if (dl.layers[i].key == key) layer = i + 1;
    REQUIRE(layer != 0);
    CHECK(dl.layers.size() == 1);
    const auto thumb = commandsWith(dl, tex(57)), track = commandsWith(dl, tex(55)), fill = commandsWith(dl, tex(56));
    REQUIRE(thumb.size() == 1);
    REQUIRE(track.size() == 1);
    REQUIRE(fill.size() == 1);
    CHECK(dl.commands[thumb[0]].layer == layer);
    CHECK(dl.commands[track[0]].layer == 0);
    CHECK(dl.commands[fill[0]].layer == 0);
}

TEST_CASE("Image honours image-rendering") {
    Scene s;
    s.col.add<wb::Image>(tex(58), wb::Size{16, 16});
    const wb::DrawList& dl = s.paint();
    auto filterOf = [&](const wb::DrawList& l) {
        const auto cmds = commandsWith(l, tex(58));
        REQUIRE(cmds.size() == 1);
        return l.commands[cmds[0]].filter;
    };
    CHECK(filterOf(dl) == wb::TextureFilter::Linear);
    s.theme->rule({.type = "Image"}, {.imageFilter = wb::TextureFilter::Nearest});
    CHECK(filterOf(s.paint()) == wb::TextureFilter::Nearest);
}

// A one-row sheet of four 16 x 16 frames at 10 fps.
TEST_CASE("a part flipbook and a mark flipbook advance on the frame clock through real widgets") {
    Scene s;
    wb::NineSlice sheet = nine(60, {64, 16});
    sheet.region = {0, 0, 16, 16};
    sheet.frames = {.count = 4, .fps = 10};
    wb::NineSlice marks = sheet;
    marks.texture = tex(61);
    auto& sl = slider(s);
    auto& box = checkedBox(s);
    sl.setSkin("thumb", 0, wb::PartSkin{.skin = sheet});
    box.setSkin("indicator", 0, wb::PartSkin{.mark = marks});
    auto frameOf = [](const wb::DrawList& dl, wb::TextureId id) {
        const auto cmds = commandsWith(dl, id);
        REQUIRE(cmds.size() == 1);
        return static_cast<int>(std::floor(extentOf(dl, cmds[0]).uv.x * 64 / 16 + 0.01f));
    };
    const wb::DrawList& first = s.paint();
    CHECK(frameOf(first, tex(60)) == 0);
    CHECK(frameOf(first, tex(61)) == 0);
    wb::test::clearRedraw(s.ctx);
    s.ctx.update(0.1);
    CHECK(s.ctx.needsRedraw());
    const wb::DrawList& second = s.ctx.paintWindow(s.win);
    CHECK(frameOf(second, tex(60)) == 1);
    CHECK(frameOf(second, tex(61)) == 1);
    s.ctx.update(0.25);
    const wb::DrawList& third = s.ctx.paintWindow(s.win);
    CHECK(frameOf(third, tex(60)) == 3);
    CHECK(frameOf(third, tex(61)) == 3);
}
