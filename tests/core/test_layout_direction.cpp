// The layout direction: set on the Context or a widget, inherited as a theme is, laid out again on a
// change. Also languageDirection, and the helpers of src/core/mirror.hpp.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::detail {
// How many widgets Widget::layoutDirection has asked for a direction of their own, process-wide
// (widget.cpp).
std::uint64_t layoutDirectionSteps();
}  // namespace wb::detail

namespace {

using wb::LayoutDirection;
using wb::Rect;
using wb::Vec2;
using wb::test::CountingLeaf;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

struct Hooked : wb::Widget {
    int themes = 0, texts = 0;
    WB_TEST_NOINLINE void themeChanged() override { ++themes; }
    WB_TEST_NOINLINE void stringsChanged() override { ++texts; }
};

// Sets its direction while it is in no window yet.
struct OwnDirection : wb::Column {
    wb::Label& child;
    OwnDirection() : child(add<wb::Label>("x")) { setLayoutDirection(kRtl); }
};

// A widget of an app: a mark 10 wide at its left, which counts the clicks on it. With `mirrors` it
// asks mirrored() for the mark's place.
struct Marked : wb::Widget {
    bool mirrors = false;
    int hits = 0;
    Marked() { setInteractive(true); }
    Rect mark() const {
        const Rect r{bounds().x + 4, bounds().y, 10, bounds().h};
        return mirrors ? mirrored(r) : r;
    }
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {100, 20}; }
    WB_TEST_NOINLINE void paint(wb::Painter& p) override { p.fillRect(mark(), wb::Color{255, 0, 0, 255}); }
    WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p || p->action != wb::PointerAction::Down) return false;
        if (mark().contains(p->pos)) ++hits;
        return true;
    }
};

// The box of what is drawn in the colour of Marked's mark.
Rect redBox(const wb::DrawList& list) {
    const std::uint32_t red = wb::Color{255, 0, 0, 255}.packABGR();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : list.vertices) {
        if (v.color != red) continue;
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

// The item in w that opens `submenu`.
wb::MenuItem* opener(const wb::Widget& w, const wb::Menu& submenu) {
    for (const auto& c : w.children()) {
        if (auto* m = dynamic_cast<wb::MenuItem*>(c.get()); m && m->submenu() == &submenu) return m;
        if (wb::MenuItem* m = opener(*c, submenu)) return m;
    }
    return nullptr;
}

void click(wb::Context& ctx, wb::Window& win, Vec2 p) {
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p, 0, 1, 1, {}});
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p, 0, 1, 1, {}});
    ctx.update(0);
}

}  // namespace

