// Gap batch 9, gap 22: theme exit animations for Popup, Menu, Dialog, Toast and the tooltip.
// A theme that gives the surface's type an on-disappear animation opts in; closing changes every
// state at once and only the picture lingers, as a ghost, until the exit ends.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using wb::AnimProperty;
using wb::PointerAction;
using wb::PointerType;

namespace {

constexpr wb::Color kPopupBg{10, 200, 30, 255};
constexpr wb::Color kMenuBg{240, 140, 10, 255};
constexpr wb::Color kScrim{20, 30, 240, 200};
constexpr wb::Color kToastBg{200, 20, 180, 255};
constexpr wb::Color kTipBg{30, 220, 220, 255};

std::shared_ptr<wb::Animation> track(AnimProperty p, float from, float to, float seconds) {
    auto a = std::make_shared<wb::Animation>();
    a->name = "exit";
    a->tracks.push_back({.property = p, .duration = seconds,
                         .keys = {wb::AnimationKey{.at = 0, .value = from}, wb::AnimationKey{.at = 1, .value = to}}});
    return a;
}

// Opacity 1 to 0 over 0.2 s, linear.
std::shared_ptr<wb::Animation> fadeOut() { return track(AnimProperty::Opacity, 1, 0, 0.2f); }

// The dark theme with a background per surface type, and (when `exits`) the 0.2 s fade as each
// type's on-disappear.
std::shared_ptr<wb::Theme> testTheme(bool exits, std::shared_ptr<const wb::Animation> exit = fadeOut()) {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    const std::shared_ptr<const wb::Animation> a = exits ? std::move(exit) : nullptr;
    auto patch = [&](wb::Color bg) {
        wb::StylePatch p{.background = bg};
        if (a) p.onDisappear = a;
        return p;
    };
    t->rule({"Popup"}, patch(kPopupBg));
    t->rule({"Menu"}, patch(kMenuBg));
    t->rule({"Dialog"}, patch(kScrim));
    t->rule({"Toast"}, patch(kToastBg));
    t->rule({"Tooltip"}, patch(kTipBg));
    return t;
}

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

void pointer(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, int button = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, PointerType::Mouse, p, button});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    pointer(c, w, PointerAction::Down, p);
    pointer(c, w, PointerAction::Up, p);
}

void key(wb::Context& c, wb::Window& w, wb::Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, {}});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, {}});
    c.update(0);
}

std::uint32_t rgb(std::uint32_t abgr) { return abgr & 0x00FFFFFFu; }

// The largest alpha among painted vertices of colour c (its RGB), or -1 when none is painted.
int paintedAlpha(wb::Context& ctx, wb::Window& win, wb::Color c) {
    const std::uint32_t want = rgb(c.packABGR());
    int best = -1;
    for (const wb::Vertex& v : ctx.paintWindow(win).vertices)
        if (rgb(v.color) == want && static_cast<int>(v.color >> 24) > best) best = static_cast<int>(v.color >> 24);
    return best;
}

std::size_t countExiting(const wb::Widget& w) {
    std::size_t n = w.exiting() ? 1 : 0;
    for (const auto& c : w.children()) n += countExiting(*c);
    return n;
}
std::size_t countExiting(wb::Window& win) { return countExiting(win.root()) + countExiting(win.overlay()); }

wb::Widget* tooltipOf(wb::Window& win) {
    for (const auto& c : win.overlay().children())
        if (c->typeName() == "Tooltip") return c.get();
    return nullptr;
}

// A 400 x 300 window: an anchor button at the top left, a large button beneath where the
// popups open (it counts clicks), and a target for context menus at the bottom right.
struct Scene {
    wb::Context ctx;
    wb::Window* win = nullptr;
    wb::Canvas* canvas = nullptr;
    wb::Button* anchor = nullptr;
    wb::Button* beneath = nullptr;
    wb::Button* target = nullptr;
    int beneathClicks = 0;
    explicit Scene(std::shared_ptr<wb::Theme> t) {
        ctx.setTheme(std::move(t));
        win = &ctx.createWindow({.size{400, 300}});
        canvas = &win->root().add<wb::Canvas>();
        beneath = &canvas->add<wb::Button>("beneath");
        place(*beneath, {0, 30, 240, 180});
        beneath->onClick([this] { ++beneathClicks; });
        anchor = &canvas->add<wb::Button>("anchor");
        place(*anchor, {10, 4, 100, 20});
        target = &canvas->add<wb::Button>("target");
        place(*target, {300, 230, 90, 60});
        ctx.update(0);
    }
    wb::Popup& popup() {
        auto& p = win->overlay().add<wb::Popup>();
        p.layout().preferred = wb::Size{120, 80};
        p.add<wb::Button>("inner");
        return p;
    }
};

}  // namespace

