// The touch-selection controller (touch_selection.hpp): handles, the caret handle and the edit bar.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"

namespace {

using A = wb::PointerAction;
using wb::detail::EditAction;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;
using wb::detail::TouchSelection;

void touch(wb::Context& ctx, wb::Window& win, A a, wb::Vec2 p, std::uint64_t id = 1) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
    ctx.update(0);
}

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A text widget stand-in: one line of 10 caret stops 10 units apart (x0 + 10 i) on the row
// y rowY..rowY + 16. It records what the controller asks of it.
struct Host : wb::Canvas, wb::detail::TouchSelectionHost {
    struct Drag {
        bool caretEnd;
        wb::Vec2 point;
        bool caretOnly;
        friend bool operator==(const Drag&, const Drag&) = default;
    };
    float x0 = 100, rowY = 100, rowH = 16;
    int anchorStop = 2, caretStop = 5;
    wb::Rect box{0, 0, 400, 300};
    bool isEditable = true, isPassword = false, more = false, all = false;
    std::vector<Drag> drags;
    std::vector<EditAction> actions;
    std::vector<wb::Vec2> moreAt;
    std::function<void(EditAction)> onAction;
    TouchSelection sel{*this};

    Host() { setHitTestVisible(true); }
    bool focusable() const override { return true; }

    wb::Widget& hostWidget() override { return *this; }
    wb::Rect endRect(bool caretEnd) const override {
        return {x0 + 10.f * static_cast<float>(caretEnd ? caretStop : anchorStop), rowY, 1, rowH};
    }
    wb::Rect visibleTextBox() const override { return box; }
    bool hasSelection() const override { return anchorStop != caretStop; }
    bool selectionIsAll() const override { return all; }
    bool editable() const override { return isEditable; }
    bool password() const override { return isPassword; }
    // follow: the dragged end moves to the stop nearest the point (else it stays).
    bool follow = false;
    bool dragEndTo(bool caretEnd, wb::Vec2 windowPoint, bool caretOnly) override {
        drags.push_back({caretEnd, windowPoint, caretOnly});
        if (!follow) return false;
        int to = static_cast<int>(std::lround((windowPoint.x - x0) / 10.f));
        to = std::clamp(to, 0, 9);
        int& end = caretEnd ? caretStop : anchorStop;
        if (to == end) return false;
        end = to;
        return true;
    }
    void autoScrollToward(wb::Vec2) override {}
    void runAction(EditAction a) override {
        actions.push_back(a);
        if (onAction) onAction(a);
    }
    bool openMoreMenu(wb::Vec2 p) override {
        moreAt.push_back(p);
        return true;
    }
    bool moreApplies() override { return more; }
    int dragEnds = 0;
    void handleDragEnded() override { ++dragEnds; }

protected:
    void windowChanged(wb::Window* old) override {
        Canvas::windowChanged(old);
        sel.windowChanged();
    }
};

// A 400 x 300 window whose Canvas holds the host over the whole window; the platform's
// clipboard holds "x".
struct Fix {
    wb::Context ctx;
    wb::test::FakePlatform platform;
    wb::Window& win;
    wb::Canvas& canvas;
    Host& host;
    Fix() : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()), host(canvas.add<Host>()) {
        ctx.setPlatform(&platform);
        platform.clipboard = "x";
        place(host, {0, 0, 400, 300});
        ctx.update(0);
    }
    void show() {
        host.sel.showSelection();
        ctx.update(0);
    }
    SelectionHandle& handle(bool caretEnd) {
        SelectionHandle* h = host.sel.handle(caretEnd);
        REQUIRE(h);
        return *h;
    }
    EditBar& bar() {
        EditBar* b = host.sel.bar();
        REQUIRE(b);
        return *b;
    }
    std::vector<std::string_view> labels() {
        const auto l = bar().itemLabels();
        return {l.begin(), l.end()};
    }
    void down(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Down, p, id); }
    void move(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Move, p, id); }
    void up(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Up, p, id); }
    void mouse(A a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    }
    void tap(wb::Vec2 p) {
        down(p);
        up(p);
    }
};

