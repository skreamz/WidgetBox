// Touch selection in TextField (Layer 4b D3): a hold selects a word, a drag after it extends by
// words, the handles, the caret handle and the edit bar.
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The field's padding is {8, 6, 8, 6}: a field placed at x 0 has its content box at x 8.

namespace {

using A = wb::PointerAction;
using wb::Key;
using wb::PointerType;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;

constexpr float kCell = 8.4f;
constexpr float kContentX = 8;

// Just right of stop k (so the nearest stop is k), and the middle of cluster k.
float nearStop(int k) { return kContentX + kCell * static_cast<float>(k) + 1; }
float midCell(int k) { return kContentX + kCell * static_cast<float>(k) + kCell * 0.5f; }

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// The overlay's open handle of kind k, or null.
SelectionHandle* openHandle(wb::Window& win, SelectionHandle::Kind k) {
    const auto kids = win.overlay().children();
    for (const auto& c : kids)
        if (auto* h = dynamic_cast<SelectionHandle*>(c.get()); h && h->isOpen() && h->kind() == k) return h;
    return nullptr;
}
EditBar* openBar(wb::Window& win) {
    const auto kids = win.overlay().children();
    for (const auto& c : kids)
        if (auto* b = dynamic_cast<EditBar*>(c.get()); b && b->isOpen()) return b;
    return nullptr;
}
bool handlesShown(wb::Window& win) {
    return openHandle(win, SelectionHandle::Kind::Start) && openHandle(win, SelectionHandle::Kind::End);
}
bool caretHandleShown(wb::Window& win) { return openHandle(win, SelectionHandle::Kind::Caret) != nullptr; }
bool nothingShown(wb::Window& win) {
    const auto kids = win.overlay().children();
    for (const auto& c : kids) {
        auto* p = dynamic_cast<wb::Popup*>(c.get());
        if (p && p->isOpen() && (dynamic_cast<SelectionHandle*>(p) || dynamic_cast<EditBar*>(p))) return false;
    }
    return true;
}
std::vector<std::string_view> labels(wb::Window& win) {
    EditBar* b = openBar(win);
    if (!b) return {};
    const auto l = b->itemLabels();
    return {l.begin(), l.end()};
}
bool hasLabel(wb::Window& win, std::string_view s) {
    for (std::string_view l : labels(win))
        if (l == s) return true;
    return false;
}

// A 400 x 300 window whose Canvas holds a 300-wide TextField ("alpha beta gamma") at y 100 and
// a Button below it. The platform's clipboard holds "x"; longPressSeconds 0.5, touchSlop 8.
struct Fix {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Canvas& canvas = win.root().add<wb::Canvas>();
    wb::TextField& tf = canvas.add<wb::TextField>("alpha beta gamma");
    wb::Button& other = canvas.add<wb::Button>("other");
    std::vector<std::string> changes;
    int backs = 0;