TEST_CASE("a popup with an exit is closed at once but drawn until its exit ends") {
    Scene s(testTheme(true));
    wb::Popup& p = s.popup();
    int closed = 0;
    p.onClosed([&] { ++closed; });
    s.anchor->focus();
    p.open(*s.anchor);
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    auto* inner = dynamic_cast<wb::Button*>(p.children()[0].get());
    REQUIRE(inner);
    inner->focus();
    REQUIRE(inner->hasFocus());
    const wb::Rect area = p.bounds();
    CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == 255);

    p.close();
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
    CHECK(s.anchor->hasFocus());
    CHECK(p.exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == 255);  // the picture lingers, at its bounds
    CHECK(p.bounds() == area);
    // A click on its area reaches what is beneath.
    click(s.ctx, *s.win, area.center());
    CHECK(s.beneathClicks == 1);
    CHECK(closed == 1);

    s.ctx.update(0.1);
    CHECK(p.exiting());
    const int half = paintedAlpha(s.ctx, *s.win, kPopupBg);
    CHECK(half > 100);
    CHECK(half < 160);
    s.ctx.update(0.15);
    CHECK_FALSE(p.exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == -1);
    CHECK_FALSE(p.isOpen());
    CHECK(closed == 1);
}

TEST_CASE("with no on-disappear the close is immediate") {
    Scene s(testTheme(false));
    SUBCASE("Popup") {
        wb::Popup& p = s.popup();
        p.open(*s.anchor);
        s.ctx.update(0);
        p.close();
        CHECK_FALSE(p.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == -1);
    }
    SUBCASE("Menu") {
        auto& m = s.win->overlay().add<wb::Menu>();
        m.addAction("one", [] {});
        m.showBelow(*s.anchor);
        s.ctx.update(0);
        REQUIRE(paintedAlpha(s.ctx, *s.win, kMenuBg) == 255);
        m.close();
        CHECK_FALSE(m.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kMenuBg) == -1);
    }
    SUBCASE("Dialog") {
        auto& d = s.win->overlay().add<wb::Dialog>("Title");
        d.open();
        s.ctx.update(0);
        REQUIRE(paintedAlpha(s.ctx, *s.win, kScrim) == 200);
        d.accept();
        CHECK_FALSE(d.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kScrim) == -1);
    }
    SUBCASE("Toast") {
        wb::Toast& t = wb::notify(*s.win, "hello");
        s.ctx.update(0);
        REQUIRE(paintedAlpha(s.ctx, *s.win, kToastBg) == 255);
        bool gone = false;
        t.destroyed.connect([&] { gone = true; });
        t.close();
        CHECK(gone);
        CHECK(paintedAlpha(s.ctx, *s.win, kToastBg) == -1);
    }
    SUBCASE("Tooltip") {
        s.anchor->setTooltip("tip");
        s.win->showTooltip(*s.anchor);
        s.ctx.update(0);
        REQUIRE(paintedAlpha(s.ctx, *s.win, kTipBg) == 255);
        s.win->hideTooltip();
        REQUIRE(tooltipOf(*s.win));
        CHECK_FALSE(tooltipOf(*s.win)->exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kTipBg) == -1);
    }
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("an on-disappear for every widget leaves overlay closes immediate, a tag or code style opts in") {
    auto t = testTheme(false);
    t->rule({""}, {.onDisappear = fadeOut()});
    t->rule({"", "fading"}, {.onDisappear = fadeOut()});
    Scene s(t);
    wb::Popup& plain = s.popup();
    wb::Popup& tagged = s.popup();
    tagged.setTag("fading");
    plain.open(*s.anchor);
    s.ctx.update(0);
    plain.close();
    CHECK_FALSE(plain.exiting());
    tagged.open(*s.anchor);
    s.ctx.update(0);
    tagged.close();
    CHECK(tagged.exiting());
    // So does the popup's own code style.
    wb::Popup& patched = s.popup();
    patched.setStylePatch(wb::StylePatch{.onDisappear = fadeOut()});
    patched.open(*s.anchor);
    s.ctx.update(0);
    patched.close();
    CHECK(patched.exiting());
    // A widget the application hides itself still plays the rule for every widget.
    s.target->setVisible(false);
    CHECK(s.target->exiting());
}