TEST_CASE("layout direction: the direction is inherited") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& outer = win.root().add<wb::Column>();
    auto& inner = outer.add<wb::Column>();
    auto& leaf = inner.add<wb::Button>("x");
    auto& other = win.root().add<wb::Column>();
    CHECK(ctx.layoutDirection() == kLtr);
    CHECK(leaf.layoutDirection() == kLtr);

    SUBCASE("from the Context, in every window and in the overlay") {
        auto& second = ctx.createWindow({.size{100, 100}});
        ctx.setLayoutDirection(kRtl);
        CHECK(ctx.layoutDirection() == kRtl);
        CHECK(leaf.layoutDirection() == kRtl);
        CHECK(win.overlay().layoutDirection() == kRtl);
        CHECK(second.root().layoutDirection() == kRtl);
        CHECK(wb::detail::rtl(leaf));
        ctx.setLayoutDirection(kLtr);
        CHECK(leaf.layoutDirection() == kLtr);
        CHECK_FALSE(wb::detail::rtl(leaf));
    }
    SUBCASE("from the nearest widget that has one, and unset again") {
        CHECK(&outer.setLayoutDirection(kRtl) == &outer);
        CHECK(outer.layoutDirection() == kRtl);
        CHECK(leaf.layoutDirection() == kRtl);
        CHECK(other.layoutDirection() == kLtr);
        CHECK(win.root().layoutDirection() == kLtr);
        inner.setLayoutDirection(kLtr);
        CHECK(outer.layoutDirection() == kRtl);
        CHECK(leaf.layoutDirection() == kLtr);
        ctx.setLayoutDirection(kRtl);
        CHECK(leaf.layoutDirection() == kLtr);  // its own part keeps its own
        CHECK(other.layoutDirection() == kRtl);
        ctx.setLayoutDirection(kLtr);
        inner.setLayoutDirection(std::nullopt);
        CHECK(leaf.layoutDirection() == kRtl);
        outer.setLayoutDirection(std::nullopt);
        CHECK(leaf.layoutDirection() == kLtr);
    }
    SUBCASE("a popup, a menu and a tooltip follow the widget they belong to") {
        outer.setLayoutDirection(kRtl);
        auto& popup = win.overlay().add<wb::Popup>();
        auto& content = popup.add<wb::Label>("in it");
        CHECK(content.layoutDirection() == kLtr);  // it belongs to no widget yet
        popup.open(leaf);
        CHECK(content.layoutDirection() == kRtl);
        popup.open(other);
        CHECK(content.layoutDirection() == kLtr);

        auto& menu = win.overlay().add<wb::Menu>();
        auto& sub = menu.addSubmenu("More");
        auto& item = sub.addAction("Deep", [] {});
        menu.openAt(leaf, {10, 10});
        CHECK(menu.layoutDirection() == kRtl);
        ctx.update(0);
        wb::MenuItem* more = opener(menu, sub);
        REQUIRE(more != nullptr);
        sub.open(*more);
        CHECK(item.layoutDirection() == kRtl);
        menu.close();
        ctx.update(0);

        leaf.setTooltip("tip");
        ctx.update(0);
        win.showTooltip(leaf);
        REQUIRE(win.tooltipAnchor() == &leaf);
        const wb::Popup* tip = nullptr;
        for (const auto& c : win.overlay().children())
            if (const auto* p = dynamic_cast<const wb::Popup*>(c.get()); p && p->isOpen() && p->anchor() == &leaf) tip = p;
        REQUIRE(tip != nullptr);
        CHECK(tip->layoutDirection() == kRtl);
    }
    SUBCASE("a widget outside a Context is left to right, unless it has its own") {
        auto alone = std::make_unique<wb::Column>();
        auto& child = alone->add<wb::Label>("x");
        CHECK(child.layoutDirection() == kLtr);
        alone->setLayoutDirection(kRtl);
        CHECK(child.layoutDirection() == kRtl);
        // Set before it is in a window, in a Context where nothing was set.
        auto& own = win.root().add<OwnDirection>();
        CHECK(own.child.layoutDirection() == kRtl);
        CHECK(leaf.layoutDirection() == kLtr);
    }
    SUBCASE("a move takes the new parent's") {
        auto& moved = other.add<CountingLeaf>();
        outer.setLayoutDirection(kRtl);
        ctx.update(0);
        moved.reset();
        REQUIRE(moved.moveTo(inner));
        CHECK(moved.layoutDirection() == kRtl);
        ctx.update(0);
        CHECK(moved.arranges > 0);
        auto& second = ctx.createWindow({.size{100, 100}});
        REQUIRE(moved.moveTo(second.root()));
        CHECK(moved.layoutDirection() == kLtr);
    }
}