    Fix() {
        ctx.setPlatform(&platform);
        platform.clipboard = "x";
        place(tf, {0, 100, 300, 28.8f});
        place(other, {0, 200, 100, 30});
        tf.onChange([this](const std::string& s) { changes.push_back(s); });
        win.backRequested.connect([this] { ++backs; });
        ctx.update(0);
    }
    // On the text row (y 106 to 122.8), above the handles' hit boxes, which reach up into the
    // row's lower half.
    float y() const { return tf.bounds().y + 9; }
    void touch(A a, wb::Vec2 p, std::uint64_t id = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
        ctx.update(0);
    }
    void mouse(A a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    }
    void down(float x) { touch(A::Down, {x, y()}); }
    void move(float x) { touch(A::Move, {x, y()}); }
    void up(float x) { touch(A::Up, {x, y()}); }
    void tap(float x) {
        down(x);
        up(x);
    }
    void tapAt(wb::Vec2 p) {
        touch(A::Down, p);
        touch(A::Up, p);
    }
    // A touch held still at x past the deadline (the finger stays down).
    void hold(float x) {
        down(x);
        ctx.update(0.6);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    wb::Vec2 caretKnob() {
        SelectionHandle* h = openHandle(win, SelectionHandle::Kind::Caret);
        REQUIRE(h);
        return h->knobRect().center();
    }
    void tapItem(std::string_view label) {
        EditBar* b = openBar(win);
        REQUIRE(b);
        const auto l = b->itemLabels();
        std::size_t i = 0;
        while (i < l.size() && l[i] != label) ++i;
        REQUIRE(i < l.size());
        tapAt(b->itemRect(i).center());
    }
};

}  // namespace

TEST_CASE("a hold on a word selects it and shows handles and the bar") {
    Fix f;
    f.hold(midCell(7));
    CHECK(f.tf.hasFocus());
    CHECK(f.tf.selectedText() == "beta");
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All", "More"});
    f.up(midCell(7));
    // The Up after a hold is not a tap: the selection and everything shown stay.
    CHECK(f.tf.selectedText() == "beta");
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
    CHECK_FALSE(caretHandleShown(f.win));
    CHECK(f.changes.empty());
}

TEST_CASE("dragging after the hold extends by words") {
    Fix f;
    f.hold(midCell(7));
    REQUIRE(f.tf.selectedText() == "beta");
    f.move(midCell(13));
    CHECK(f.tf.selectedText() == "beta gamma");
    CHECK_FALSE(openBar(f.win));  // hidden during the drag
    f.move(midCell(1));
    CHECK(f.tf.selectedText() == "alpha beta");
    f.move(midCell(8));
    CHECK(f.tf.selectedText() == "beta");
    f.move(midCell(1));
    f.up(midCell(1));
    CHECK(f.tf.selectedText() == "alpha beta");
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
}

TEST_CASE("a hold on whitespace or in an empty field shows paste without a selection") {
    SUBCASE("whitespace") {
        Fix f;
        f.hold(nearStop(5));
        CHECK(f.tf.hasFocus());
        CHECK(f.tf.selectedText().empty());
        CHECK(f.tf.caret() == 5);
        CHECK_FALSE(handlesShown(f.win));
        CHECK_FALSE(caretHandleShown(f.win));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "Select All", "More"});
        f.up(nearStop(5));
        CHECK(openBar(f.win));
    }
    SUBCASE("past the end") {
        Fix f;
        f.hold(nearStop(16) + 30);
        CHECK(f.tf.selectedText().empty());
        CHECK(f.tf.caret() == 16);
        CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "Select All", "More"});
    }
    SUBCASE("empty") {
        Fix f;
        f.tf.setText("");
        f.ctx.update(0);
        f.hold(40);
        CHECK(f.tf.hasFocus());
        CHECK(f.tf.caret() == 0);
        CHECK_FALSE(handlesShown(f.win));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "More"});
    }
    SUBCASE("empty with nothing to paste shows nothing") {
        Fix f;
        f.platform.clipboard.clear();
        f.tf.setText("");
        f.ctx.update(0);
        f.hold(40);
        CHECK(f.tf.hasFocus());
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("a password field selects all and offers no copy") {
    Fix f;
    f.tf.setPassword(true);
    f.ctx.update(0);
    f.hold(midCell(7));
    CHECK(f.tf.selectedText() == "alpha beta gamma");
    CHECK(handlesShown(f.win));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "More"});
    // A drag after the hold keeps everything selected (the words stay hidden).
    f.move(midCell(2));
    CHECK(f.tf.selectedText() == "alpha beta gamma");
    f.up(midCell(2));
}

TEST_CASE("a tap still puts the caret where it lifts and shows the caret handle") {
    Fix f;
    f.down(nearStop(2));
    CHECK(f.tf.hasFocus());
    CHECK(f.tf.caret() == 16);  // as before: the caret goes where the finger lifts
    f.up(nearStop(3));
    CHECK(f.tf.caret() == 3);
    CHECK(f.tf.selectedText().empty());
    CHECK(caretHandleShown(f.win));
    CHECK_FALSE(handlesShown(f.win));
    CHECK_FALSE(openBar(f.win));
    // Below the caret: its knob's top is at or below the caret line's bottom.
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::Caret);
    REQUIRE(h);
    CHECK(h->knobRect().center().x == doctest::Approx(kContentX + kCell * 3));
    CHECK(h->knobRect().y >= f.tf.bounds().y + 6 + 16.8f - 0.01f);
    // A tap on the focused field moves the caret on its Down and shows the handle again.
    f.tap(nearStop(9));
    CHECK(f.tf.caret() == 9);
    CHECK(caretHandleShown(f.win));
    // It hides kCaretHandleSeconds later.
    f.ctx.update(wb::detail::TouchSelection::kCaretHandleSeconds + 0.01);
    CHECK_FALSE(caretHandleShown(f.win));
}

