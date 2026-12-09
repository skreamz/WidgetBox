#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

// Layer 3a triggers: on-appear, on-enter and on-leave, on-disappear (exits that defer hiding and
// removal), and theme changes that restart the running theme animations by name.

using doctest::Approx;
using wb::AnimProperty;
using wb::PointerAction;
using wb::PointerType;
using wb::Transition;

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

using AnimPtr = std::shared_ptr<const wb::Animation>;

wb::AnimationTrack track(AnimProperty p, float from, float to, float seconds, std::string custom = {}) {
    return {.property = p, .custom = std::move(custom), .duration = seconds,
            .keys = {wb::AnimationKey{.at = 0, .value = from}, wb::AnimationKey{.at = 1, .value = to}}};
}

std::shared_ptr<wb::Animation> anim(std::string name, std::vector<wb::AnimationTrack> tracks, int repeat = 0) {
    auto a = std::make_shared<wb::Animation>();
    a->name = std::move(name);
    a->tracks = std::move(tracks);
    a->repeat = repeat;
    return a;
}

// Opacity 0 to 1 over 1 s, linear.
std::shared_ptr<wb::Animation> fade() { return anim("fade", {track(AnimProperty::Opacity, 0, 1, 1)}); }
// Opacity 1 to 0 over 0.5 s.
std::shared_ptr<wb::Animation> out(int repeat = 0) {
    return anim("out", {track(AnimProperty::Opacity, 1, 0, 0.5f)}, repeat);
}

std::shared_ptr<wb::Theme> darkCopy() { return std::make_shared<wb::Theme>(*wb::themes::dark()); }

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

void ptr(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0});
    c.update(0);
}

std::uint32_t alpha(std::uint32_t abgr) { return abgr >> 24; }
std::uint32_t rgb(std::uint32_t abgr) { return abgr & 0x00FFFFFFu; }

// The largest alpha among painted vertices of colour c (its RGB), or -1 when none is painted.
int paintedAlpha(wb::Context& ctx, wb::Window& win, wb::Color c) {
    const std::uint32_t want = rgb(c.packABGR());
    int best = -1;
    for (const wb::Vertex& v : ctx.paintWindow(win).vertices)
        if (rgb(v.color) == want && static_cast<int>(alpha(v.color)) > best) best = static_cast<int>(alpha(v.color));
    return best;
}

std::size_t countExiting(const wb::Widget& w) {
    std::size_t n = w.exiting() ? 1 : 0;
    for (const auto& c : w.children()) n += countExiting(*c);
    return n;
}
std::size_t countType(const wb::Widget& w, std::string_view type) {
    std::size_t n = w.typeName() == type ? 1 : 0;
    for (const auto& c : w.children()) n += countType(*c, type);
    return n;
}
std::size_t countExiting(wb::Window& win) { return countExiting(win.root()) + countExiting(win.overlay()); }

// Exposes Widget::removalPendingFor.
struct Probe : wb::Canvas {
    bool pending(const wb::Widget& w) const { return removalPendingFor(w); }
};

// A Canvas in a 400 x 300 window under `theme`, laid out once.
struct Scene {
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme;
    wb::Window* win = nullptr;
    Probe* canvas = nullptr;
    explicit Scene(std::shared_ptr<wb::Theme> t) : theme(std::move(t)) {
        ctx.setTheme(theme);
        win = &ctx.createWindow({.size{400, 300}});
        canvas = &win->root().add<Probe>();
        ctx.update(0);
    }
    template <class T, class... A>
    T& add(wb::Rect r, A&&... args) {
        T& w = canvas->add<T>(std::forward<A>(args)...);
        place(w, r);
        return w;
    }
};

}  // namespace