TEST_CASE("layout direction: a change lays out again") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& win2 = ctx.createWindow({.size{400, 300}});
    auto& part = win.root().add<wb::Column>();
    auto& deep = part.add<wb::Column>().add<CountingLeaf>();
    auto& beside = win.root().add<wb::Column>().add<CountingLeaf>();
    auto& far = win2.root().add<wb::Column>().add<CountingLeaf>();
    const auto settle = [&] {
        ctx.update(0);
        ctx.update(0);
        for (CountingLeaf* l : {&deep, &beside, &far}) l->reset();
        wb::test::clearRedraw(ctx);
        REQUIRE_FALSE(ctx.needsRedraw());
    };
    settle();

    SUBCASE("the Context's, in every window") {
        const std::uint64_t e1 = win.layoutEpoch(), e2 = win2.layoutEpoch();
        ctx.setLayoutDirection(kRtl);
        CHECK(ctx.needsRedraw());
        CHECK(win.layoutEpoch() != e1);
        CHECK(win2.layoutEpoch() != e2);
        ctx.update(0);
        CHECK(deep.arranges == 1);
        CHECK(beside.arranges == 1);
        CHECK(far.arranges == 1);
    }
    SUBCASE("a widget's, in its subtree") {
        part.setLayoutDirection(kRtl);
        CHECK(ctx.needsRedraw());
        ctx.update(0);
        CHECK(deep.arranges == 1);
        CHECK(beside.arranges == 0);
        CHECK(far.arranges == 0);
        settle();
        part.setLayoutDirection(std::nullopt);
        CHECK(ctx.needsRedraw());
        ctx.update(0);
        CHECK(deep.arranges == 1);
        CHECK(beside.arranges == 0);
    }
    SUBCASE("the popups that belong to the subtree, open or closed") {
        auto& anchor = part.add<wb::Button>("anchor");
        auto& popup = win.overlay().add<wb::Popup>();
        auto& content = popup.add<CountingLeaf>();
        auto& nested = win.overlay().add<wb::Popup>();
        auto& nestedContent = nested.add<CountingLeaf>();
        ctx.update(0);
        popup.open(anchor);
        nested.open(popup);
        settle();
        content.reset();
        nestedContent.reset();
        part.setLayoutDirection(kRtl);
        ctx.update(0);
        CHECK(content.arranges == 1);
        CHECK(nestedContent.arranges == 1);
        nested.close();
        popup.close();
        settle();
        content.reset();
        part.setLayoutDirection(kLtr);
        ctx.update(0);
        popup.open(anchor);
        ctx.update(0);
        CHECK(content.arranges == 1);
        CHECK(content.layoutDirection() == kLtr);
        // At a widget of another direction, also after the one before is gone.
        part.setLayoutDirection(kRtl);
        ctx.update(0);
        anchor.remove();
        ctx.update(0);
        content.reset();
        popup.open(beside);
        ctx.update(0);
        CHECK(content.arranges == 1);
        CHECK(content.layoutDirection() == kLtr);
    }
    SUBCASE("not when the direction stays the same") {
        ctx.setLayoutDirection(kLtr);
        part.setLayoutDirection(std::nullopt);
        part.setLayoutDirection(kLtr);  // its own now, but no other than before
        CHECK_FALSE(ctx.needsRedraw());
        ctx.setLayoutDirection(kRtl);
        CHECK(part.layoutDirection() == kLtr);
        settle();
        const std::uint64_t e = win.layoutEpoch();
        ctx.setLayoutDirection(kRtl);
        part.setLayoutDirection(kLtr);
        CHECK_FALSE(ctx.needsRedraw());
        CHECK(win.layoutEpoch() == e);
    }
    SUBCASE("without a new look or a call to themeChanged") {
        auto& hooked = part.add<Hooked>();
        settle();
        const int before = hooked.themes;
        ctx.setLayoutDirection(kRtl);
        ctx.update(0);
        part.setLayoutDirection(kLtr);
        ctx.update(0);
        CHECK(hooked.themes == before);
    }
    SUBCASE("a prepared frame is not used") {
        ctx.prepareFrame();
        REQUIRE(ctx.framePrepared());
        SUBCASE("the Context's") { ctx.setLayoutDirection(kRtl); }
        SUBCASE("a widget's") { part.setLayoutDirection(kRtl); }
        CHECK_FALSE(ctx.framePrepared());
    }
}

TEST_CASE("layout direction: until one is set no parents are walked") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    wb::Widget* w = &win.root();
    for (int i = 0; i < 10; ++i) w = &w->add<wb::Column>();
    std::uint64_t before = wb::detail::layoutDirectionSteps();
    CHECK(w->layoutDirection() == kLtr);
    CHECK(w->mirrored({1, 2, 3, 4}) == Rect{1, 2, 3, 4});
    ctx.setLayoutDirection(kLtr);  // no other than before
    win.root().setLayoutDirection(std::nullopt);
    CHECK(w->layoutDirection() == kLtr);
    CHECK(wb::detail::layoutDirectionSteps() == before);
    ctx.setLayoutDirection(kRtl);
    before = wb::detail::layoutDirectionSteps();
    CHECK(w->layoutDirection() == kRtl);
    CHECK(wb::detail::layoutDirectionSteps() == before + 11);  // the root and the ten
}

TEST_CASE("layout direction: setStrings does not change the direction") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& hooked = win.root().add<Hooked>();
    wb::Strings arabic;
    arabic.setLanguage("ar");
    ctx.setStrings(arabic);
    ctx.update(0);
    CHECK(hooked.texts == 1);
    CHECK(ctx.layoutDirection() == kLtr);
    CHECK(hooked.layoutDirection() == kLtr);
    ctx.setLayoutDirection(wb::languageDirection(ctx.strings().language()));
    CHECK(hooked.layoutDirection() == kRtl);
    ctx.setStrings({});
    ctx.update(0);
    CHECK(hooked.layoutDirection() == kRtl);
}

