// Popup auto-close waits for the update's last layout round (batch 9 Task 9): round 1 only
// marks a popup whose anchor left the view, and the mark is checked again after the last round,
// so a resized handler that brings the anchor back in round 2 keeps the popup open.
#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widgets.hpp"

namespace {

template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

wb::Widget& block(wb::Widget& parent, float w, float h) {
    auto& b = parent.add<wb::Widget>();
    b.layout().preferred = wb::Size{w, h};
    return b;
}

std::shared_ptr<wb::Theme> unpadded() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Popup"}, {.padding = wb::Insets{}});
    return t;
}

// The window's tooltip while it shows, else null.
wb::Popup* shownTooltip(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

// A 200 x 200 window whose canvas (the shell) fills it. The anchor sits at x 160-190, past the
// edge once the window is 120 wide; the shell's resized handler chooses where it goes for a
// narrow window (`narrow`, as offsets).
struct Shell {
    wb::Context ctx;
    wb::Window& w;
    wb::Canvas& shell;
    wb::Widget& a;
    wb::Rect narrow{10, 10, 50, 30};  // x0, y0, x1, y1
    bool aGone = false;
    std::vector<std::string> log;
    Shell()
        : w(ctx.createWindow({.size = {200, 200}})),
          shell(w.root().add<wb::Canvas>()),
          a(place(shell.add<wb::Widget>(), 160, 10, 190, 30)) {
        ctx.setTheme(unpadded());
        a.destroyed.connect([this] { aGone = true; });
        shell.resized.connect([this](wb::Size sz) {
            log.emplace_back("resized");
            if (aGone) return;
            if (sz.w < 150) a.layout().offsets = {narrow.x, narrow.y, narrow.w, narrow.h};
            else a.layout().offsets = {160, 10, 190, 30};
        });
        ctx.update(0);
        log.clear();
    }
    wb::Popup& popup(float cw = 40, float ch = 40) {
        auto& p = w.overlay().add<wb::Popup>();
        block(p, cw, ch);
        return p;
    }
};

}  // namespace

TEST_CASE("a popup whose anchor a resized handler brings back in round 2 stays open") {
    Shell s;
    auto& p = s.popup();
    int closed = 0;
    p.onClosed([&] { ++closed; });
    p.open(s.a);
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    s.w.resize({120, 200});
    s.ctx.update(0);
    CHECK(s.log == std::vector<std::string>{"resized"});
    CHECK_FALSE(s.a.visibleBounds().empty());
    CHECK(p.isOpen());
    CHECK(closed == 0);
    // Placed below the anchor where the handler put it, in the same update.
    CHECK(p.bounds().y == doctest::Approx(30 + 4));
    CHECK(p.bounds().x + p.bounds().w <= 120);
    s.ctx.update(0);
    CHECK(p.isOpen());
    CHECK(closed == 0);
}

TEST_CASE("a popup whose anchor stays out of view still closes after the last round") {
    Shell s;
    s.narrow = {130, 10, 160, 30};  // the handler moves it, but still past the 120 edge
    auto& p = s.popup();
    std::vector<std::pair<wb::UiFeedback, wb::Widget*>> fb;
    auto conn = s.ctx.feedback.connect([&](wb::UiFeedback f, wb::Widget* x) {
        fb.emplace_back(f, x);
        if (f == wb::UiFeedback::Close) s.log.emplace_back("Close");
    });
    p.onClosed([&] { s.log.emplace_back("closed"); });
    p.open(s.a);
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    fb.clear();
    s.w.resize({120, 200});
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    // After round 1's resized handler and round 2's layout (the anchor at its new place), once;
    // the Close moment comes with `closed`, after the layout pass.
    CHECK(s.log == std::vector<std::string>{"resized", "Close", "closed"});
    CHECK(s.a.bounds().x == doctest::Approx(130));
    REQUIRE(fb.size() == 1);
    CHECK(fb[0].first == wb::UiFeedback::Close);
    CHECK(fb[0].second == &p);
    s.ctx.update(0);
    CHECK(s.log.size() == 3);
    CHECK(fb.size() == 1);
}