TEST_CASE("dragging the caret handle moves the caret") {
    Fix f;
    f.tap(nearStop(3));
    const wb::Vec2 k = f.caretKnob();
    f.touch(A::Down, k, 2);
    f.touch(A::Move, {k.x + 30, k.y}, 2);
    CHECK(f.tf.caret() == 7);
    CHECK(f.tf.selectedText().empty());
    f.touch(A::Move, {k.x + 60, k.y}, 2);
    CHECK(f.tf.caret() == 10);
    f.touch(A::Up, {k.x + 60, k.y}, 2);
    CHECK(f.tf.caret() == 10);
    CHECK(f.tf.selectedText().empty());
    CHECK(caretHandleShown(f.win));
    CHECK(f.changes.empty());
}

TEST_CASE("in lollipop mode a tap shows no caret handle and a hold on the caret drags it") {
    Fix f;
    wb::GestureSettings s = f.ctx.gestureSettings();
    s.selectionHandles = wb::SelectionHandles::Lollipop;
    f.ctx.setGestureSettings(s);
    f.tap(nearStop(3));
    REQUIRE(f.tf.caret() == 3);
    CHECK_FALSE(caretHandleShown(f.win));
    CHECK(nothingShown(f.win));
    f.ctx.update(1);
    f.hold(nearStop(3));
    CHECK(f.tf.selectedText().empty());
    CHECK(f.tf.caret() == 3);
    f.move(nearStop(3) + 30);
    CHECK(f.tf.caret() == 7);
    CHECK(f.tf.selectedText().empty());
    f.up(nearStop(3) + 30);
    CHECK(f.tf.caret() == 7);
    CHECK(f.tf.selectedText().empty());
    // A hold off the caret still selects the word.
    f.ctx.update(1);
    f.hold(midCell(13));
    CHECK(f.tf.selectedText() == "gamma");
    CHECK(handlesShown(f.win));
    f.up(midCell(13));
}

TEST_CASE("tapping the caret handle shows paste") {
    Fix f;
    f.tap(nearStop(3));
    REQUIRE(caretHandleShown(f.win));
    f.tapAt(f.caretKnob());
    CHECK(openBar(f.win));
    CHECK(hasLabel(f.win, "Paste"));
    CHECK_FALSE(hasLabel(f.win, "Copy"));
    CHECK(f.tf.caret() == 3);
    CHECK(f.tf.hasFocus());
    // A second tap toggles it off.
    f.tapAt(f.caretKnob());
    CHECK_FALSE(openBar(f.win));
}