wb::Vec2 knobCentre(const SelectionHandle& h) { return h.knobRect().center(); }

bool hasColor(const wb::DrawList& dl, wb::Color c) {
    for (const auto& v : dl.vertices)
        if (v.color == c.packABGR()) return true;
    return false;
}

struct RecordingHaptics : wb::HapticsBackend {
    std::vector<wb::HapticFeedback> performed;
    void perform(wb::HapticFeedback f) override { performed.push_back(f); }
};

bool hasOverlayWidget(wb::Window& win) {
    for (const auto& c : win.overlay().children())
        if (dynamic_cast<SelectionHandle*>(c.get()) || dynamic_cast<EditBar*>(c.get())) return true;
    return false;
}

}  // namespace

TEST_CASE("handles hang below the ends in teardrop mode and never cover the row") {
    Fix f;
    f.show();
    CHECK(f.host.sel.handlesShown());
    SelectionHandle& start = f.handle(false);
    SelectionHandle& end = f.handle(true);
    REQUIRE(start.isOpen());
    REQUIRE(end.isOpen());
    CHECK(start.kind() == SelectionHandle::Kind::Start);
    CHECK(end.kind() == SelectionHandle::Kind::End);
    CHECK(start.knobRect().y >= 116);
    CHECK(end.knobRect().y >= 116);
    CHECK(start.knobRect().w == doctest::Approx(22));
    // The start handle leans left of its end (x 120), the end handle right of its end (x 150).
    CHECK(start.knobRect().x + start.knobRect().w <= doctest::Approx(120));
    CHECK(end.knobRect().x >= doctest::Approx(150));
    // The hit area: kHandleHitRadius around the knob's centre.
    CHECK(start.bounds().w == doctest::Approx(2 * TouchSelection::kHandleHitRadius));
    CHECK(start.bounds().center().x == doctest::Approx(knobCentre(start).x));
    CHECK(end.visibleAt(knobCentre(end)));
    // At rest with a selection shown, nothing is pending.
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("lollipop handles put the start knob above and the end knob below") {
    Fix f;
    wb::GestureSettings g = f.ctx.gestureSettings();
    g.selectionHandles = wb::SelectionHandles::Lollipop;
    f.ctx.setGestureSettings(g);
    f.show();
    const wb::Rect s = f.handle(false).knobRect(), e = f.handle(true).knobRect();
    CHECK(s.y + s.h <= doctest::Approx(100));
    CHECK(e.y >= doctest::Approx(116));
    CHECK(s.center().x == doctest::Approx(120));
    CHECK(e.center().x == doctest::Approx(150));
    // No caret handle in Lollipop mode.
    f.host.sel.hideAll();
    f.host.sel.showCaretHandle();
    f.ctx.update(0);
    CHECK_FALSE(f.host.sel.caretHandleShown());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("the bar sits above the selection and lists the actions that apply") {
    Fix f;
    f.host.x0 = 150;
    f.show();
    CHECK(f.host.sel.barShown());
    CHECK(f.labels() == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All"});
    const wb::Rect b = f.bar().bounds();
    CHECK(b.y + b.h <= doctest::Approx(100 - TouchSelection::kBarGap));
    // Centred over the selection (x 170..200).
    CHECK(b.center().x == doctest::Approx(185));
    // Items lie side by side inside the bar.
    CHECK(f.bar().itemRect(0).x >= b.x);
    CHECK(f.bar().itemRect(1).x >= f.bar().itemRect(0).x + f.bar().itemRect(0).w);
    CHECK(f.bar().itemRect(3).x + f.bar().itemRect(3).w <= doctest::Approx(b.x + b.w));

    f.host.isEditable = false;
    f.host.sel.showSelection();
    CHECK(f.labels() == std::vector<std::string_view>{"Copy", "Select All"});

    f.host.isEditable = true;
    f.host.isPassword = true;
    f.host.sel.showSelection();
    CHECK(f.labels() == std::vector<std::string_view>{"Paste", "Select All"});

    f.host.isPassword = false;
    f.host.more = true;
    f.host.all = true;
    f.platform.clipboard.clear();
    f.host.sel.showSelection();
    CHECK(f.labels() == std::vector<std::string_view>{"Cut", "Copy", "More"});
}

TEST_CASE("the bar flips below the selection when there is no room above") {
    Fix f;
    f.host.rowY = 4;
    f.show();
    REQUIRE(f.host.sel.barShown());
    const wb::Rect knob = f.handle(true).knobRect();
    CHECK(f.bar().bounds().y >= doctest::Approx(knob.y + knob.h + TouchSelection::kBarGap));
}

TEST_CASE("the bar is clamped into the window") {
    Fix f;
    f.host.x0 = 300;
    f.host.anchorStop = 8;
    f.host.caretStop = 9;
    f.show();
    REQUIRE(f.host.sel.barShown());
    const wb::Rect b = f.bar().bounds();
    CHECK(b.w > 20);
    CHECK(b.x >= 0);
    CHECK(b.x + b.w <= doctest::Approx(400));
    // The end handle near the edge stays inside the window too.
    const wb::Rect h = f.handle(true).bounds();
    CHECK(h.x + h.w <= doctest::Approx(400));
}

TEST_CASE("a handle outside the text box hides and returns") {
    Fix f;
    f.show();
    SelectionHandle& end = f.handle(true);
    const wb::Vec2 c = knobCentre(end);
    f.host.box = {0, 0, 400, 50};
    f.host.sel.relayout();
    f.ctx.update(0);
    CHECK_FALSE(end.visible());
    CHECK_FALSE(f.handle(false).visible());
    // Nothing grabs a finger there.
    f.down(c);
    f.move(c + wb::Vec2{10, 0});
    f.up(c + wb::Vec2{10, 0});
    CHECK(f.host.drags.empty());
    // Only the end scrolled out: the start stays.
    f.host.box = {0, 0, 140, 300};
    f.host.sel.relayout();
    f.ctx.update(0);
    CHECK(f.handle(false).visible());
    CHECK_FALSE(end.visible());
    f.host.box = {0, 0, 400, 300};
    f.host.sel.relayout();
    f.ctx.update(0);
    CHECK(end.visible());
    CHECK(end.visibleAt(c));
    f.down(c);
    f.move(c + wb::Vec2{10, 0});
    f.up(c + wb::Vec2{10, 0});
    CHECK(f.host.drags.size() == 1);
    CHECK(f.host.sel.handlesShown());
}

TEST_CASE("dragging a handle follows the finger minus the grab offset") {
    Fix f;
    f.show();
    const wb::Vec2 c = knobCentre(f.handle(true));
    const float y = c.y;
    // The end's point: x 150, the middle of its caret line (108).
    f.down({155, y});
    f.move({180, y});
    REQUIRE(f.host.drags.size() == 1);
    CHECK(f.host.drags[0] == Host::Drag{true, {175, 108}, false});
    f.move({190, y + 10});
    REQUIRE(f.host.drags.size() == 2);
    CHECK(f.host.drags[1] == Host::Drag{true, {185, 118}, false});
    f.up({190, y + 10});
    CHECK_FALSE(f.handle(true).dragging());
    f.move({200, y});
    CHECK(f.host.drags.size() == 2);
}

TEST_CASE("two fingers drag the two handles independently") {
    Fix f;
    f.show();
    const wb::Vec2 s = knobCentre(f.handle(false)), e = knobCentre(f.handle(true));
    f.down(s, 1);
    f.down(e, 2);
    f.move(s + wb::Vec2{-10, 0}, 1);
    f.move(e + wb::Vec2{10, 0}, 2);
    REQUIRE(f.host.drags.size() == 2);
    CHECK(f.host.drags[0].caretEnd == false);
    CHECK(f.host.drags[0].point.x == doctest::Approx(110));
    CHECK(f.host.drags[1].caretEnd == true);
    CHECK(f.host.drags[1].point.x == doctest::Approx(160));
    // A third finger on a handle already dragged does not take it over.
    f.down(e + wb::Vec2{2, 0}, 3);
    f.move(e + wb::Vec2{40, 0}, 3);
    CHECK(f.host.drags.size() == 2);
    f.up(s, 1);
    f.up(e, 2);
    f.up(e, 3);
    CHECK_FALSE(f.handle(false).dragging());
    CHECK_FALSE(f.handle(true).dragging());
}

TEST_CASE("grabbing a handle performs a selection haptic") {
    Fix f;
    RecordingHaptics haptics;
    f.ctx.setHaptics(&haptics);
    f.show();
    f.down(knobCentre(f.handle(false)));
    CHECK(haptics.performed == std::vector<wb::HapticFeedback>{wb::HapticFeedback::Selection});
    f.up(knobCentre(f.handle(false)));
    f.ctx.setHaptics(nullptr);
}

TEST_CASE("dragging a handle ticks once per caret stop crossed") {
    using H = wb::HapticFeedback;
    Fix f;
    RecordingHaptics haptics;
    f.ctx.setHaptics(&haptics);
    f.host.follow = true;
    f.show();
    // The end handle: its end at stop 5 (x 150); the drag's point is the finger's x - c.x + 150.
    const wb::Vec2 c = knobCentre(f.handle(true));
    f.down(c);
    CHECK(haptics.performed == std::vector<H>{H::Selection});  // the grab
    f.move(c + wb::Vec2{3, 0});                                  // still stop 5
    CHECK(f.host.caretStop == 5);
    CHECK(haptics.performed.size() == 1);
    f.move(c + wb::Vec2{10, 0});  // stop 6
    CHECK(f.host.caretStop == 6);
    CHECK(haptics.performed.size() == 2);
    f.move(c + wb::Vec2{13, 0});  // still 6
    CHECK(haptics.performed.size() == 2);
    f.move(c + wb::Vec2{20, 0});  // 7
    CHECK(haptics.performed.size() == 3);
    f.move(c + wb::Vec2{11, 0});  // back to 6
    CHECK(f.host.caretStop == 6);
    CHECK(haptics.performed.size() == 4);
    f.up(c + wb::Vec2{11, 0});
    CHECK(haptics.performed == std::vector<H>(4, H::Selection));
    f.ctx.setHaptics(nullptr);
}

TEST_CASE("tapping a bar item runs its action and leaves focus on the host") {
    Fix f;
    f.host.focus();
    f.ctx.update(0);
    REQUIRE(f.win.focusedWidget() == &f.host);
    f.show();
    REQUIRE(f.labels()[1] == "Copy");
    f.tap(f.bar().itemRect(1).center());
    CHECK(f.host.actions == std::vector<EditAction>{EditAction::Copy});
    CHECK(f.win.focusedWidget() == &f.host);
    // Copy hides the bar and keeps the handles.
    CHECK_FALSE(f.host.sel.barShown());
    CHECK(f.host.sel.handlesShown());

    // Cut hides the handles and the bar and shows the caret handle.
    f.show();
    f.tap(f.bar().itemRect(0).center());
    CHECK(f.host.actions.back() == EditAction::Cut);
    CHECK_FALSE(f.host.sel.handlesShown());
    CHECK_FALSE(f.host.sel.barShown());
    CHECK(f.host.sel.caretHandleShown());

    // More hides the bar and opens the context menu at the bar.
    f.host.more = true;
    f.show();
    REQUIRE(f.labels().back() == "More");
    const wb::Rect b = f.bar().bounds();
    f.tap(f.bar().itemRect(f.labels().size() - 1).center());
    REQUIRE(f.host.moreAt.size() == 1);
    CHECK(f.host.moreAt[0] == wb::Vec2{b.x, b.y});
    CHECK_FALSE(f.host.sel.barShown());
    CHECK(f.win.focusedWidget() == &f.host);
}

TEST_CASE("the bar hides while dragging and returns after") {
    Fix f;
    f.show();
    REQUIRE(f.host.sel.barShown());
    f.host.sel.setDragging(true);
    f.ctx.update(0);
    CHECK_FALSE(f.host.sel.barShown());
    // A re-show while dragging still leaves the bar out.
    f.host.sel.showSelection();
    CHECK_FALSE(f.host.sel.barShown());
    CHECK(f.host.sel.handlesShown());
    f.host.sel.setDragging(false);
    f.ctx.update(0);
    CHECK(f.host.sel.barShown());
    // A handle drag hides it too, until its Up.
    const wb::Vec2 c = knobCentre(f.handle(true));
    f.down(c);
    CHECK_FALSE(f.host.sel.barShown());
    f.move(c + wb::Vec2{20, 0});
    CHECK_FALSE(f.host.sel.barShown());
    f.up(c + wb::Vec2{20, 0});
    CHECK(f.host.sel.barShown());
}

TEST_CASE("the caret handle hides after four seconds") {
    Fix f;
    f.host.anchorStop = f.host.caretStop;
    f.host.sel.showCaretHandle();
    f.ctx.update(0);
    REQUIRE(f.host.sel.caretHandleShown());
    SelectionHandle& h = f.handle(true);
    CHECK(h.isOpen());
    CHECK(h.kind() == SelectionHandle::Kind::Caret);
    CHECK(h.knobRect().y >= 116);
    CHECK(h.knobRect().center().x == doctest::Approx(150));
    CHECK_FALSE(f.host.sel.handlesShown());
    f.ctx.update(3.99);
    CHECK(f.host.sel.caretHandleShown());
    f.ctx.update(0.02);
    CHECK_FALSE(f.host.sel.caretHandleShown());
    CHECK_FALSE(h.visible());
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("the caret handle drags the caret and a tap on it toggles the bar") {
    Fix f;
    f.host.anchorStop = f.host.caretStop;
    f.host.sel.showCaretHandle();
    f.ctx.update(0);
    const wb::Vec2 c = knobCentre(f.handle(true));
    f.tap(c);
    CHECK(f.host.sel.barShown());
    CHECK(f.labels() == std::vector<std::string_view>{"Paste", "Select All"});
    CHECK(f.host.sel.caretHandleShown());
    f.tap(c);
    CHECK_FALSE(f.host.sel.barShown());
    // A drag moves the caret only.
    f.down(c);
    f.move(c + wb::Vec2{30, 0});
    REQUIRE(f.host.drags.size() == 1);
    CHECK(f.host.drags[0].caretEnd);
    CHECK(f.host.drags[0].caretOnly);
    CHECK(f.host.drags[0].point.x == doctest::Approx(180));
    // Held on: the timer waits for the Up.
    f.ctx.update(5);
    CHECK(f.host.sel.caretHandleShown());
    f.up(c + wb::Vec2{30, 0});
    CHECK_FALSE(f.host.sel.barShown());
    f.ctx.update(4.01);
    CHECK_FALSE(f.host.sel.caretHandleShown());
}

TEST_CASE("the whitespace bar shows paste and select all without handles") {
    Fix f;
    f.host.anchorStop = f.host.caretStop;
    f.host.sel.showBarOnly();
    f.ctx.update(0);
    CHECK(f.host.sel.barShown());
    CHECK_FALSE(f.host.sel.handlesShown());
    CHECK_FALSE(f.host.sel.caretHandleShown());
    CHECK(f.labels() == std::vector<std::string_view>{"Paste", "Select All"});
    CHECK(f.bar().bounds().y + f.bar().bounds().h <= doctest::Approx(100 - TouchSelection::kBarGap));
    f.host.sel.hideAll();
    f.ctx.update(0);
    CHECK_FALSE(f.host.sel.barShown());
    CHECK_FALSE(f.bar().visible());
}

TEST_CASE("removing the host from an edit bar action leaves no overlay widget") {
    Fix f;
    f.show();
    REQUIRE(hasOverlayWidget(f.win));
    f.host.onAction = [&f](EditAction) { f.host.remove(wb::Transition::Immediate); };
    f.tap(f.bar().itemRect(1).center());
    f.ctx.update(0);
    CHECK_FALSE(hasOverlayWidget(f.win));
}

TEST_CASE("the overlay widgets are created once and shown again") {
    Fix f;
    f.show();
    SelectionHandle* s = f.host.sel.handle(false);
    EditBar* b = f.host.sel.bar();
    const std::size_t kids = f.win.overlay().children().size();
    for (int i = 0; i < 3; ++i) {
        f.host.sel.hideAll();
        f.ctx.update(0);
        f.show();
    }
    CHECK(f.host.sel.handle(false) == s);
    CHECK(f.host.sel.bar() == b);
    CHECK(f.win.overlay().children().size() == kids);
}

TEST_CASE("the overlay widgets follow the host to another window") {
    Fix f;
    wb::Window& other = f.ctx.createWindow({.size = {400, 300}});
    auto& canvas2 = other.root().add<wb::Canvas>();
    f.show();
    REQUIRE(f.host.moveTo(canvas2));
    f.ctx.update(0);
    CHECK_FALSE(hasOverlayWidget(f.win));
    CHECK_FALSE(f.host.sel.handlesShown());
    CHECK_FALSE(f.host.sel.barShown());
    place(f.host, {0, 0, 400, 300});
    f.show();
    CHECK(f.host.sel.barShown());
    CHECK(f.handle(true).window() == &other);
    CHECK(f.bar().window() == &other);
}

TEST_CASE("the overlay widgets are styled by the theme") {
    Fix f;
    const wb::Color red{255, 0, 0, 255}, blue{0, 0, 255, 255};
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"SelectionHandle"}, {.background = red});
    t->rule({"EditBar"}, {.background = blue});
    f.ctx.setTheme(t);
    f.ctx.update(0);
    CHECK_FALSE(hasColor(f.ctx.paintWindow(f.win), red));
    CHECK_FALSE(hasColor(f.ctx.paintWindow(f.win), blue));
    f.show();
    CHECK(hasColor(f.ctx.paintWindow(f.win), red));
    CHECK(hasColor(f.ctx.paintWindow(f.win), blue));
}

TEST_CASE("a dragged handle whose end leaves the text box keeps its drag and hides after the Up") {
    Fix f;
    f.show();
    SelectionHandle& end = f.handle(true);
    const wb::Vec2 c = knobCentre(end);
    f.down(c);
    f.move(c + wb::Vec2{10, 0});
    REQUIRE(f.host.drags.size() == 1);
    // The end ran past the box's right edge before auto-scroll caught up.
    f.host.box = {0, 0, 140, 300};
    f.host.sel.relayout();
    f.ctx.update(0);
    CHECK(end.visible());
    CHECK(end.dragging());
    CHECK(end.knobRect().x <= doctest::Approx(140));
    f.move(c + wb::Vec2{20, 0});
    CHECK(f.host.drags.size() == 2);
    CHECK(f.host.dragEnds == 0);
    f.up(c + wb::Vec2{20, 0});
    CHECK(f.host.dragEnds == 1);
    CHECK_FALSE(end.dragging());
    CHECK_FALSE(end.visible());
    CHECK(f.handle(false).visible());
    CHECK(f.host.sel.barShown());
}

TEST_CASE("the host is told once when a handle drag ends") {
    Fix f;
    f.show();
    const wb::Vec2 c = knobCentre(f.handle(true));
    f.down(c);
    f.move(c + wb::Vec2{10, 0});
    f.up(c + wb::Vec2{10, 0});
    CHECK(f.host.dragEnds == 1);
    // hideAll while a handle is held: told at once, and the later Up tells nothing more.
    f.show();
    const wb::Vec2 s = knobCentre(f.handle(false));
    f.down(s);
    f.host.sel.hideAll();
    CHECK(f.host.dragEnds == 2);
    CHECK_FALSE(f.handle(false).dragging());
    f.up(s);
    f.ctx.update(0);
    CHECK(f.host.dragEnds == 2);
    // A Cancel ends it too.
    f.show();
    f.down(s);
    touch(f.ctx, f.win, A::Cancel, s);
    CHECK(f.host.dragEnds == 3);
}

TEST_CASE("a caret handle that loses its finger re-arms its timer and tells the host") {
    Fix f;
    f.host.anchorStop = f.host.caretStop;
    f.host.sel.showCaretHandle();
    f.ctx.update(0);
    SelectionHandle& h = f.handle(true);
    const wb::Vec2 c = knobCentre(h);
    f.down(c);
    f.move(c + wb::Vec2{20, 0});
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    // A modal pushed over everything drops the finger's capture (no Cancel).
    auto& modal = f.win.root().add<wb::Canvas>();
    f.win.pushModal(modal);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK_FALSE(h.dragging());
    CHECK(f.host.dragEnds == 1);
    CHECK(f.host.sel.caretHandleShown());
    CHECK(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(4.01);
    CHECK_FALSE(f.host.sel.caretHandleShown());
    f.win.popModal(modal);
}

TEST_CASE("a caret handle grabbed again without a release between stays while it is held") {
    Fix f;
    f.host.anchorStop = f.host.caretStop;
    f.host.sel.showCaretHandle();
    f.ctx.update(0);
    SelectionHandle& h = f.handle(true);
    const wb::Vec2 c = knobCentre(h);
    f.down(c);
    f.down(c);  // the first Up never came
    f.ctx.update(0);
    CHECK(h.dragging());
    CHECK(f.host.dragEnds == 1);  // the first drag's
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
    f.ctx.update(5);
    CHECK(f.host.sel.caretHandleShown());
    f.move(c + wb::Vec2{20, 0});
    CHECK(f.host.drags.size() == 1);
    f.up(c + wb::Vec2{20, 0});
    CHECK(f.host.dragEnds == 2);
}

TEST_CASE("a mouse press on a handle or the bar hides the touch selection") {
    Fix f;
    f.show();
    const wb::Vec2 c = knobCentre(f.handle(true));
    f.mouse(A::Down, c);
    CHECK_FALSE(f.host.sel.handlesShown());
    CHECK_FALSE(f.host.sel.barShown());
    CHECK_FALSE(f.handle(true).visible());
    f.mouse(A::Move, c + wb::Vec2{20, 0});
    f.mouse(A::Up, c + wb::Vec2{20, 0});
    CHECK(f.host.drags.empty());
    CHECK(f.host.dragEnds == 0);
    f.show();
    f.mouse(A::Down, f.bar().itemRect(1).center());
    f.mouse(A::Up, f.bar().itemRect(1).center());
    CHECK(f.host.actions.empty());
    CHECK_FALSE(f.host.sel.barShown());
    CHECK_FALSE(f.host.sel.handlesShown());
}

TEST_CASE("a lollipop handle's hit area is its knob's square") {
    Fix f;
    wb::GestureSettings g = f.ctx.gestureSettings();
    g.selectionHandles = wb::SelectionHandles::Lollipop;
    f.ctx.setGestureSettings(g);
    f.show();
    const SelectionHandle& e = f.handle(true);
    CHECK(e.bounds().h == doctest::Approx(2 * TouchSelection::kHandleHitRadius));
    CHECK(e.bounds().center().y == doctest::Approx(knobCentre(e).y));
    // The stem over the row is still painted.
    CHECK(e.inkBounds().y <= doctest::Approx(100));
}