TEST_CASE("triggers resolve by cascade and an engaged null clears them") {
    auto t = darkCopy();
    const AnimPtr f = fade();
    t->rule({"Panel"}, {.onAppear = f, .onLeave = f});
    t->rule({"Panel", "plain"}, {.onAppear = AnimPtr{}});
    CHECK(t->resolve("Panel", "", 0).triggers.appear == f);
    CHECK(t->resolve("Panel", "plain", 0).triggers.appear == nullptr);
    CHECK(t->resolve("Panel", "plain", 0).triggers.leave == f);  // only the engaged one clears
    CHECK(t->resolve("Button", "", 0).triggers == wb::AnimationTriggers{});
    // lerp snaps the triggers and the ease at the midpoint.
    wb::Style a, b;
    b.triggers.enter = f;
    b.transitionEase = wb::Ease::OutBack;
    CHECK(wb::lerp(a, b, 0.4f).triggers.enter == nullptr);
    CHECK(wb::lerp(a, b, 0.4f).transitionEase == wb::Easing{wb::Ease::Smoothstep});
    CHECK(wb::lerp(a, b, 0.5f).triggers.enter == f);
    CHECK(wb::lerp(a, b, 0.5f).transitionEase == wb::Easing{wb::Ease::OutBack});
}

TEST_CASE("themes hold named animations") {
    wb::Theme t(wb::themes::darkTokens());
    const auto g0 = t.generation();
    t.setAnimation(fade());
    CHECK(t.generation() != g0);
    t.setAnimation(nullptr);
    t.setAnimation(anim("", {track(AnimProperty::Opacity, 0, 1, 1)}));
    t.setAnimation(out());
    CHECK(t.animationNames() == std::vector<std::string>{"fade", "out"});
    REQUIRE(t.animation("fade"));
    CHECK(t.animation("fade")->tracks.size() == 1);
    CHECK(t.animation("missing") == nullptr);
    const auto replacement = anim("fade", {});
    t.setAnimation(replacement);
    CHECK(t.animation("fade") == replacement);
    wb::Theme copy(t);
    CHECK(copy.animation("fade") == replacement);
    wb::Theme other(wb::themes::lightTokens());
    other = t;
    CHECK(other.animationNames().size() == 2);
    wb::Theme empty(wb::themes::darkTokens());
    other.assign(empty);
    CHECK(other.animationNames().empty());
}

TEST_CASE("on-appear plays when a widget is added, before its first paint") {
    auto t = darkCopy();
    t->rule({"Panel", "pop"}, {.background = kRed, .onAppear = fade()});
    Scene s(t);
    auto& p = s.canvas->add<wb::Panel>();
    p.setTag("pop");
    place(p, {0, 0, 100, 50});
    CHECK(p.opacity() == 1);  // nothing starts before the update
    s.ctx.update(0);
    CHECK(p.opacity() == 0);
    CHECK(paintedAlpha(s.ctx, *s.win, kRed) == -1);  // fully transparent: culled
    s.ctx.update(0.5);
    CHECK(p.opacity() == Approx(0.5));
    const int a = paintedAlpha(s.ctx, *s.win, kRed);
    CHECK(a >= 127);
    CHECK(a <= 128);
    s.ctx.update(0.5);
    CHECK(p.opacity() == 1);
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("on-appear plays for each newly visible widget of a shown subtree") {
    auto t = darkCopy();
    t->rule({"Panel", "pop"}, {.onAppear = fade()});
    Scene s(t);
    auto& host = s.add<wb::Column>({0, 0, 200, 200});
    host.setVisible(false);
    auto& a = host.add<wb::Panel>();
    a.setTag("pop");
    auto& b = host.add<wb::Panel>();
    b.setTag("pop");
    auto& hidden = host.add<wb::Panel>();
    hidden.setTag("pop");
    hidden.setVisible(false);
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 0);  // hidden: nothing appears
    host.setVisible(true);
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 2);
    CHECK(a.opacity() == 0);
    CHECK(b.opacity() == 0);
    CHECK(hidden.opacity() == 1);  // hidden itself: not newly visible
    s.ctx.update(0.25);
    CHECK(a.opacity() == Approx(0.25));
    CHECK(b.opacity() == Approx(0.25));
}