TEST_CASE("typing hides the caret handle and the bar") {
    SUBCASE("the caret handle and its bar") {
        Fix f;
        f.tap(nearStop(3));
        f.tapAt(f.caretKnob());
        REQUIRE(openBar(f.win));
        f.type("z");
        CHECK(f.tf.text() == "alpzha beta gamma");
        CHECK(nothingShown(f.win));
    }
    SUBCASE("the handles and the bar") {
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        REQUIRE(handlesShown(f.win));
        f.type("z");
        CHECK(f.tf.text() == "alpha z gamma");
        CHECK(nothingShown(f.win));
    }
    SUBCASE("a key") {
        Fix f;
        f.tap(nearStop(3));
        REQUIRE(caretHandleShown(f.win));
        f.key(Key::Right);
        CHECK(f.tf.caret() == 4);
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("cut from the bar removes the word and emits changed once") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    f.tapItem("Cut");
    CHECK(f.tf.text() == "alpha  gamma");
    CHECK(f.platform.clipboard == "beta");
    REQUIRE(f.changes.size() == 1);
    CHECK(f.changes[0] == "alpha  gamma");
    CHECK(f.tf.hasFocus());
    CHECK_FALSE(handlesShown(f.win));
    CHECK_FALSE(openBar(f.win));
    CHECK(caretHandleShown(f.win));
}

TEST_CASE("paste from the bar replaces the selection") {
    Fix f;
    f.platform.clipboard = "zeta";
    f.hold(midCell(7));
    f.up(midCell(7));
    f.tapItem("Paste");
    CHECK(f.tf.text() == "alpha zeta gamma");
    CHECK(f.tf.caret() == 10);
    CHECK(f.changes.size() == 1);
    CHECK(caretHandleShown(f.win));
}

TEST_CASE("copy and select all from the bar") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    f.tapItem("Copy");
    CHECK(f.platform.clipboard == "beta");
    CHECK(f.tf.selectedText() == "beta");
    CHECK(handlesShown(f.win));
    CHECK_FALSE(openBar(f.win));
    f.ctx.update(1);
    f.hold(midCell(13));
    f.up(midCell(13));
    f.tapItem("Select All");
    CHECK(f.tf.selectedText() == "alpha beta gamma");
    CHECK(handlesShown(f.win));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "More"});
    CHECK(f.changes.empty());
}

TEST_CASE("the bar's escape or back is consumed and hides it") {
    for (Key k : {Key::Back, Key::Escape}) {
        CAPTURE(static_cast<int>(k));
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        REQUIRE(openBar(f.win));
        f.key(k);
        CHECK_FALSE(openBar(f.win));
        CHECK(f.backs == 0);
        CHECK(f.tf.selectedText() == "beta");
        // Without the bar it bubbles as before.
        f.key(Key::Back);
        CHECK(f.backs == 1);
    }
}

TEST_CASE("a mouse press hides the touch selection and mouse selection is unchanged") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    REQUIRE(handlesShown(f.win));
    f.mouse(A::Down, {nearStop(2), f.y()});
    CHECK(nothingShown(f.win));
    CHECK(f.tf.caret() == 2);
    CHECK(f.tf.selectedText().empty());
    f.mouse(A::Move, {nearStop(5), f.y()});
    CHECK(f.tf.selectedText() == "pha");
    f.mouse(A::Up, {nearStop(5), f.y()});
    CHECK(f.tf.selectedText() == "pha");
    CHECK(nothingShown(f.win));
}

TEST_CASE("a hold in a field inside a scroll area does not scroll and a quick pan still scrolls") {
    // A 200 x 100 ScrollArea holding the field and a 300-high block.
    struct ScrollFix {
        wb::test::FakePlatform platform;
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 300}});
        wb::Column& col = win.root().add<wb::Column>();
        wb::ScrollArea& sa = col.add<wb::ScrollArea>();
        wb::TextField& tf = sa.add<wb::TextField>("hello world");
        ScrollFix() {
            ctx.setPlatform(&platform);
            sa.layout().preferred = wb::Size{200, 100};
            sa.layout().crossAlign = wb::Align::Start;
            tf.layout().crossAlign = wb::Align::Start;
            sa.add<wb::Widget>().layout().preferred.h = 300;
            ctx.update(0);
        }
        void ptr(A a, wb::Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
            ctx.update(0);
        }
    };
    {
        ScrollFix f;
        const float y = f.tf.bounds().center().y;
        f.ptr(A::Down, {midCell(1), y});
        f.ctx.update(0.6);
        CHECK(f.tf.selectedText() == "hello");
        f.ptr(A::Move, {midCell(1), y - 30});
        f.ptr(A::Move, {midCell(7), y - 60});
        CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
        CHECK(f.tf.selectedText() == "hello world");
        f.ptr(A::Up, {midCell(7), y - 60});
        CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
        CHECK(handlesShown(f.win));
        // The handles follow the field when the area scrolls.
        SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
        REQUIRE(h);
        const float knobY = h->knobRect().y;
        f.sa.setScrollOffset({0, 5});
        f.ctx.update(0);
        h = openHandle(f.win, SelectionHandle::Kind::End);
        REQUIRE(h);
        CHECK(h->knobRect().y == doctest::Approx(knobY - 5));
    }
    {
        ScrollFix f;
        const float y = f.tf.bounds().center().y;
        f.ptr(A::Down, {20, y});
        f.ptr(A::Move, {20, y - 15});
        f.ptr(A::Move, {20, y - 30});
        CHECK(f.sa.scrollOffset().y > 0);
        f.ctx.update(1);  // the hold was disarmed by the pan
        CHECK(f.tf.selectedText().empty());
        f.ptr(A::Up, {20, y - 30});
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("blur hides everything without a signal") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    REQUIRE(handlesShown(f.win));
    f.other.focus();
    f.ctx.update(0);
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(nothingShown(f.win));
    CHECK(f.changes.empty());
    CHECK(f.tf.selectedText() == "beta");
}