TEST_CASE("layout direction: languageDirection") {
    const auto rightToLeft = [](std::string_view tag) {
        CAPTURE(tag);
        CHECK(wb::languageDirection(tag) == kRtl);
    };
    const auto leftToRight = [](std::string_view tag) {
        CAPTURE(tag);
        CHECK(wb::languageDirection(tag) == kLtr);
    };
    for (const char* tag : {"ar", "he", "iw", "fa", "ur", "yi", "ps", "sd", "ug", "dv", "ckb", "syr"}) {
        rightToLeft(tag);
        std::string upper;
        for (const char* c = tag; *c; ++c) upper += static_cast<char>(*c - 'a' + 'A');
        rightToLeft(upper);
        rightToLeft(std::string(tag) + "-XX");
        rightToLeft(std::string(tag) + "_XX.UTF-8");
        leftToRight(std::string(tag) + "-Latn");
    }
    for (const char* tag : {"ar-EG", "he_IL", "AR-eg", "fa-IR-u-nu-latn", "ar-001", "ar.UTF-8"}) rightToLeft(tag);
    // A script decides first.
    for (const char* tag : {"az-Arab", "pa-Arab", "pa_arab_PK", "uz-ARAB-AF", "en-Hebr", "ff-Adlm", "ks"})
        rightToLeft(tag);
    for (const char* tag : {"ks-Deva", "ks-Deva-IN", "sd-Deva", "ku-Latn", "az-Latn", "ar-Latn-EG"}) leftToRight(tag);
    for (const char* tag : {"en", "", "en-US", "pt_BR", "zh-Hant-TW", "az", "pa", "C", "POSIX"}) leftToRight(tag);
    // What only looks like one: a longer word, an extension's own part, separators alone.
    for (const char* tag : {"arabic", "arab", "hebr", "a", "-", "--ar", "_ar", "-Arab", "en-u-nu-arab", "en-US-x-Arab", "\xD8\xB9"})
        leftToRight(tag);
}

TEST_CASE("layout direction: a custom widget") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& w = canvas.add<Marked>();
    ctx.update(0);
    const Rect box = w.bounds();
    REQUIRE(box.w == 100);
    const Rect left{box.x + 4, box.y, 10, box.h}, right{box.x + 86, box.y, 10, box.h};
    const auto worksAt = [&](Rect at, Rect notAt) {
        CHECK(w.bounds() == box);
        CHECK(redBox(ctx.paintWindow(win)) == at);
        w.hits = 0;
        click(ctx, win, at.center());
        CHECK(w.hits == 1);
        click(ctx, win, notAt.center());
        CHECK(w.hits == 1);
    };
    SUBCASE("that ignores the direction works as before") {
        worksAt(left, right);
        w.setLayoutDirection(kRtl);
        ctx.update(0);
        worksAt(left, right);
    }
    SUBCASE("that asks mirrored() works at the reflected place") {
        w.mirrors = true;
        worksAt(left, right);
        w.setLayoutDirection(kRtl);
        ctx.update(0);
        worksAt(right, left);
        CHECK(w.mirrored(w.mirrored(left)) == left);
        w.setLayoutDirection(kLtr);
        ctx.update(0);
        worksAt(left, right);
    }
}

TEST_CASE("layout direction: the internal helpers") {
    using namespace wb::detail;
    const Rect box{10, 20, 100, 50};
    CHECK(mirrorIn(box, {10, 25, 30, 5}) == Rect{80, 25, 30, 5});
    CHECK(mirrorIn(box, {-5, 25, 30, 5}) == Rect{95, 25, 30, 5});  // outside at one side, then at the other
    CHECK(mirrorIf(true, box, {10, 25, 30, 5}) == Rect{80, 25, 30, 5});
    CHECK(mirrorIf(false, box, {10, 25, 30, 5}) == Rect{10, 25, 30, 5});
    CHECK(sided(wb::Insets{1, 2, 3, 4}, true) == wb::Insets{3, 2, 1, 4});
    CHECK(sided(wb::Insets{1, 2, 3, 4}, false) == wb::Insets{1, 2, 3, 4});
    using wb::Align;
    CHECK(sided(Align::Start, true) == Align::End);
    CHECK(sided(Align::End, true) == Align::Start);
    CHECK(sided(Align::Center, true) == Align::Center);
    CHECK(sided(Align::Fill, true) == Align::Fill);
    CHECK(sided(Align::Start, false) == Align::Start);
    using wb::Key;
    CHECK(sided(Key::Left, true) == Key::Right);
    CHECK(sided(Key::Right, true) == Key::Left);
    CHECK(sided(Key::Up, true) == Key::Up);
    CHECK(sided(Key::Home, true) == Key::Home);
    CHECK(sided(Key::Left, false) == Key::Left);
    using B = wb::GamepadButton;
    CHECK(sided(B::DPadLeft, true) == B::DPadRight);
    CHECK(sided(B::DPadRight, true) == B::DPadLeft);
    CHECK(sided(B::LeftShoulder, true) == B::RightShoulder);
    CHECK(sided(B::RightShoulder, true) == B::LeftShoulder);
    CHECK(sided(B::DPadUp, true) == B::DPadUp);
    CHECK(sided(B::LeftTrigger, true) == B::LeftTrigger);
    CHECK(sided(B::DPadLeft, false) == B::DPadLeft);
}