TEST_CASE("a type rule opts in even when a rule for every widget names the same animation") {
    SUBCASE("a code-built theme sharing one animation") {
        auto t = testTheme(false);
        const std::shared_ptr<const wb::Animation> shared = fadeOut();
        t->rule({""}, {.onDisappear = shared});
        t->rule({"Popup"}, {.onDisappear = shared});
        Scene s(t);
        wb::Popup& p = s.popup();
        p.open(*s.anchor);
        s.ctx.update(0);
        p.close();
        CHECK(p.exiting());
    }
    SUBCASE("a theme file") {
        auto r = wb::parseTheme(R"(@base dark;
@animation fade-out { duration: 0.2; to { opacity: 0 } }
* { on-disappear: fade-out }
Menu, Popup { on-disappear: fade-out }
)");
        for (const auto& d : r.diagnostics) MESSAGE(d.message);
        REQUIRE(r.ok());
        Scene s(r.theme);
        wb::Popup& p = s.popup();
        p.open(*s.anchor);
        auto& m = s.win->overlay().add<wb::Menu>();
        m.addAction("one", [] {});
        s.ctx.update(0);
        p.close();
        CHECK(p.exiting());
        m.showBelow(*s.anchor);
        s.ctx.update(0);
        m.close();
        CHECK(m.exiting());
        // A type without a rule of its own still closes at once.
        auto& d = s.win->overlay().add<wb::Dialog>("Title");
        d.open();
        s.ctx.update(0);
        d.accept();
        CHECK_FALSE(d.exiting());
    }
}

TEST_CASE("a dialog's scrim fades with its exit and blocks nothing") {
    // A slide (no opacity track) still fades the scrim, over the exit's time.
    for (const bool opacityExit : {true, false}) {
        CAPTURE(opacityExit);
        Scene s(testTheme(true, opacityExit ? fadeOut() : track(AnimProperty::TranslateY, 0, 10, 0.2f)));
        auto& d = s.win->overlay().add<wb::Dialog>("Title");
        d.add<wb::Label>("body");
        std::vector<int> finished;
        d.finished.connect([&](int r) { finished.push_back(r); });
        s.anchor->focus();
        d.open();
        s.ctx.update(0);
        REQUIRE(d.isOpen());
        REQUIRE(paintedAlpha(s.ctx, *s.win, kScrim) == 200);

        d.accept();
        CHECK_FALSE(d.isOpen());
        CHECK(s.win->modal() == nullptr);
        CHECK(finished == std::vector<int>{wb::Dialog::Accepted});
        CHECK(s.anchor->hasFocus());
        CHECK(d.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kScrim) == 200);
        // The scrim blocks nothing: a click reaches the button beneath it.
        click(s.ctx, *s.win, {120, 190});
        CHECK(s.beneathClicks == 1);

        s.ctx.update(0.1);
        CHECK(d.exiting());
        const int half = paintedAlpha(s.ctx, *s.win, kScrim);
        CHECK(half > 0);
        CHECK(half < 120);
        s.ctx.update(0.15);
        CHECK_FALSE(d.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kScrim) == -1);
        CHECK(finished.size() == 1);
    }
}