TEST_CASE("a move between visible parents of one window does not replay appear") {
    auto t = darkCopy();
    t->rule({"Panel", "pop"}, {.onAppear = fade()});
    Scene s(t);
    auto& left = s.add<wb::Column>({0, 0, 100, 100});
    auto& right = s.add<wb::Column>({100, 0, 100, 100});
    auto& hiddenParent = s.add<wb::Column>({200, 0, 100, 100});
    hiddenParent.setVisible(false);
    auto& p = left.add<wb::Panel>();
    p.setTag("pop");
    s.ctx.update(0);
    s.ctx.update(1);
    REQUIRE(s.ctx.animator().running() == 0);
    CHECK(p.moveTo(right));
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 0);
    CHECK(p.opacity() == 1);
    // Under a hidden parent, then back under a visible one: it appears again.
    CHECK(p.moveTo(hiddenParent));
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 0);
    CHECK(p.moveTo(left));
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 1);
    CHECK(p.opacity() == 0);
    // To another window: it appears there.
    s.ctx.update(1);
    auto& win2 = s.ctx.createWindow({.size{200, 200}});
    auto& col2 = win2.root().add<wb::Column>();
    s.ctx.update(0);
    CHECK(p.moveTo(col2));
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 1);
    CHECK(p.opacity() == 0);
}

TEST_CASE("on-enter and on-leave follow the state cascade") {
    auto t = darkCopy();
    const auto a = anim("wiggle", {track(AnimProperty::Rotate, 5, 5, 1)});
    const auto b = anim("settle", {track(AnimProperty::TranslateY, 7, 7, 1)});
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = a, .onLeave = b});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    const auto& stats = s.ctx.animator().stats();
    const auto started = stats.instancesStarted;
    wb::test::setState(button, wb::WidgetState::Hovered);
    s.ctx.update(0);
    CHECK(stats.instancesStarted == started + 1);
    CHECK(button.renderTransform().rotate == 5);
    CHECK(button.renderTransform().translate.y == 0);
    wb::test::setState(button, wb::WidgetState::Hovered | wb::WidgetState::Pressed);
    s.ctx.update(0);
    CHECK(stats.instancesStarted == started + 1);  // the same enter and leave: neither again
    wb::test::setState(button, wb::WidgetState::Normal);
    s.ctx.update(0);
    CHECK(stats.instancesStarted == started + 2);
    CHECK(button.renderTransform().translate.y == 7);
}

TEST_CASE("transition-ease shapes state transitions") {
    auto t = darkCopy();
    t->rule({"Button"}, {.background = kRed, .transitionSeconds = 1, .transitionEase = wb::Ease::Linear});
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.background = kBlue});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    CHECK(button.style().transitionEase == wb::Easing{wb::Ease::Linear});
    wb::test::setState(button, wb::WidgetState::Hovered);
    s.ctx.update(0);
    s.ctx.update(0.25);
    CHECK(button.style().background == wb::lerp(kRed, kBlue, 0.25f));
    // The default is today's smoothstep.
    CHECK(wb::Style{}.transitionEase == wb::Easing{wb::Ease::Smoothstep});
}

TEST_CASE("setVisible(false) plays the exit on a ghost") {
    auto t = darkCopy();
    t->rule({"Button"}, {.background = kRed, .onDisappear = out()});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    button.focus();
    REQUIRE(button.hasFocus());
    int blurred = 0;
    button.blurred.connect([&] { ++blurred; });
    const wb::Rect bounds = button.bounds();
    button.setVisible(false);
    CHECK_FALSE(button.visible());
    CHECK(button.exiting());
    CHECK(blurred == 1);
    CHECK_FALSE(button.hasFocus());
    ptr(s.ctx, *s.win, PointerAction::Move, {50, 10});
    CHECK((button.state() & wb::WidgetState::Hovered) == 0);
    CHECK(paintedAlpha(s.ctx, *s.win, kRed) == 255);  // painted at full opacity, at its bounds
    CHECK(button.bounds() == bounds);
    s.ctx.update(0.25);
    CHECK(button.exiting());
    CHECK(button.opacity() == Approx(0.5));
    s.ctx.update(0.25);
    CHECK_FALSE(button.exiting());
    CHECK(button.opacity() == 1);  // exits restore what they changed
    CHECK(paintedAlpha(s.ctx, *s.win, kRed) == -1);
    CHECK_FALSE(button.visible());
}