TEST_CASE("a tooltip and an openNear popup are rescued the same way") {
    SUBCASE("tooltip") {
        Shell s;
        s.w.showTooltip(s.a, "tip");
        s.ctx.update(0);
        wb::Popup* t = shownTooltip(s.w);
        REQUIRE(t);
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK(shownTooltip(s.w) == t);
        CHECK(t->anchor() == &s.a);
        CHECK(t->bounds().y == doctest::Approx(30 + 4));
    }
    SUBCASE("tooltip, still out of view") {
        Shell s;
        s.narrow = {130, 10, 160, 30};
        s.w.showTooltip(s.a, "tip");
        s.ctx.update(0);
        REQUIRE(shownTooltip(s.w));
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK_FALSE(shownTooltip(s.w));
    }
    SUBCASE("openNear") {
        Shell s;
        auto& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        p.openNear(s.a, {20, 60, 10, 10});
        s.ctx.update(0);
        REQUIRE(p.isOpen());
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK(p.isOpen());
        CHECK(closed == 0);
        CHECK(p.bounds().y == doctest::Approx(70 + 4));
    }
    SUBCASE("openNear, still out of view") {
        Shell s;
        s.narrow = {130, 10, 160, 30};
        auto& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        p.openNear(s.a, {20, 60, 10, 10});
        s.ctx.update(0);
        REQUIRE(p.isOpen());
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK_FALSE(p.isOpen());
        CHECK(closed == 1);
    }
}

TEST_CASE("an anchor destroyed during the update still closes at once") {
    SUBCASE("from a timer, before the layout") {
        Shell s;
        auto& p = s.popup();
        std::vector<std::string> order;
        p.onClosed([&] { order.emplace_back("closed"); });
        s.shell.resized.connect([&](wb::Size) { order.emplace_back("resized"); });
        p.open(s.a);
        s.ctx.update(0);
        s.ctx.addTimer(0, [&] { s.a.remove(); });
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK_FALSE(p.isOpen());
        CHECK(p.anchor() == nullptr);
        // Closed when the anchor went, before the layout's resized handlers.
        CHECK(order == std::vector<std::string>{"closed", "resized"});
    }
    SUBCASE("from round 1's resized handler, while marked") {
        Shell s;
        s.narrow = {130, 10, 160, 30};
        auto& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        s.shell.resized.connect([&](wb::Size) { s.a.remove(); });
        p.open(s.a);
        s.ctx.update(0);
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK_FALSE(p.isOpen());
        CHECK(p.anchor() == nullptr);
        CHECK(closed == 1);
        CHECK(s.shell.children().empty());
        s.ctx.update(0);
        CHECK(closed == 1);
    }
    SUBCASE("from round 1's resized handler, after bringing it back") {
        Shell s;
        auto& p = s.popup();
        int closed = 0;
        p.onClosed([&] { ++closed; });
        // Brought back into view (rescued), then removed: closes when it goes.
        s.shell.resized.connect([&](wb::Size) { s.a.remove(); });
        p.open(s.a);
        s.ctx.update(0);
        s.w.resize({120, 200});
        s.ctx.update(0);
        CHECK_FALSE(p.isOpen());
        CHECK(p.anchor() == nullptr);
        CHECK(closed == 1);
        s.ctx.update(0);
        CHECK(closed == 1);
    }
}

TEST_CASE("what a closed handler of an auto-closed popup changes is laid out in the same update") {
    Shell s;
    s.narrow = {130, 10, 160, 30};  // still past the 120 edge: p auto-closes
    auto& p = s.popup();
    auto& q = s.popup(50, 30);
    auto& b = place(s.shell.add<wb::Widget>(), 10, 100, 40, 120);  // q's anchor, in view
    wb::Widget* added = nullptr;
    p.onClosed([&] {
        q.open(b);
        added = &place(s.shell.add<wb::Widget>(), 20, 150, 70, 170);
    });
    p.open(s.a);
    s.ctx.update(0);
    REQUIRE(p.isOpen());
    s.w.resize({120, 200});
    s.ctx.update(0);
    CHECK_FALSE(p.isOpen());
    REQUIRE(q.isOpen());
    REQUIRE(added);
    // Laid out before the paint of this update: no frame shows them unplaced.
    CHECK(q.bounds().w == doctest::Approx(50));
    CHECK(q.bounds().h == doctest::Approx(30));
    CHECK(q.bounds().y == doctest::Approx(120 + 4));
    CHECK(added->bounds() == wb::Rect{20, 150, 50, 20});
    const wb::Rect placed = q.bounds();
    s.ctx.update(0);
    CHECK(q.isOpen());
    CHECK(q.bounds() == placed);
}