TEST_CASE("a menu chain closes with exits and a new context menu opens at once") {
    Scene s(testTheme(true));
    auto& m = s.win->overlay().add<wb::Menu>();
    wb::Menu& sub = m.addSubmenu("More");
    sub.addAction("Leaf", [] {});
    m.addAction("Plain", [] {});
    auto& cm = s.win->overlay().add<wb::Menu>();
    cm.addAction("Context", [] {});
    s.target->setContextMenu(&cm);
    s.ctx.update(0);
    m.showBelow(*s.anchor, true);
    s.ctx.update(0);
    key(s.ctx, *s.win, wb::Key::Right);
    REQUIRE(sub.isOpen());
    REQUIRE(m.isOpen());

    // A secondary press outside the chain closes it, and the same press opens the context menu.
    pointer(s.ctx, *s.win, PointerAction::Down, s.target->bounds().center(), 2);
    CHECK_FALSE(m.isOpen());
    CHECK_FALSE(sub.isOpen());
    CHECK(m.exiting());
    CHECK(sub.exiting());
    CHECK(cm.isOpen());
    CHECK_FALSE(cm.exiting());
    pointer(s.ctx, *s.win, PointerAction::Up, s.target->bounds().center(), 2);
    CHECK(cm.isOpen());

    s.ctx.update(0.25);
    CHECK_FALSE(m.exiting());
    CHECK_FALSE(sub.exiting());
    CHECK(cm.isOpen());
    cm.close();
    CHECK(cm.exiting());
    s.ctx.update(0.25);
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("a toast closed by its timer and by close() plays its exit") {
    Scene s(testTheme(true));
    wb::Toast& older = wb::notify(*s.win, "older", {.seconds = 1});
    wb::Toast& newer = wb::notify(*s.win, "newer", {.seconds = 10});
    s.ctx.update(0);
    // Newest at the bottom: the newer toast holds the bottom place.
    const wb::Rect bottom = newer.bounds();
    REQUIRE(older.bounds().y < bottom.y);
    int newerClosed = 0, olderClosed = 0;
    bool newerGone = false, olderGone = false;
    newer.closed.connect([&] { ++newerClosed; });
    older.closed.connect([&] { ++olderClosed; });
    newer.destroyed.connect([&] { newerGone = true; });
    older.destroyed.connect([&] { olderGone = true; });

    SUBCASE("close()") {
        newer.close();
        CHECK(newerClosed == 1);
        REQUIRE_FALSE(newerGone);
        CHECK(newer.exiting());
        CHECK_FALSE(newer.visible());
        // The stack restacks at once: the older toast moves into the freed place.
        s.ctx.update(0);
        CHECK(older.bounds().y == doctest::Approx(bottom.y));
        CHECK(newer.bounds() == bottom);  // the ghost stays where it was
        CHECK(paintedAlpha(s.ctx, *s.win, kToastBg) == 255);
        s.ctx.update(0.25);
        CHECK(newerGone);
        CHECK(newerClosed == 1);
    }
    SUBCASE("the timer") {
        // The timer fires in the second update, whose step advances the new exit by 0.02 s.
        s.ctx.update(0.99);
        CHECK(olderClosed == 0);
        s.ctx.update(0.02);
        CHECK(olderClosed == 1);
        REQUIRE_FALSE(olderGone);
        CHECK(older.exiting());
        s.ctx.update(0.1);
        CHECK(older.exiting());
        s.ctx.update(0.15);
        CHECK(olderGone);
        CHECK(olderClosed == 1);
    }
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("a tooltip hides with its exit") {
    Scene s(testTheme(true));
    s.anchor->setTooltip("tip");
    s.win->showTooltip(*s.anchor);
    s.ctx.update(0);
    wb::Widget* tip = tooltipOf(*s.win);
    REQUIRE(tip);
    REQUIRE(s.win->tooltipAnchor() == s.anchor);
    s.win->hideTooltip();
    CHECK(s.win->tooltipAnchor() == nullptr);
    CHECK_FALSE(tip->visible());
    CHECK(tip->exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kTipBg) == 255);
    s.ctx.update(0.1);
    CHECK(tip->exiting());
    s.ctx.update(0.15);
    CHECK_FALSE(tip->exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kTipBg) == -1);

    // Shown again during its exit: the tooltip opens fresh.
    s.win->showTooltip(*s.anchor);
    s.ctx.update(0);
    s.win->hideTooltip();
    s.ctx.update(0.1);
    s.win->showTooltip(*s.anchor);
    CHECK_FALSE(tip->exiting());
    CHECK(tip->visible());
    s.ctx.update(0);
    CHECK(paintedAlpha(s.ctx, *s.win, kTipBg) == 255);
}