TEST_CASE("remove() waits for the exit") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    auto& other = s.add<wb::Column>({0, 50, 100, 20});
    s.ctx.update(0);
    bool destroyed = false;
    button.destroyed.connect([&] { destroyed = true; });
    button.remove();
    CHECK_FALSE(destroyed);
    CHECK(button.exiting());
    CHECK_FALSE(button.visible());
    CHECK(s.canvas->children().size() == 2);
    CHECK(s.canvas->pending(button));
    CHECK_FALSE(button.moveTo(other));
    s.ctx.update(0.25);
    CHECK_FALSE(destroyed);
    CHECK(s.canvas->children().size() == 2);
    s.ctx.update(0.25);
    CHECK(destroyed);
    CHECK(s.canvas->children().size() == 1);
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("remove() during an exit removes at once") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    auto& hidden = s.add<wb::Button>({0, 30, 100, 20}, "go");
    s.ctx.update(0);
    bool destroyed = false, hiddenDestroyed = false;
    button.destroyed.connect([&] { destroyed = true; });
    hidden.destroyed.connect([&] { hiddenDestroyed = true; });
    button.remove();
    REQUIRE(button.exiting());
    s.ctx.update(0.1);
    button.remove();
    CHECK(destroyed);
    // A hide's ghost removed: at once too.
    hidden.setVisible(false);
    REQUIRE(hidden.exiting());
    hidden.remove();
    CHECK(hiddenDestroyed);
    CHECK(s.canvas->children().empty());
    CHECK(s.ctx.animator().running() == 0);
    s.ctx.update(1);
}

TEST_CASE("remove(Transition::Immediate) skips the exit") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    auto& hidden = s.add<wb::Button>({0, 30, 100, 20}, "go");
    s.ctx.update(0);
    bool destroyed = false;
    button.destroyed.connect([&] { destroyed = true; });
    button.remove(Transition::Immediate);
    CHECK(destroyed);
    hidden.setVisible(false, Transition::Immediate);
    CHECK_FALSE(hidden.exiting());
    CHECK(s.ctx.animator().running() == 0);
    // An Immediate hide of a ghost ends its exit.
    hidden.setVisible(true);
    s.ctx.update(0);
    hidden.setVisible(false);
    REQUIRE(hidden.exiting());
    hidden.setVisible(false, Transition::Immediate);
    CHECK_FALSE(hidden.exiting());
    CHECK(hidden.opacity() == 1);
}

TEST_CASE("setVisible(true) during an exit cancels it and replays appear") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onAppear = fade(), .onDisappear = out()});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    s.ctx.update(1);  // the appear ends
    REQUIRE(button.opacity() == 1);
    button.setVisible(false);
    s.ctx.update(0.25);
    REQUIRE(button.opacity() == Approx(0.5));
    button.setVisible(true);
    CHECK(button.visible());
    CHECK_FALSE(button.exiting());
    CHECK(button.opacity() == 1);  // the exit's values restored
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 1);
    CHECK(button.opacity() == 0);
    s.ctx.update(0.5);
    CHECK(button.opacity() == Approx(0.5));
    // During a removal's exit, showing it does not bring it back: it is removed at once.
    bool destroyed = false;
    button.destroyed.connect([&] { destroyed = true; });
    button.remove();
    REQUIRE(button.exiting());
    button.setVisible(true);
    CHECK(destroyed);
}

TEST_CASE("an endless exit is cut at kMaxExitSeconds") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out(-1)});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    bool destroyed = false;
    button.destroyed.connect([&] { destroyed = true; });
    button.remove();
    static_assert(wb::Animator::kMaxExitSeconds == 5.f);
    for (int i = 0; i < 4; ++i) {
        s.ctx.update(1);
        CHECK_FALSE(destroyed);
    }
    s.ctx.update(0.999);
    CHECK_FALSE(destroyed);
    s.ctx.update(0.001);
    CHECK(destroyed);
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("removing the parent of an exiting widget tears both down at once") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& parent = s.add<wb::Column>({0, 0, 200, 100});
    auto& button = parent.add<wb::Button>("go");
    auto& hidden = parent.add<wb::Button>("go");
    s.ctx.update(0);
    int destroyed = 0;
    button.destroyed.connect([&] { ++destroyed; });
    hidden.destroyed.connect([&] { ++destroyed; });
    parent.destroyed.connect([&] { ++destroyed; });
    button.remove();
    hidden.setVisible(false);
    REQUIRE(button.exiting());
    REQUIRE(hidden.exiting());
    parent.remove();
    CHECK(destroyed == 3);
    CHECK(s.ctx.animator().running() == 0);
    s.ctx.update(1);
    CHECK(destroyed == 3);
}