TEST_CASE("hiding, disabling or moving the field hides the touch selection") {
    SUBCASE("hidden") {
        Fix f;
        f.hold(midCell(7));
        f.tf.setVisible(false);
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
    }
    SUBCASE("disabled") {
        Fix f;
        f.hold(midCell(7));
        f.tf.setEnabled(false);
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
    }
    SUBCASE("another window") {
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        wb::Window& w2 = f.ctx.createWindow({.size{400, 300}});
        REQUIRE(f.tf.moveTo(w2.root()));
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        CHECK(nothingShown(w2));
        // It shows in the new window.
        const wb::Vec2 at{f.tf.bounds().x + midCell(13), f.tf.bounds().center().y};
        f.ctx.queueEvent(w2.id(), wb::PointerEvent{A::Down, PointerType::Touch, at, 0, 5});
        f.ctx.update(0);
        f.ctx.update(0.6);
        CHECK(f.tf.selectedText() == "gamma");
        CHECK(handlesShown(w2));
        CHECK(nothingShown(f.win));
        f.ctx.queueEvent(w2.id(), wb::PointerEvent{A::Up, PointerType::Touch, at, 0, 5});
        f.ctx.update(0);
    }
    SUBCASE("removed") {
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        f.tf.remove(wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
    }
    SUBCASE("the window destroyed with the bar open") {
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        f.ctx.destroyWindow(f.win);
        f.ctx.update(0);
        CHECK_FALSE(f.ctx.timeUntilNextTimer());
    }
}

TEST_CASE("more appears when a context menu applies and opens it") {
    Fix f;
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Extra", [] {});
    f.canvas.setContextMenu(&menu);
    f.tf.setEditMenu(false);  // else its own menu opens
    f.ctx.update(0);
    f.hold(midCell(7));
    f.up(midCell(7));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All", "More"});
    f.tapItem("More");
    CHECK(menu.isOpen());
    CHECK_FALSE(openBar(f.win));
}

TEST_CASE("a window at rest with a selection shown has no timer") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    REQUIRE(handlesShown(f.win));
    f.ctx.update(5);  // the hold's timer is gone and the handles stay
    CHECK(handlesShown(f.win));
    f.tap(nearStop(3));
    REQUIRE(caretHandleShown(f.win));
    f.ctx.update(wb::detail::TouchSelection::kCaretHandleSeconds + 0.01);
    REQUIRE_FALSE(caretHandleShown(f.win));
    f.other.focus();
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("a changed handler that removes the field on a cut from the bar leaves no overlay widget") {
    Fix f;
    f.tf.onChange([&f](const std::string&) { f.tf.remove(wb::Transition::Immediate); });
    f.hold(midCell(7));
    f.up(midCell(7));
    f.tapItem("Cut");
    f.ctx.update(0);
    int left = 0;
    const auto kids = f.win.overlay().children();
    for (const auto& c : kids)
        if (dynamic_cast<SelectionHandle*>(c.get()) || dynamic_cast<EditBar*>(c.get())) ++left;
    CHECK(left == 0);
    CHECK(f.platform.clipboard == "beta");
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

// ---- Review fix round 1 -------------------------------------------------------------------------

TEST_CASE("a blur during the hold's drag leaves the next hold's bar showing") {
    Fix f;
    f.hold(midCell(7));
    f.move(midCell(13));
    REQUIRE_FALSE(openBar(f.win));  // hidden while it drags
    f.other.focus();
    f.ctx.update(0);
    CHECK(nothingShown(f.win));
    f.up(midCell(13));
    f.tf.focus();
    f.ctx.update(1);
    f.touch(A::Down, {midCell(1), f.y()}, 2);
    f.ctx.update(0.6);
    CHECK(f.tf.selectedText() == "alpha");
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
    f.touch(A::Up, {midCell(1), f.y()}, 2);
    CHECK(openBar(f.win));
}

TEST_CASE("a combo box hides the touch selection on its keys and its arrow") {
    struct ComboFix {
        wb::test::FakePlatform platform;
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{400, 300}});
        wb::Canvas& canvas = win.root().add<wb::Canvas>();
        wb::ComboBox& cb = canvas.add<wb::ComboBox>(std::vector<std::string>{"one", "two"}, "alpha beta");
        ComboFix() {
            ctx.setPlatform(&platform);
            platform.clipboard = "x";
            place(cb, {0, 100, 300, 28.8f});
            ctx.update(0);
        }
        void touch(A a, wb::Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
            ctx.update(0);
        }
        void holdBeta() {
            touch(A::Down, {midCell(7), 109});
            ctx.update(0.6);
            touch(A::Up, {midCell(7), 109});
            REQUIRE(cb.selectedText() == "beta");
            REQUIRE(handlesShown(win));
        }
    };
    SUBCASE("Down") {
        ComboFix f;
        f.holdBeta();
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Down, true});
        f.ctx.update(0);
        CHECK(f.cb.isOpen());
        CHECK(nothingShown(f.win));
    }
    SUBCASE("Escape while the bar shows is consumed") {
        ComboFix f;
        f.holdBeta();
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Escape, true});
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        CHECK(f.cb.selectedText() == "beta");
    }
    SUBCASE("a tap on the arrow") {
        ComboFix f;
        f.holdBeta();
        const wb::Vec2 arrow{f.cb.bounds().x + f.cb.bounds().w - 10, 109};
        f.touch(A::Down, arrow);
        CHECK(nothingShown(f.win));
        f.touch(A::Up, arrow);
        CHECK(f.cb.isOpen());
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("a press outside the field hides the touch selection and keeps focus") {
    SUBCASE("a touch tap on a panel") {
        Fix f;
        auto& panel = f.canvas.add<wb::Panel>();
        place(panel, {200, 200, 100, 40});
        f.ctx.update(0);
        f.hold(midCell(7));
        f.up(midCell(7));
        REQUIRE(handlesShown(f.win));
        f.tapAt({250, 220});
        CHECK(nothingShown(f.win));
        CHECK(f.tf.hasFocus());
        CHECK(f.tf.selectedText() == "beta");
    }
    SUBCASE("a mouse press on a panel") {
        Fix f;
        auto& panel = f.canvas.add<wb::Panel>();
        place(panel, {200, 200, 100, 40});
        f.ctx.update(0);
        f.tap(nearStop(3));
        REQUIRE(caretHandleShown(f.win));
        f.mouse(A::Down, {250, 220});
        CHECK(nothingShown(f.win));
        f.mouse(A::Up, {250, 220});
        CHECK(f.tf.hasFocus());
    }
    SUBCASE("a touch on a handle keeps it") {
        Fix f;
        f.hold(midCell(7));
        f.up(midCell(7));
        SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
        REQUIRE(h);
        const wb::Vec2 k = h->knobRect().center();
        f.touch(A::Down, k, 3);
        CHECK(handlesShown(f.win));
        f.touch(A::Up, k, 3);
        CHECK(handlesShown(f.win));
    }
}

TEST_CASE("a secondary mouse press on the field hides the touch selection") {
    Fix f;
    f.hold(midCell(7));
    f.up(midCell(7));
    REQUIRE(handlesShown(f.win));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, {nearStop(2), f.y()}, 2, 0});
    f.ctx.update(0);
    CHECK(nothingShown(f.win));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, {nearStop(2), f.y()}, 2, 0});
    f.ctx.update(0);
}