TEST_CASE("a content tooltip's ghost paints its content until the exit ends") {
    constexpr wb::Color kContent{250, 250, 20, 255};
    Scene s(testTheme(true));
    std::vector<wb::Widget*> made;
    bool firstGone = false;
    s.anchor->setTooltipContent([&] {
        auto w = std::make_unique<wb::Panel>();
        w->layout().preferred = wb::Size{60, 30};
        w->setStylePatch(wb::StylePatch{.background = kContent});
        made.push_back(w.get());
        if (made.size() == 1) w->destroyed.connect([&] { firstGone = true; });
        return w;
    });
    s.win->showTooltip(*s.anchor);
    s.ctx.update(0);
    REQUIRE(made.size() == 1);
    REQUIRE(paintedAlpha(s.ctx, *s.win, kContent) == 255);
    s.win->hideTooltip();
    s.ctx.update(0.1);
    REQUIRE(tooltipOf(*s.win)->exiting());
    CHECK_FALSE(firstGone);
    const int half = paintedAlpha(s.ctx, *s.win, kContent);
    CHECK(half > 100);
    CHECK(half < 160);

    SUBCASE("the content goes when the exit ends") {
        s.ctx.update(0.15);
        CHECK_FALSE(tooltipOf(*s.win)->exiting());
        s.ctx.update(0);
        CHECK(firstGone);
        CHECK(paintedAlpha(s.ctx, *s.win, kContent) == -1);
    }
    SUBCASE("a new tooltip during the exit removes the old content") {
        s.win->showTooltip(*s.anchor);
        s.ctx.update(0);
        CHECK(firstGone);
        REQUIRE(made.size() == 2);
        CHECK_FALSE(tooltipOf(*s.win)->exiting());
        CHECK(made[1]->parent() == tooltipOf(*s.win));
        CHECK(paintedAlpha(s.ctx, *s.win, kContent) == 255);
        s.win->hideTooltip();
        s.ctx.update(0.3);
        s.ctx.update(0);
    }
    SUBCASE("destroying the window during the exit") {
        s.ctx.destroyWindow(*s.win);
        s.ctx.update(0);
        CHECK(firstGone);
    }
}