TEST_CASE("destroying the Context mid-exit is safe") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onAppear = fade(), .onDisappear = out(-1)});
    auto ctx = std::make_unique<wb::Context>();
    ctx->setTheme(t);
    auto& win = ctx->createWindow({.size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& a = col.add<wb::Button>("a");
    auto& b = col.add<wb::Button>("b");
    auto& c = col.add<wb::Button>("c");
    ctx->update(0);
    int destroyed = 0;
    for (wb::Widget* w : {static_cast<wb::Widget*>(&a), static_cast<wb::Widget*>(&b), static_cast<wb::Widget*>(&c)})
        w->destroyed.connect([&] { ++destroyed; });
    a.remove();
    b.setVisible(false);
    ctx->update(0.1);
    REQUIRE(a.exiting());
    REQUIRE(b.exiting());
    // Queued to appear, never updated. Siblings are torn down back to front: its destroyed
    // handler removing a sibling during the teardown starts no exit.
    auto& late = col.add<wb::Button>("late");
    late.destroyed.connect([&] { c.remove(); });
    ctx.reset();
    CHECK(destroyed == 3);
}

TEST_CASE("the toolkit's own removals skip exits") {
    auto t = darkCopy();
    t->rule({""}, {.onDisappear = out()});
    wb::Context ctx;
    ctx.setTheme(t);
    auto& win = ctx.createWindow({.size{300, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& anchor = col.add<wb::Button>("menu");
    anchor.setTooltip("tip");
    auto& list = col.add<wb::ListView>();
    list.layout().preferred = wb::Size{300, 200};
    list.setRowHeight(20);
    std::vector<std::string> rows;
    for (int i = 0; i < 100; ++i) rows.push_back("r" + std::to_string(i));
    auto model = std::make_shared<wb::StringListModel>(rows);
    list.setModel(model);
    ctx.update(0);

    // A ListView whose model is reset: its rows are recycled and removed at once.
    model->setRows({"a", "b", "c"});
    ctx.update(0);
    std::size_t shown = 0;
    for (const auto& c : list.children())
        if (c->typeName() == "ListRow" && c->visible()) ++shown;
    CHECK(shown == 3);
    CHECK(countExiting(win) == 0);
    model->setRows({});
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // A Menu rebuilt on every open keeps its item count.
    auto& menu = win.overlay().add<wb::Menu>();
    menu.onAboutToOpen([&](wb::Widget&, wb::Vec2) {
        menu.clear();
        menu.addAction("one", [] {});
        menu.addAction("two", [] {});
    });
    menu.showBelow(anchor);
    ctx.update(0);
    REQUIRE(menu.isOpen());
    menu.close();
    ctx.update(0);
    menu.showBelow(anchor);
    ctx.update(0);
    CHECK(countType(menu, "MenuItem") == 2);
    menu.close();
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // A tooltip shown, then hidden.
    ptr(ctx, win, PointerAction::Move, anchor.bounds().center());
    ctx.update(wb::Window::kTooltipDelay);
    bool tipShown = false;
    for (const auto& c : win.overlay().children())
        if (c->typeName() == "Tooltip" && c->visible()) tipShown = true;
    CHECK(tipShown);
    ptr(ctx, win, PointerAction::Move, {290, 390});
    ctx.update(0);
    for (const auto& c : win.overlay().children())
        if (c->typeName() == "Tooltip") CHECK_FALSE(c->visible());
    CHECK(countExiting(win) == 0);

    // A Popup opened and closed.
    auto& popup = win.overlay().add<wb::Popup>();
    popup.add<wb::Label>("hi");
    popup.open(anchor);
    ctx.update(0);
    REQUIRE(popup.isOpen());
    popup.close();
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // The parked rows of the list are hidden, not ghosts.
    for (const auto& c : list.children())
        if (c->typeName() == "ListRow") CHECK_FALSE(c->exiting());

    // The find bar's replace row, toggled and closed.
    auto& te = col.add<wb::TextEdit>();
    te.layout().preferred = wb::Size{300, 100};
    ctx.update(0);
    te.openFind(true);
    ctx.update(0);
    REQUIRE(te.findBar());
    te.openFind(false);  // hides the replace row
    ctx.update(0);
    te.closeFind();
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // The property grid's search row, the colour picker's optional rows.
    auto& grid = col.add<wb::PropertyGrid>();
    auto& picker = col.add<wb::ColorPicker>();
    ctx.update(0);
    picker.setAlphaEnabled(true).setHdr(true).setSwatches({wb::ColorF{1, 0, 0, 1}});
    ctx.update(0);
    grid.setSearchVisible(false);
    picker.setAlphaEnabled(false).setHdr(false).setSwatches({});
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // A file dialog opened and closed.
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addDirectory("/home");
    auto& dialog = win.overlay().add<wb::FileDialog>(fs, wb::FileDialogOptions{.startDirectory = "/home"});
    dialog.open();
    ctx.update(0);
    dialog.reject();
    ctx.update(0);
    CHECK(countExiting(win) == 0);

    // Only what the test hides itself exits.
    anchor.setVisible(false);
    CHECK(countExiting(win) == 1);
}

TEST_CASE("a theme change restarts a running theme animation by name") {
    auto t = darkCopy();
    const auto pulse =
        anim("pulse", {track(AnimProperty::Opacity, 1, 0.5f, 1), track(AnimProperty::Custom, 0, 1, 1, "glow")}, -1);
    t->setAnimation(pulse);
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    int sets = 0;
    float glow = 0;
    button.setAnimatableProperty("glow", [&](float v) { ++sets, glow = v; }, [&] { return glow; });
    s.ctx.update(0);
    wb::test::setState(button, wb::WidgetState::Hovered);
    s.ctx.update(0);
    s.ctx.update(0.3);
    REQUIRE(button.opacity() == Approx(0.85));
    REQUIRE(glow == Approx(0.3));
    // A code-started animation on the same widget is untouched by the restart.
    auto& code = s.add<wb::Panel>({0, 50, 100, 20});
    s.ctx.animator().start(code, anim("pulse", {track(AnimProperty::Rotate, 0, 10, 1)}, -1));

    auto t2 = darkCopy();
    const auto pulse2 =
        anim("pulse", {track(AnimProperty::Opacity, 1, 0, 1), track(AnimProperty::Custom, 0, 2, 1, "glow")}, -1);
    t2->setAnimation(pulse2);
    t2->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse2});
    t->assign(*t2);
    const int setsBefore = sets;
    const float opacityBefore = button.opacity();
    (void)button.style();
    button.setTheme(t);  // snaps the style now: only records the restart
    (void)button.style();
    CHECK(sets == setsBefore);
    CHECK(button.opacity() == opacityBefore);
    s.ctx.update(0.1);
    CHECK(button.opacity() == Approx(0.6));  // pulse2 at 0.4 s
    CHECK(glow == Approx(0.8));
    CHECK(s.ctx.animator().running() == 2);
    CHECK(code.renderTransform().rotate == Approx(1));  // advanced as before, not restarted
    s.ctx.update(0.1);
    CHECK(button.opacity() == Approx(0.5));
}

TEST_CASE("a theme without the animation stops it with revert") {
    auto t = darkCopy();
    const auto pulse = anim("pulse", {track(AnimProperty::Opacity, 1, 0.5f, 1)}, -1);
    t->setAnimation(pulse);
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    button.setOpacity(0.9f);
    s.ctx.update(0);
    wb::test::setState(button, wb::WidgetState::Hovered);
    s.ctx.update(0);
    s.ctx.update(0.3);
    REQUIRE(button.opacity() == Approx(0.85));
    t->assign(*darkCopy());
    s.ctx.update(0.1);
    CHECK(button.opacity() == Approx(0.9));
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("a theme change keeps an animation the new style still names") {
    auto t = darkCopy();
    const auto pulse = anim("", {track(AnimProperty::Opacity, 1, 0.5f, 1)}, -1);  // unnamed
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.onEnter = pulse});
    Scene s(t);
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    wb::test::setState(button, wb::WidgetState::Hovered);
    s.ctx.update(0);
    s.ctx.update(0.3);
    t->rule({"Label"}, {.background = kRed});  // a generation change that keeps the trigger
    s.ctx.update(0.1);
    CHECK(button.opacity() == Approx(0.8));
    CHECK(s.ctx.animator().running() == 1);
}

TEST_CASE("an appear under a resting pointer is hovered in the same update") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onAppear = anim("slide", {track(AnimProperty::TranslateX, 100, 0, 1)})});
    Scene s(t);
    ptr(s.ctx, *s.win, PointerAction::Move, {150, 10});
    auto& button = s.add<wb::Button>({0, 0, 100, 20}, "go");
    s.ctx.update(0);
    CHECK(button.renderTransform().translate.x == 100);
    CHECK((button.state() & wb::WidgetState::Hovered) != 0);
}