TEST_CASE("a hold on an unfocused number field arms nothing and a focused one selects") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    platform.clipboard = "x";
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& nf = canvas.add<wb::NumberField>(12345);
    place(nf, {0, 100, 200, 28.8f});
    ctx.update(0);
    const double start = nf.value();
    auto touch = [&](A a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        ctx.update(0);
    };
    const float y = 109;
    touch(A::Down, {midCell(1), y});
    ctx.update(0.6);
    CHECK_FALSE(nf.hasFocus());
    CHECK(nothingShown(win));
    // The drag after it scrubs, as any unfocused touch drag does.
    touch(A::Move, {midCell(1) + 40, y});
    CHECK(nf.value() != start);
    touch(A::Up, {midCell(1) + 40, y});
    CHECK(nothingShown(win));
    // Focused: the hold selects.
    nf.focus();
    ctx.update(1);
    touch(A::Down, {midCell(1), y});
    ctx.update(0.6);
    CHECK_FALSE(nf.selectedText().empty());
    CHECK(handlesShown(win));
    touch(A::Up, {midCell(1), y});
}

TEST_CASE("in lollipop mode a hold that focuses the field selects instead of dragging a stale caret") {
    Fix f;
    wb::GestureSettings s = f.ctx.gestureSettings();
    s.selectionHandles = wb::SelectionHandles::Lollipop;
    f.ctx.setGestureSettings(s);
    REQUIRE(f.tf.caret() == 16);
    // Unfocused: the stop under the finger is the caret's, but this Down focused the field.
    f.hold(nearStop(16) + 20);
    CHECK(f.tf.hasFocus());
    CHECK(f.tf.caret() == 16);
    CHECK(openBar(f.win));
    CHECK(hasLabel(f.win, "Paste"));
    f.up(nearStop(16) + 20);
}