TEST_CASE("re-opening during the exit opens fresh with no ghost left") {
    Scene s(testTheme(true));
    SUBCASE("Popup") {
        wb::Popup& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        p.open(*s.anchor);
        s.ctx.update(0);
        p.close();
        s.ctx.update(0.1);
        REQUIRE(p.exiting());
        p.open(*s.anchor);
        CHECK(p.isOpen());
        CHECK_FALSE(p.exiting());
        s.ctx.update(0);
        CHECK(p.opacity() == 1.f);
        CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == 255);
        s.ctx.update(0.3);
        CHECK(p.isOpen());
        CHECK(closed == 1);
        // It is the live surface: a click on it does not reach beneath, a click outside closes it.
        click(s.ctx, *s.win, p.bounds().center());
        CHECK(s.beneathClicks == 0);
        CHECK(p.isOpen());
    }
    SUBCASE("Dialog") {
        auto& d = s.win->overlay().add<wb::Dialog>("Title");
        d.open();
        s.ctx.update(0);
        d.reject();
        s.ctx.update(0.1);
        REQUIRE(d.exiting());
        d.open();
        CHECK(d.isOpen());
        CHECK_FALSE(d.exiting());
        CHECK(s.win->modal() == &d);
        s.ctx.update(0);
        CHECK(paintedAlpha(s.ctx, *s.win, kScrim) == 200);
        click(s.ctx, *s.win, {120, 190});
        CHECK(s.beneathClicks == 0);
    }
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("destroying the popup, its anchor or its owner during the exit") {
    Scene s(testTheme(true));
    SUBCASE("the popup") {
        wb::Popup& p = s.popup();
        bool gone = false;
        p.destroyed.connect([&] { gone = true; });
        p.open(*s.anchor);
        s.ctx.update(0);
        p.close();
        s.ctx.update(0.05);
        REQUIRE(p.exiting());
        p.remove();
        s.ctx.update(0);
        CHECK(gone);
        s.ctx.update(0.25);
    }
    SUBCASE("its anchor") {
        wb::Popup& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        p.open(*s.anchor);
        s.ctx.update(0);
        p.close();
        s.ctx.update(0.05);
        REQUIRE(p.exiting());
        s.anchor->remove();
        s.ctx.update(0);
        CHECK(p.anchor() == nullptr);
        CHECK_FALSE(p.isOpen());
        s.ctx.update(0.25);
        CHECK_FALSE(p.exiting());
        CHECK(closed == 1);
        CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == -1);
    }
    SUBCASE("its owner") {
        wb::Popup& owner = s.popup();
        wb::Popup& sub = s.popup();
        sub.setOwner(&owner);
        bool ownerGone = false;
        owner.destroyed.connect([&] { ownerGone = true; });
        owner.open(*s.anchor);
        s.ctx.update(0);
        sub.open(*owner.children()[0]);
        s.ctx.update(0);
        owner.close();
        CHECK(owner.exiting());
        CHECK(sub.exiting());
        s.ctx.update(0.05);
        owner.remove();
        s.ctx.update(0);
        CHECK(ownerGone);
        CHECK(sub.owner() == nullptr);
        s.ctx.update(0.25);
        CHECK_FALSE(sub.exiting());
    }
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("reduced motion skips overlay exits") {
    Scene s(testTheme(true));
    s.ctx.setSystemReducedMotion(true);
    wb::Popup& p = s.popup();
    p.open(*s.anchor);
    auto& d = s.win->overlay().add<wb::Dialog>("Title");
    s.ctx.update(0);
    s.ctx.update(0);
    p.close();
    s.ctx.update(0);
    CHECK_FALSE(p.exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kPopupBg) == -1);
    d.open();
    s.ctx.update(0);
    d.accept();
    s.ctx.update(0);
    CHECK_FALSE(d.exiting());
    CHECK(paintedAlpha(s.ctx, *s.win, kScrim) == -1);
    bool gone = false;
    wb::Toast& t = wb::notify(*s.win, "hello");
    t.destroyed.connect([&] { gone = true; });
    s.ctx.update(0);
    t.close();
    s.ctx.update(0);
    s.ctx.update(0);
    CHECK(gone);
    CHECK(countExiting(*s.win) == 0);
}

TEST_CASE("an overlay exit runs on its subtree's time scale and holds at 0 until thawed") {
    Scene s(testTheme(true));
    auto& m = s.win->overlay().add<wb::Menu>();
    m.addAction("Plain", [] {});
    s.ctx.update(0);

    SUBCASE("a subtree scale of 0.5 takes twice as long") {
        m.setTimeScale(0.5f);
        m.showBelow(*s.anchor, true);
        s.ctx.update(0);
        m.close();
        REQUIRE(m.exiting());
        s.ctx.update(0.3f);  // 0.15 s of the 0.2 s exit
        CHECK(m.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kMenuBg) > 0);
        s.ctx.update(0.15f);  // 0.225 s
        CHECK_FALSE(m.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kMenuBg) == -1);
    }
    SUBCASE("a subtree scale of 0 holds the ghost, painted and inert, until thawed") {
        m.setTimeScale(0.f);
        m.showBelow(*s.anchor, true);
        s.ctx.update(0);
        const wb::Rect area = m.bounds();
        m.close();
        for (int i = 0; i < 5; ++i) s.ctx.update(1.f);  // past kMaxExitSeconds of app time
        CHECK(m.exiting());
        CHECK(paintedAlpha(s.ctx, *s.win, kMenuBg) == 255);
        click(s.ctx, *s.win, area.center());
        CHECK(s.beneathClicks == 1);  // inert: the click reaches what is beneath
        m.setTimeScale(1.f);
        s.ctx.update(0.25f);
        CHECK_FALSE(m.exiting());
        CHECK(countExiting(*s.win) == 0);
    }
    SUBCASE("the Animator's global scale of 0 holds it too") {
        m.showBelow(*s.anchor, true);
        s.ctx.update(0);
        s.ctx.animator().setTimeScale(0.f);
        m.close();
        for (int i = 0; i < 5; ++i) s.ctx.update(1.f);
        CHECK(m.exiting());
        s.ctx.animator().setTimeScale(1.f);
        s.ctx.update(0.25f);
        CHECK_FALSE(m.exiting());
    }
}