TEST_CASE("an exit setter that removes or re-shows its widget is safe") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = anim("out", {track(AnimProperty::Custom, 1, 0, 0.5f, "x")})});
    Scene s(t);
    auto& a = s.add<wb::Button>({0, 0, 100, 20}, "a");
    auto& b = s.add<wb::Button>({0, 30, 100, 20}, "b");
    s.ctx.update(0);
    bool aGone = false, bGone = false;
    a.destroyed.connect([&] { aGone = true; });
    b.destroyed.connect([&] { bGone = true; });
    float x = 1;
    a.setAnimatableProperty("x", [&](float v) { x = v; if (v < 1) a.remove(); }, [&] { return x; });
    int shows = 0;
    b.setAnimatableProperty("x", [&](float) { if (shows++ == 1) b.setVisible(true); }, [] { return 1.f; });
    a.setVisible(false);
    CHECK(a.exiting());
    b.remove();
    s.ctx.update(0.25);  // a's setter removes it during its exit: at once
    CHECK(aGone);
    s.ctx.update(0.5);
    CHECK(bGone);  // shown during its removal's exit: removed
    CHECK(s.canvas->children().empty());
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("a throwing exit setter still releases the widget and hides or removes it") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = anim("out", {track(AnimProperty::Custom, 1, 0, 0.5f, "x")})});
    Scene s(t);
    auto& a = s.add<wb::Button>({0, 0, 100, 20}, "a");
    auto& b = s.add<wb::Button>({0, 30, 100, 20}, "b");
    s.ctx.update(0);
    for (wb::Button* w : {&a, &b})
        w->setAnimatableProperty("x", [](float) { throw std::runtime_error("setter"); }, [] { return 1.f; });
    a.focus();
    REQUIRE(a.hasFocus());
    int blurred = 0;
    a.blurred.connect([&] { ++blurred; });
    CHECK_NOTHROW(a.setVisible(false));
    CHECK_FALSE(a.visible());
    CHECK_FALSE(a.exiting());
    CHECK(blurred == 1);
    CHECK_FALSE(a.hasFocus());
    CHECK_THROWS_AS(s.ctx.update(0), std::runtime_error);  // the deferred error
    // remove(): pressed (captured) by the mouse, then removed.
    ptr(s.ctx, *s.win, PointerAction::Down, {50, 40});
    REQUIRE((b.state() & wb::WidgetState::Pressed) != 0);
    bool destroyed = false;
    b.destroyed.connect([&] { destroyed = true; });
    CHECK_NOTHROW(b.remove());
    CHECK(destroyed);
    CHECK_THROWS_AS(s.ctx.update(0), std::runtime_error);
    ptr(s.ctx, *s.win, PointerAction::Up, {50, 40});
    s.ctx.update(0);
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("a throwing blurred handler during an animated remove() still removes the widget") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& b = s.add<wb::Button>({0, 0, 100, 20}, "b");
    s.ctx.update(0);
    b.focus();
    REQUIRE(b.hasFocus());
    bool destroyed = false;
    b.destroyed.connect([&] { destroyed = true; });
    b.blurred.connect([] { throw std::runtime_error("blurred"); });
    CHECK_THROWS_AS(b.remove(), std::runtime_error);
    s.ctx.update(0);
    CHECK(destroyed);
}