namespace {
// MonoTestFont with every cell mirrored: the text reads from the right.
struct MirroredFont : wb::MonoTestFont {
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        std::vector<wb::CaretStop> out = wb::MonoTestFont::caretStops(utf8, family, size, scale);
        const float w = out.empty() ? 0.f : out.back().x;
        for (wb::CaretStop& st : out) st = {st.byte, w - st.x, w - st.x, true};
        return out;
    }
};
}  // namespace

TEST_CASE("a hold on right-to-left stops selects the word under the finger") {
    Fix f;
    f.ctx.setFontProvider(std::make_unique<MirroredFont>());
    f.ctx.update(0);
    // Cluster 7 ("beta") spans x 16 * 8.4 - 8 * 8.4 to 16 * 8.4 - 7 * 8.4 of the content box.
    const float x = kContentX + kCell * 16 - kCell * 7.5f;
    f.hold(x);
    CHECK(f.tf.selectedText() == "beta");
    CHECK(handlesShown(f.win));
    f.up(x);
}

TEST_CASE("a second finger or a key during the hold's drag ends it where it is") {
    SUBCASE("a second finger on the field") {
        Fix f;
        f.hold(midCell(7));
        f.move(midCell(13));
        REQUIRE(f.tf.selectedText() == "beta gamma");
        f.touch(A::Down, {nearStop(2), f.y()}, 2);
        CHECK(f.tf.selectedText() == "beta gamma");
        CHECK(handlesShown(f.win));
        CHECK(openBar(f.win));
        f.move(midCell(1));
        CHECK(f.tf.selectedText() == "beta gamma");
        f.touch(A::Up, {nearStop(2), f.y()}, 2);
        f.up(midCell(1));
        CHECK(f.tf.selectedText() == "beta gamma");
        CHECK(handlesShown(f.win));
    }
    SUBCASE("a key") {
        Fix f;
        f.hold(midCell(7));
        f.move(midCell(13));
        f.key(Key::Escape);
        CHECK(nothingShown(f.win));
        f.move(midCell(1));
        CHECK(f.tf.selectedText() == "beta gamma");
        CHECK(nothingShown(f.win));
        f.up(midCell(1));
        CHECK(nothingShown(f.win));
        // The next hold shows its bar (the drag flag was cleared).
        f.ctx.update(1);
        f.touch(A::Down, {midCell(1), f.y()}, 2);
        f.ctx.update(0.6);
        CHECK(openBar(f.win));
        f.touch(A::Up, {midCell(1), f.y()}, 2);
    }
}