TEST_CASE("an exit's pointer capture and hover are released at its start") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out()});
    Scene s(t);
    auto& b = s.add<wb::Button>({0, 0, 100, 20}, "b");
    s.ctx.update(0);
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    ptr(s.ctx, *s.win, PointerAction::Move, {50, 10});
    ptr(s.ctx, *s.win, PointerAction::Down, {50, 10});
    REQUIRE((b.state() & (wb::WidgetState::Pressed | wb::WidgetState::Hovered)) == (wb::WidgetState::Pressed | wb::WidgetState::Hovered));
    b.setVisible(false);
    CHECK(b.exiting());
    CHECK((b.state() & (wb::WidgetState::Pressed | wb::WidgetState::Hovered)) == 0);
    ptr(s.ctx, *s.win, PointerAction::Up, {50, 10});
    CHECK(clicks == 0);
}

TEST_CASE("an exit setter that re-shows its widget cancels the exit") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = anim("out", {track(AnimProperty::Custom, 1, 0, 0.5f, "x")})});
    Scene s(t);
    auto& b = s.add<wb::Button>({0, 0, 100, 20}, "b");
    s.ctx.update(0);
    bool reshow = true;
    b.setAnimatableProperty("x", [&](float) { if (std::exchange(reshow, false)) b.setVisible(true); }, [] { return 1.f; });
    b.setVisible(false);
    CHECK(b.visible());
    CHECK_FALSE(b.exiting());
    CHECK(s.ctx.animator().running() == 0);
    b.setVisible(false);  // a later hide plays the exit
    CHECK(b.exiting());
}

TEST_CASE("moving a hide's ghost ends its exit, and destroying its window mid-exit is safe") {
    auto t = darkCopy();
    t->rule({"Button"}, {.onDisappear = out(-1)});
    Scene s(t);
    auto& b = s.add<wb::Button>({0, 0, 100, 20}, "b");
    auto& other = s.add<wb::Column>({0, 50, 100, 50});
    s.ctx.update(0);
    b.setVisible(false);
    s.ctx.update(0.25);
    REQUIRE(b.exiting());
    CHECK(b.moveTo(other));
    CHECK_FALSE(b.exiting());
    CHECK_FALSE(b.visible());
    CHECK(b.opacity() == 1);
    // A second window with a removal and a hide mid-exit, destroyed.
    auto& win2 = s.ctx.createWindow({.size{200, 200}});
    auto& col = win2.root().add<wb::Column>();
    auto& x = col.add<wb::Button>("x");
    auto& y = col.add<wb::Button>("y");
    s.ctx.update(0);
    int destroyed = 0;
    x.destroyed.connect([&] { ++destroyed; });
    y.destroyed.connect([&] { ++destroyed; });
    x.remove();
    y.setVisible(false);
    s.ctx.update(0.1);
    REQUIRE(x.exiting());
    s.ctx.destroyWindow(win2);
    CHECK(destroyed == 2);
    s.ctx.update(6);
    CHECK(s.ctx.animator().running() == 0);
}

TEST_CASE("recycled list rows do not replay on-appear, a tab page switch does") {
    auto t = darkCopy();
    t->rule({"ListRow"}, {.onAppear = fade()});
    t->rule({"Panel", "page"}, {.onAppear = fade()});
    wb::Context ctx;
    ctx.setTheme(t);
    auto& win = ctx.createWindow({.size{300, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& list = col.add<wb::ListView>();
    list.layout().preferred = wb::Size{300, 200};
    list.setRowHeight(20);
    std::vector<std::string> rows;
    for (int i = 0; i < 1000; ++i) rows.push_back("r" + std::to_string(i));
    list.setModel(std::make_shared<wb::StringListModel>(rows));
    ctx.update(0);
    CHECK(ctx.animator().running() > 0);  // the first rows appear
    ctx.update(1);
    REQUIRE(ctx.animator().running() == 0);
    const auto started = ctx.animator().stats().instancesStarted;
    for (std::size_t i = 100; i <= 900; i += 100) {
        list.scrollToIndex(i);
        ctx.update(0);
    }
    REQUIRE(list.itemAt(900));  // rows were recycled for far rows
    CHECK(ctx.animator().stats().instancesStarted == started);
    CHECK(ctx.animator().running() == 0);

    auto& tabs = col.add<wb::TabView>();
    tabs.layout().preferred = wb::Size{300, 150};
    tabs.addPage<wb::Panel>(wb::TabInfo{.text = "a"}).setTag("page");
    auto& second = tabs.addPage<wb::Panel>(wb::TabInfo{.text = "b"});
    second.setTag("page");
    ctx.update(0);
    ctx.update(1);
    REQUIRE(ctx.animator().running() == 0);
    tabs.setCurrent(1);
    ctx.update(0);
    CHECK(ctx.animator().running() == 1);
    CHECK(second.opacity() == 0);
}