TEST_CASE("a touch caret drag on the focused field shows the caret handle at its Up") {
    Fix f;
    f.tap(nearStop(3));
    f.ctx.update(5);
    REQUIRE_FALSE(caretHandleShown(f.win));
    f.down(nearStop(2));
    f.move(nearStop(6));
    CHECK(f.tf.caret() == 6);
    f.up(nearStop(6));
    CHECK(f.tf.caret() == 6);
    CHECK(f.tf.selectedText().empty());
    CHECK(caretHandleShown(f.win));
}

// ---- Review fix round 2 -------------------------------------------------------------------------

TEST_CASE("a mouse press on the bar hides it and does not reach the widget under it") {
    Fix f;
    auto& under = f.canvas.add<wb::Button>("under");
    int clicks = 0;
    under.onClick([&clicks] { ++clicks; });
    f.ctx.update(0);
    f.hold(midCell(7));
    f.up(midCell(7));
    EditBar* b = openBar(f.win);
    REQUIRE(b);
    const wb::Vec2 at = b->itemRect(0).center();
    place(under, {at.x - 20, at.y - 10, 40, 20});
    f.ctx.update(0);
    REQUIRE(openBar(f.win));
    f.mouse(A::Down, at);
    CHECK_FALSE(openBar(f.win));
    f.mouse(A::Up, at);
    CHECK(clicks == 0);
    CHECK(nothingShown(f.win));
}

TEST_CASE("a hold that focuses the field again leaves the next Down a caret drag") {
    Fix f;
    f.down(nearStop(2));
    REQUIRE(f.tf.hasFocus());
    f.other.focus();
    f.ctx.update(0);
    REQUIRE_FALSE(f.tf.hasFocus());
    f.ctx.update(0.6);  // the hold focuses the field again and selects
    REQUIRE(f.tf.hasFocus());
    f.up(nearStop(2));
    f.ctx.update(1);
    // That focus belonged to the hold: this Down on the focused field drags the caret.
    f.touch(A::Down, {nearStop(3), f.y()}, 2);
    CHECK(f.tf.caret() == 3);
    f.touch(A::Move, {nearStop(8), f.y()}, 2);
    CHECK(f.tf.caret() == 8);
    CHECK(f.tf.selectedText().empty());
    f.touch(A::Up, {nearStop(8), f.y()}, 2);
}

TEST_CASE("the bar follows a subclass's own edit actions") {
    struct Mine : wb::TextField {
        using wb::TextField::TextField;
        std::vector<wb::EditAction> done;
        bool pastes = true;
        WB_TEST_NOINLINE bool canPerformEditAction(wb::EditAction a) const override {
            return (a != wb::EditAction::Paste || pastes) && wb::TextField::canPerformEditAction(a);
        }
        WB_TEST_NOINLINE bool performEditAction(wb::EditAction a) override {
            done.push_back(a);
            return wb::TextField::performEditAction(a);
        }
    };
    Fix f;
    Mine& m = f.canvas.add<Mine>("alpha beta gamma");
    place(m, {0, 140, 300, 28.8f});
    f.tf.setVisible(false);
    f.ctx.update(0);
    const auto hold = [&] {
        const wb::Vec2 p{midCell(7), m.bounds().y + 9};
        f.touch(A::Down, p);
        f.ctx.update(0.6);
        f.touch(A::Up, p);
    };
    m.pastes = false;
    hold();
    REQUIRE(m.selectedText() == "beta");
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Select All", "More"});
    f.tapItem("Copy");
    CHECK(f.platform.clipboard == "beta");
    CHECK(handlesShown(f.win));  // as without an override
    f.ctx.update(1);
    hold();
    f.tapItem("Select All");
    CHECK(m.selectedText() == "alpha beta gamma");
    CHECK(handlesShown(f.win));
    f.tapItem("Cut");
    CHECK(m.text() == "");
    CHECK(m.done == std::vector{wb::EditAction::Copy, wb::EditAction::SelectAll, wb::EditAction::Cut});
}
