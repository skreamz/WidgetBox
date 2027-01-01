// Touch selection in TextEdit (Layer 4b D3): a hold selects a word, a drag after it extends by
// words and auto-scrolls, the handles, the caret handle and the edit bar; and the bar hiding
// while a scroll moves (the editor's own and an enclosing ScrollArea's, for TextField too).
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The editor's padding is {8, 6, 8, 6}: placed at {0, 50, 400, 200}, its text box is
// {8, 56, 384, 188} and row r's top is at 56 + 16.8 r (unscrolled).

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using A = wb::PointerAction;
using wb::Key;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;

constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
constexpr float kX = 8;
constexpr float kTop = 50;
constexpr float kY = kTop + 6;

// The middle of cluster `col` of an unscrolled row.
wb::Vec2 mid(std::size_t line, float col) {
    return {kX + (col + 0.5f) * kCell, kY + (static_cast<float>(line) + 0.5f) * kLine};
}

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

std::string lines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i) + " word " + std::to_string(i);
    }
    return s;
}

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
int overlayWidgets(wb::Window& win) {
    int n = 0;
    const auto kids = win.overlay().children();
    for (const auto& c : kids)
        if (dynamic_cast<SelectionHandle*>(c.get()) || dynamic_cast<EditBar*>(c.get())) ++n;
    return n;
}
std::vector<std::string_view> labels(wb::Window& win) {
    EditBar* b = openBar(win);
    if (!b) return {};
    const auto l = b->itemLabels();
    return {l.begin(), l.end()};
}
bool menuHolds(const wb::Widget& w, std::string_view text) {
    if (const auto* item = dynamic_cast<const wb::MenuItem*>(&w); item && item->text() == text) return true;
    const auto kids = w.children();
    for (const auto& c : kids)
        if (menuHolds(*c, text)) return true;
    return false;
}

// A 400 x 300 window whose Canvas holds a 400 x 200 TextEdit at y 50 with 40 lines
// "line N word N" and a Button below it. The clipboard holds "x"; longPressSeconds 0.5,
// touchSlop 8.
struct Fix {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Canvas& canvas = win.root().add<wb::Canvas>();
    wb::TextEdit& te = canvas.add<wb::TextEdit>();
    wb::Button& other = canvas.add<wb::Button>("other");
    int selectionChanges = 0, edits = 0;

    Fix() {
        ctx.setPlatform(&platform);
        platform.clipboard = "x";
        te.setText(lines(40));
        place(te, {0, kTop, 400, 200});
        place(other, {0, 260, 100, 30});
        te.selectionChanged.connect([this] { ++selectionChanges; });
        te.edited.connect([this] { ++edits; });
        ctx.update(0);
    }
    void touch(A a, wb::Vec2 p, std::uint64_t id = 1, double dt = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
        ctx.update(dt);
    }
    void tap(wb::Vec2 p) {
        touch(A::Down, p);
        touch(A::Up, p);
    }
    // A touch held still past the deadline (the finger stays down).
    void hold(wb::Vec2 p, std::uint64_t id = 1) {
        touch(A::Down, p, id);
        ctx.update(0.6);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
        ctx.update(0);
    }
    void tapItem(std::string_view label) {
        EditBar* b = openBar(win);
        REQUIRE(b);
        const auto l = b->itemLabels();
        std::size_t i = 0;
        while (i < l.size() && l[i] != label) ++i;
        REQUIRE(i < l.size());
        tap(b->itemRect(i).center());
    }
};

// Counts what asks it for the edit bar's items.
struct AskedEdit : wb::TextEdit {
    mutable int asked = 0;

protected:
    WB_TEST_NOINLINE bool canPerformEditAction(wb::EditAction a) const override {
        ++asked;
        return TextEdit::canPerformEditAction(a);
    }
};

// MonoTestFont whose stops never fall inside a ZWJ sequence (before or after a U+200D): such a
// sequence is one cluster, as a shaping font makes it.
struct ZwjFont : wb::MonoTestFont {
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        const std::vector<wb::CaretStop> all = wb::MonoTestFont::caretStops(utf8, family, size, scale);
        std::vector<wb::CaretStop> out;
        constexpr std::string_view kZwj = "\xE2\x80\x8D";
        for (const wb::CaretStop& st : all) {
            const bool atZwj = utf8.substr(st.byte).starts_with(kZwj);
            const bool afterZwj = st.byte >= kZwj.size() && utf8.substr(st.byte - kZwj.size()).starts_with(kZwj);
            if (!atZwj && !afterZwj) out.push_back(st);
        }
        return out;
    }
};

}  // namespace

TEST_CASE("a hold on a word selects it and shows handles and the bar") {
    Fix f;
    f.hold(mid(2, 8));
    CHECK(f.te.hasFocus());
    CHECK(f.te.selectedText() == "word");
    CHECK(f.te.selections()[0] == TextSelection{{2, 7}, {2, 11}});
    CHECK(f.selectionChanges == 1);
    CHECK(handlesShown(f.win));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All", "More"});
    f.touch(A::Up, mid(2, 8));
    // The Up after a hold is not a tap: the selection and everything shown stay.
    CHECK(f.te.selectedText() == "word");
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
    CHECK_FALSE(caretHandleShown(f.win));
    CHECK(f.edits == 0);
}

TEST_CASE("a hold collapses several selections to the held word") {
    Fix f;
    f.te.setSelections({{{0, 0}, {0, 0}}, {{5, 0}, {5, 4}}, {{9, 2}, {9, 2}}}, 1);
    f.ctx.update(0);
    REQUIRE(f.te.selections().size() == 3);
    f.hold(mid(3, 1));
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.selectedText() == "line");
    CHECK(f.te.selections()[0] == TextSelection{{3, 0}, {3, 4}});
    CHECK(handlesShown(f.win));
    f.touch(A::Up, mid(3, 1));
}

TEST_CASE("dragging after the hold extends by words across lines and auto-scrolls") {
    Fix f;
    f.hold(mid(2, 8));
    REQUIRE(f.te.selectedText() == "word");
    f.touch(A::Move, mid(4, 1));
    // From the held word to the end of the word under the finger, two lines down.
    CHECK(f.te.selections()[0] == TextSelection{{2, 7}, {4, 4}});
    CHECK_FALSE(openBar(f.win));  // hidden during the drag
    CHECK(handlesShown(f.win));
    f.touch(A::Move, mid(1, 8));
    CHECK(f.te.selections()[0] == TextSelection{{2, 11}, {1, 7}});
    // Below the viewport: the view scrolls on a timer and the selection grows with it.
    f.touch(A::Move, {kX + 3 * kCell, kTop + 210});
    const TextPosition before = f.te.caret();
    CHECK(f.te.scrollOffset().y == doctest::Approx(0));
    REQUIRE(f.ctx.timeUntilNextTimer());
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y > 50);
    CHECK(f.te.caret().line > before.line);
    CHECK(f.te.selections()[0].anchor == TextPosition{2, 7});
    f.touch(A::Up, {kX + 3 * kCell, kTop + 210});
    const float off = f.te.scrollOffset().y;
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y == doctest::Approx(off));  // the drag ended: no more scrolling
    CHECK(openBar(f.win));  // back at the Up
}

TEST_CASE("a hold in read-only text selects and offers copy") {
    Fix f;
    f.te.setReadOnly(true);
    f.ctx.update(0);
    f.hold(mid(6, 2));
    CHECK(f.te.selectedText() == "line");
    CHECK(handlesShown(f.win));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Copy", "Select All", "More"});
    f.touch(A::Up, mid(6, 2));
    f.tapItem("Copy");
    CHECK(f.platform.clipboard == "line");
    CHECK_FALSE(openBar(f.win));
    CHECK(handlesShown(f.win));
    SUBCASE("on whitespace: select all and more, no handles") {
        f.hold(mid(9, 4));  // (away from the handles below row 6)
        CHECK(f.te.selectedText().empty());
        CHECK_FALSE(handlesShown(f.win));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Select All", "More"});
        f.touch(A::Up, mid(9, 4));
    }
    SUBCASE("empty read-only text shows nothing") {
        f.te.setText("");
        f.ctx.update(0);
        f.hold(mid(0, 2));
        CHECK(nothingShown(f.win));
        f.touch(A::Up, mid(0, 2));
    }
}

TEST_CASE("a hold on whitespace or in empty editable text shows paste") {
    SUBCASE("whitespace: paste and select all") {
        Fix f;
        f.hold({kX + 4 * kCell + 1, mid(2, 0).y});
        CHECK(f.te.selectedText().empty());
        CHECK(f.te.caret() == TextPosition{2, 4});
        CHECK_FALSE(handlesShown(f.win));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "Select All", "More"});
        f.touch(A::Up, {kX + 4 * kCell + 1, mid(2, 0).y});
    }
    SUBCASE("empty text: paste") {
        Fix f;
        f.te.setText("");
        f.ctx.update(0);
        f.hold(mid(0, 3));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "More"});
        f.touch(A::Up, mid(0, 3));
        f.tapItem("Paste");
        CHECK(f.te.text() == "x");
        CHECK(f.edits == 1);
        CHECK(caretHandleShown(f.win));
    }
}

TEST_CASE("the bar's actions run as input") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    const int changes = f.selectionChanges;
    SUBCASE("cut") {
        f.tapItem("Cut");
        CHECK(f.platform.clipboard == "word");
        CHECK(f.te.document().lineText(2) == "line 2  2");
        CHECK(f.edits == 1);
        CHECK(caretHandleShown(f.win));
        CHECK_FALSE(handlesShown(f.win));
        CHECK_FALSE(openBar(f.win));
    }
    SUBCASE("select all") {
        f.tapItem("Select All");
        CHECK(f.te.selections()[0].range() == wb::TextRange{{0, 0}, f.te.document().endPosition()});
        CHECK(f.selectionChanges == changes + 1);
        CHECK(handlesShown(f.win) == false);  // the far end is scrolled out of view
        CHECK(openHandle(f.win, SelectionHandle::Kind::Start));
        CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "More"});
    }
}

TEST_CASE("more opens the text edit's context menu with the host's items") {
    Fix f;
    std::vector<TextPosition> opened;
    f.te.contextMenuOpening.connect([&](wb::Menu& m, TextPosition p) {
        m.addAction("Extra", [] {});
        opened.push_back(p);
    });
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    REQUIRE(f.te.contextMenu());
    f.tapItem("More");
    CHECK(f.te.contextMenu()->isOpen());
    CHECK(menuHolds(*f.te.contextMenu(), "Extra"));
    CHECK(menuHolds(*f.te.contextMenu(), "Copy"));
    CHECK(opened == std::vector<TextPosition>{{2, 11}});
    CHECK_FALSE(openBar(f.win));
    CHECK(f.te.selectedText() == "word");  // More moves nothing
}

TEST_CASE("more opens over the gutter's columns too") {
    Fix f;
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    // A word at the start of a row: the bar's left edge is over the gutter.
    const wb::Rect r = *f.te.rectAt({2, 0});
    f.hold(r.center());
    REQUIRE(f.te.selectedText() == "line");
    f.touch(A::Up, r.center());
    f.tapItem("More");
    CHECK(f.te.contextMenu()->isOpen());
}

TEST_CASE("setEditMenu false leaves more to the host's menu") {
    Fix f;
    f.te.setEditMenu(false);
    f.ctx.update(0);
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All"});
    // An ancestor's menu: More opens it.
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Host", [] {});
    f.canvas.setContextMenu(&menu);
    f.ctx.update(0);
    f.hold(mid(3, 8));
    f.touch(A::Up, mid(3, 8));
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Paste", "Select All", "More"});
    f.tapItem("More");
    CHECK(menu.isOpen());
}

TEST_CASE("handles follow the text when it scrolls and hide when scrolled out") {
    Fix f;
    f.hold(mid(3, 8));
    f.touch(A::Up, mid(3, 8));
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    const float knobY = h->knobRect().y;
    const float barY = openBar(f.win)->bounds().y;
    f.te.setScrollOffset({0, kLine});
    f.ctx.update(0);
    h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    CHECK(h->knobRect().y == doctest::Approx(knobY - kLine));
    REQUIRE(openBar(f.win));
    CHECK(openBar(f.win)->bounds().y == doctest::Approx(barY - kLine));
    // Scrolled out: the handles hide (the selection stays), and come back.
    f.te.setScrollOffset({0, 10 * kLine});
    f.ctx.update(0);
    CHECK_FALSE(openHandle(f.win, SelectionHandle::Kind::End));
    CHECK_FALSE(openHandle(f.win, SelectionHandle::Kind::Start));
    CHECK(f.te.selectedText() == "word");
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    CHECK(h->knobRect().y == doctest::Approx(knobY));
}

TEST_CASE("dragging a handle moves its end and auto-scrolls at the edge") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    const wb::Vec2 k = h->knobRect().center();
    f.touch(A::Down, k, 3);
    // Two lines down: the end follows the finger minus the grab offset.
    f.touch(A::Move, {k.x + 2 * kCell, k.y + 2 * kLine}, 3);
    CHECK(f.te.selections()[0] == TextSelection{{2, 7}, {4, 13}});
    CHECK_FALSE(openBar(f.win));
    // Never across the other end.
    f.touch(A::Move, {kX, k.y - 3 * kLine}, 3);
    CHECK(f.te.selections()[0] == TextSelection{{2, 7}, {2, 8}});
    // Past the bottom: the view scrolls and the end follows.
    f.touch(A::Move, {k.x, kTop + 205}, 3);
    const std::size_t line = f.te.caret().line;
    REQUIRE(f.ctx.timeUntilNextTimer());
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y > 50);
    CHECK(f.te.caret().line > line);
    f.touch(A::Up, {k.x, kTop + 205}, 3);
    const float off = f.te.scrollOffset().y;
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    CHECK(f.te.scrollOffset().y == doctest::Approx(off));  // the handle's drag ended
}

TEST_CASE("a handle held at the edge ticks for each stop the auto-scroll moves its end") {
    struct Recording : wb::HapticsBackend {
        int selections = 0;
        void perform(wb::HapticFeedback fb) override { selections += fb == wb::HapticFeedback::Selection ? 1 : 0; }
    } haptics;
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    const wb::Vec2 k = h->knobRect().center();
    f.ctx.setHaptics(&haptics);
    f.touch(A::Down, k, 3);
    f.touch(A::Move, {k.x, kTop + 205}, 3);
    const int before = haptics.selections;  // the grab and the move's own stop
    CHECK(before == 2);
    const std::size_t line = f.te.caret().line;
    for (int i = 0; i < 4; ++i) f.ctx.update(0.05);
    REQUIRE(f.te.caret().line > line);
    CHECK(haptics.selections > before);
    CHECK(haptics.selections - before <= 4);  // at most one per auto-scroll step
    f.touch(A::Up, {k.x, kTop + 205}, 3);
    f.ctx.setHaptics(nullptr);
}

TEST_CASE("the bar hides during a pan and its fling and returns after") {
    Fix f;
    f.hold(mid(3, 8));
    f.touch(A::Up, mid(3, 8));
    REQUIRE(openBar(f.win));
    // A quick swipe up on the text.
    float y = kTop + 150;
    f.touch(A::Down, {200, y}, 2, 0.01);
    for (int i = 0; i < 5; ++i) {
        y -= 20;
        f.touch(A::Move, {200, y}, 2, 0.01);
        if (i == 1) {
            CHECK_FALSE(openBar(f.win));  // hidden as soon as the pan moves
            CHECK(f.te.selectedText() == "word");
        }
    }
    f.touch(A::Up, {200, y}, 2, 0.01);
    REQUIRE(f.te.flinging());
    CHECK_FALSE(openBar(f.win));  // and while it flings
    f.ctx.update(0.1);
    CHECK_FALSE(openBar(f.win));
    for (int i = 0; i < 40 && f.te.flinging(); ++i) f.ctx.update(0.1);
    REQUIRE_FALSE(f.te.flinging());
    f.ctx.update(0);
    // At rest: the selection kept, the bar back (the word is scrolled out: the handles hidden).
    CHECK(f.te.selectedText() == "word");
    CHECK(openBar(f.win));
    CHECK(f.te.scrollOffset().y > 3 * kLine);
    CHECK_FALSE((f.ctx.timeUntilNextTimer() && *f.ctx.timeUntilNextTimer() > 1.0));
    // A pan without a fling: the bar comes back at the Up.
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    REQUIRE(openBar(f.win));
    f.touch(A::Down, {200, kTop + 150}, 2, 0.01);
    f.touch(A::Move, {200, kTop + 130}, 2, 0.5);
    f.touch(A::Move, {200, kTop + 129}, 2, 0.5);
    CHECK_FALSE(openBar(f.win));
    f.touch(A::Up, {200, kTop + 129}, 2, 0.5);
    REQUIRE_FALSE(f.te.flinging());
    CHECK(openBar(f.win));
    CHECK(handlesShown(f.win));
}

TEST_CASE("a hold on an emoji sequence selects whole clusters") {
    Fix f;
    f.ctx.setFontProvider(std::make_unique<ZwjFont>());
    // "ab " then man ZWJ woman ZWJ girl (one cluster of 5 code points) then " cd".
    const std::string family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7";
    f.te.setText("ab " + family + " cd");
    f.ctx.update(0);
    // On the cluster's middle code point (the woman, the fifth cell).
    f.hold(mid(0, 5));
    CHECK(f.te.selections()[0] == TextSelection{{0, 3}, {0, 3 + family.size()}});
    CHECK(f.te.selectedText() == family);
    CHECK(handlesShown(f.win));
    // Dragging the end handle back toward the start keeps one cluster: never inside it.
    f.touch(A::Up, mid(0, 5));
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    const wb::Vec2 k = h->knobRect().center();
    f.touch(A::Down, k, 3);
    f.touch(A::Move, {k.x - 3 * kCell, k.y}, 3);
    CHECK(f.te.selections()[0] == TextSelection{{0, 3}, {0, 3 + family.size()}});
    f.touch(A::Up, {k.x - 3 * kCell, k.y}, 3);
}

TEST_CASE("setText while handles are shown hides them and a stale handle drag does nothing") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    const wb::Vec2 k = h->knobRect().center();
    f.touch(A::Down, k, 3);
    f.touch(A::Move, {k.x + 2 * kCell, k.y + kLine}, 3);
    REQUIRE(f.te.selections()[0] == TextSelection{{2, 7}, {3, 13}});
    f.te.setText("short\ntext");
    f.ctx.update(0);
    CHECK(nothingShown(f.win));
    const int changes = f.selectionChanges;
    // The finger goes on: nothing follows it.
    f.touch(A::Move, {k.x + 4 * kCell, k.y + 2 * kLine}, 3);
    f.touch(A::Move, {k.x, kTop + 205}, 3);
    f.ctx.update(0.1);
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {0, 0}});
    CHECK(f.selectionChanges == changes);
    f.touch(A::Up, {k.x, kTop + 205}, 3);
    CHECK(nothingShown(f.win));
    SUBCASE("during the hold's drag") {
        f.hold(mid(0, 2));
        f.touch(A::Move, mid(1, 2));
        REQUIRE(f.te.selectedText() == "short\ntext");
        f.te.setDocument(std::make_shared<wb::TextDocument>("another\ndocument\nhere"));
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        f.touch(A::Move, mid(2, 2));
        f.ctx.update(0.1);
        CHECK(f.te.selectedText().empty());
        f.touch(A::Up, mid(2, 2));
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("moving a TextEdit to another window with handles shown moves nothing stale") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    REQUIRE(handlesShown(f.win));
    // A handle held as the move happens.
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::End);
    REQUIRE(h);
    f.touch(A::Down, h->knobRect().center(), 3);
    wb::Window& w2 = f.ctx.createWindow({.size{400, 300}});
    REQUIRE(f.te.moveTo(w2.root()));
    f.ctx.update(0);
    CHECK(nothingShown(f.win));
    CHECK(nothingShown(w2));
    CHECK(overlayWidgets(f.win) == 0);
    f.touch(A::Move, {200, 200}, 3);
    f.touch(A::Up, {200, 200}, 3);
    CHECK(f.te.selectedText() == "word");
    // It shows in the new window only.
    const wb::Vec2 at = f.te.rectAt({1, 1})->center();
    f.ctx.queueEvent(w2.id(), wb::PointerEvent{A::Down, PointerType::Touch, at, 0, 5});
    f.ctx.update(0);
    f.ctx.update(0.6);
    CHECK(f.te.selectedText() == "line");
    CHECK(handlesShown(w2));
    CHECK(nothingShown(f.win));
    f.ctx.queueEvent(w2.id(), wb::PointerEvent{A::Up, PointerType::Touch, at, 0, 5});
    f.ctx.update(0);
    f.te.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(overlayWidgets(w2) == 0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("a tap still places the caret on lift and a pan still scrolls") {
    Fix f;
    f.te.focus();
    f.ctx.update(0);
    const TextPosition start = f.te.caret();
    f.touch(A::Down, mid(3, 2));
    CHECK(f.te.caret() == start);  // nothing at the Down
    f.touch(A::Up, mid(3, 2));
    CHECK(f.te.caret() == TextPosition{3, 2});
    CHECK(caretHandleShown(f.win));
    CHECK_FALSE(openBar(f.win));
    // Tapping the caret handle toggles its bar.
    SelectionHandle* h = openHandle(f.win, SelectionHandle::Kind::Caret);
    REQUIRE(h);
    f.tap(h->knobRect().center());
    CHECK(labels(f.win) == std::vector<std::string_view>{"Paste", "Select All", "More"});
    // A pan scrolls and moves no caret.
    f.touch(A::Down, mid(8, 2));
    f.touch(A::Move, {mid(8, 2).x, mid(8, 2).y - 30});
    f.touch(A::Move, {mid(8, 2).x, mid(8, 2).y - 60});
    CHECK(f.te.scrollOffset().y > 0);
    f.touch(A::Up, {mid(8, 2).x, mid(8, 2).y - 60});
    CHECK(f.te.caret() == TextPosition{3, 2});
    // A key hides the caret handle.
    f.key(Key::Right);
    CHECK(nothingShown(f.win));
    // The caret handle hides on its own.
    f.te.setScrollOffset({0, 0});
    f.ctx.update(0);
    f.tap(mid(5, 3));
    REQUIRE(caretHandleShown(f.win));
    f.ctx.update(wb::detail::TouchSelection::kCaretHandleSeconds + 0.01);
    CHECK_FALSE(caretHandleShown(f.win));
    // Read-only text shows no caret handle.
    f.te.setReadOnly(true);
    f.tap(mid(6, 3));
    CHECK(f.te.caret() == TextPosition{6, 3});
    CHECK_FALSE(caretHandleShown(f.win));
}

TEST_CASE("a tap, a key, typing, a mouse press or blur hides the touch selection") {
    Fix f;
    auto show = [&f] {
        f.hold(mid(2, 8));
        f.touch(A::Up, mid(2, 8));
        REQUIRE(handlesShown(f.win));
    };
    SUBCASE("a tap elsewhere in the text places the caret") {
        show();
        f.tap(mid(5, 2));
        CHECK(f.te.caret() == TextPosition{5, 2});
        CHECK_FALSE(handlesShown(f.win));
        CHECK_FALSE(openBar(f.win));
        CHECK(caretHandleShown(f.win));
    }
    SUBCASE("escape closes the bar and is consumed") {
        show();
        f.key(Key::Escape);
        CHECK(nothingShown(f.win));
        CHECK(f.te.selectedText() == "word");
        CHECK(f.te.hasFocus());
    }
    SUBCASE("typing") {
        show();
        f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"z"});
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        CHECK(f.te.document().lineText(2) == "line 2 z 2");
    }
    SUBCASE("a mouse press on the text") {
        show();
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, mid(6, 2), 0, 0, 1});
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, mid(6, 2), 0, 0});
        f.ctx.update(0);
        CHECK(f.te.caret() == TextPosition{6, 2});
    }
    SUBCASE("blur") {
        show();
        f.other.focus();
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
        CHECK_FALSE(f.ctx.timeUntilNextTimer());
    }
    SUBCASE("setSelection by code") {
        show();
        f.te.setSelection({{0, 0}, {0, 2}});
        f.ctx.update(0);
        CHECK(nothingShown(f.win));
    }
}

TEST_CASE("in lollipop mode a hold on the caret drags it") {
    Fix f;
    wb::GestureSettings g = f.ctx.gestureSettings();
    g.selectionHandles = wb::SelectionHandles::Lollipop;
    f.ctx.setGestureSettings(g);
    f.te.focus();
    f.ctx.update(0);
    f.tap({kX + 3 * kCell + 1, mid(2, 0).y});
    REQUIRE(f.te.caret() == TextPosition{2, 3});
    CHECK_FALSE(caretHandleShown(f.win));  // iOS has none
    f.hold({kX + 3 * kCell + 1, mid(2, 0).y});
    CHECK(f.te.selectedText().empty());
    f.touch(A::Move, {kX + 9 * kCell + 1, mid(3, 0).y});
    CHECK(f.te.selections()[0] == TextSelection{{3, 9}, {3, 9}});
    f.touch(A::Up, {kX + 9 * kCell + 1, mid(3, 0).y});
    CHECK(f.te.selectedText().empty());
}

TEST_CASE("a second finger during the hold's drag ends it where it is") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Move, mid(3, 8));
    REQUIRE(f.te.selections()[0] == TextSelection{{2, 7}, {3, 11}});
    f.touch(A::Down, mid(8, 2), 2);
    f.touch(A::Move, mid(5, 8));
    CHECK(f.te.selections()[0] == TextSelection{{2, 7}, {3, 11}});
    f.touch(A::Up, mid(5, 8));
    f.touch(A::Up, mid(8, 2), 2);
    CHECK(handlesShown(f.win));
}

TEST_CASE("a window at rest with a text edit selection shown has no timer") {
    Fix f;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    REQUIRE(handlesShown(f.win));
    f.ctx.update(5);  // the hold's timer is gone and the handles stay
    CHECK(handlesShown(f.win));
    // The caret blink aside (it runs while focused): the next timer is the blink's.
    const std::optional<double> next = f.ctx.timeUntilNextTimer();
    CHECK((!next || *next <= wb::TextEdit::kCaretBlinkSeconds + 1e-9));
    f.tap(mid(5, 3));
    REQUIRE(caretHandleShown(f.win));
    f.ctx.update(wb::detail::TouchSelection::kCaretHandleSeconds + 0.01);
    REQUIRE_FALSE(caretHandleShown(f.win));
    f.other.focus();
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("a text field in a scroll area: the bar hides while the area pans from outside and returns") {
    // A 200 x 200 ScrollArea holding the field and a 400-high block (the bar shows below the
    // field, at the window's top: the presses below go well under it).
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    platform.clipboard = "x";
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 200};
    sa.layout().crossAlign = wb::Align::Start;
    wb::TextField& tf = sa.add<wb::TextField>("hello world");
    tf.layout().crossAlign = wb::Align::Start;
    sa.add<wb::Widget>().layout().preferred.h = 400;
    ctx.update(0);
    auto ptr = [&](A a, wb::Vec2 p, std::uint64_t id = 1, double dt = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
        ctx.update(dt);
    };
    const float y = tf.bounds().center().y;
    const float x = tf.bounds().x + 8 + 8.4f * 1.5f;
    ptr(A::Down, {x, y});
    ctx.update(0.6);
    ptr(A::Up, {x, y});
    REQUIRE(tf.selectedText() == "hello");
    REQUIRE(openBar(win));
    REQUIRE(openBar(win)->bounds().y + openBar(win)->bounds().h < 120);  // the presses below miss it
    REQUIRE(handlesShown(win));
    SUBCASE("a pan from below the field: the selection stays, the bar returns after the fling") {
        const float knobY = openHandle(win, SelectionHandle::Kind::End)->knobRect().y;
        float py = 180;
        ptr(A::Down, {100, py}, 2, 0.01);
        for (int i = 0; i < 4; ++i) {
            py -= 3;  // 12 in all: the field's row stays in view
            ptr(A::Move, {100, py}, 2, 0.01);
        }
        const float scrolled = sa.scrollOffset().y;
        CHECK(scrolled > 0);
        CHECK_FALSE(openBar(win));
        // The handles came back with the pan and follow the field.
        REQUIRE(handlesShown(win));
        CHECK(openHandle(win, SelectionHandle::Kind::End)->knobRect().y == doctest::Approx(knobY - scrolled));
        CHECK(tf.selectedText() == "hello");
        ptr(A::Up, {100, py}, 2, 0.01);
        CHECK_FALSE(openBar(win));
        for (int i = 0; i < 40 && sa.flinging(); ++i) ctx.update(0.1);
        REQUIRE_FALSE(sa.flinging());
        ctx.update(0);
        CHECK(tf.selectedText() == "hello");
        // Back at rest (the field scrolled out of view: its handles hidden, the bar clamped).
        sa.setScrollOffset({0, 0});
        ctx.update(0);
        CHECK(openBar(win));
        CHECK(handlesShown(win));
    }
    SUBCASE("a tap below the field hides everything") {
        ptr(A::Down, {100, 180}, 2);
        CHECK(nothingShown(win));
        ptr(A::Up, {100, 180}, 2);
        CHECK(nothingShown(win));
        // A later pan brings nothing back.
        ptr(A::Down, {100, 180}, 2, 0.01);
        ptr(A::Move, {100, 150}, 2, 0.01);
        ptr(A::Move, {100, 130}, 2, 0.01);
        CHECK(sa.scrollOffset().y > 0);
        ptr(A::Up, {100, 130}, 2, 0.01);
        for (int i = 0; i < 40 && sa.flinging(); ++i) ctx.update(0.1);
        CHECK(nothingShown(win));
    }
    SUBCASE("a tap outside the scroll area hides everything") {
        ptr(A::Down, {250, 250}, 2);
        ptr(A::Up, {250, 250}, 2);
        CHECK(nothingShown(win));
    }
}

TEST_CASE("a hold on a marker column reports a secondary gutter press") {
    Fix f;
    f.te.addGutter("marks", 20);
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    struct Press {
        std::string id;
        std::size_t line;
        int button;
        PointerType type;
    };
    std::vector<Press> presses;
    f.te.gutterPressed.connect([&](std::string_view id, std::size_t line, const wb::PointerEvent& e) {
        presses.push_back({std::string(id), line, e.button, e.type});
    });
    f.te.setSelection({{4, 2}, {4, 2}});
    f.ctx.update(0);
    const int before = f.selectionChanges;
    const wb::Vec2 p{kX + 10, kY + 2.5f * kLine};  // the marker column (first by order)
    f.hold(p);
    REQUIRE(presses.size() == 1);
    CHECK(presses[0].id == "marks");
    CHECK(presses[0].line == 2);
    CHECK(presses[0].button == 2);
    CHECK(presses[0].type == PointerType::Touch);
    CHECK(f.te.selections()[0] == TextSelection{{4, 2}, {4, 2}});
    CHECK(f.selectionChanges == before);
    CHECK(nothingShown(f.win));
    f.touch(A::Up, p);
    CHECK(presses.size() == 1);  // the lift is no tap
    CHECK(nothingShown(f.win));
}

TEST_CASE("a hold on the line numbers selects the line with its break") {
    Fix f;
    f.te.setLineNumbers(true);
    f.ctx.update(0);
    int pressesSeen = 0;
    f.te.gutterPressed.connect([&](std::string_view, std::size_t, const wb::PointerEvent&) { ++pressesSeen; });
    const wb::Vec2 p{kX + 4, kY + 2.5f * kLine};
    f.hold(p);
    CHECK(f.te.selections()[0] == TextSelection{{2, 0}, {3, 0}});
    CHECK(handlesShown(f.win));
    CHECK(openBar(f.win));
    CHECK(pressesSeen == 0);
    f.touch(A::Up, p);
    CHECK(f.te.selections()[0] == TextSelection{{2, 0}, {3, 0}});
    CHECK(handlesShown(f.win));
}

namespace {
// Counts clipboard reads: the context menu's Paste check must not read the text (on iOS 16 and
// later a read shows the system paste prompt).
struct CountingClipboard : wb::test::FakePlatform {
    int reads = 0;
    std::string clipboardText() override {
        ++reads;
        return FakePlatform::clipboardText();
    }
};
const wb::MenuItem* findItem(const wb::Widget& w, std::string_view text) {
    if (const auto* item = dynamic_cast<const wb::MenuItem*>(&w); item && item->text() == text) return item;
    const auto kids = w.children();
    for (const auto& c : kids)
        if (const wb::MenuItem* found = findItem(*c, text)) return found;
    return nullptr;
}
}  // namespace

TEST_CASE("the text edit's context menu enables paste without reading the clipboard") {
    CountingClipboard platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::TextEdit& te = win.root().add<wb::TextEdit>();
    ctx.setPlatform(&platform);
    platform.clipboard = "x";
    te.setText("hello world");
    ctx.update(0);
    const wb::Vec2 p = te.bounds().center();
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, p, 2, 0});
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, p, 2, 0});
    ctx.update(0);
    REQUIRE(te.contextMenu());
    REQUIRE(te.contextMenu()->isOpen());
    const wb::MenuItem* paste = findItem(*te.contextMenu(), "Paste");
    REQUIRE(paste);
    CHECK(paste->enabled());
    CHECK(platform.reads == 0);
    ctx.setPlatform(nullptr);
}

TEST_CASE("the bar follows a subclass's own edit actions in a TextEdit") {
    struct Mine : wb::TextEdit {
        using wb::TextEdit::TextEdit;
        std::vector<wb::EditAction> done;
        bool pastes = true;
        WB_TEST_NOINLINE bool canPerformEditAction(wb::EditAction a) const override {
            return (a != wb::EditAction::Paste || pastes) && wb::TextEdit::canPerformEditAction(a);
        }
        WB_TEST_NOINLINE bool performEditAction(wb::EditAction a) override {
            done.push_back(a);
            return wb::TextEdit::performEditAction(a);
        }
    };
    Fix f;
    Mine& m = f.canvas.add<Mine>();
    m.setText(lines(40));
    place(m, {0, kTop, 400, 200});
    f.te.setVisible(false);
    f.ctx.update(0);
    m.pastes = false;
    f.hold(mid(2, 8));
    f.touch(A::Up, mid(2, 8));
    REQUIRE(!m.selectedText().empty());
    CHECK(labels(f.win) == std::vector<std::string_view>{"Cut", "Copy", "Select All", "More"});
    f.tapItem("Copy");
    CHECK(f.platform.clipboard == m.selectedText());
    CHECK(handlesShown(f.win));
    f.ctx.update(1);
    f.hold(mid(3, 8));
    f.touch(A::Up, mid(3, 8));
    f.tapItem("Select All");
    CHECK(m.selectedText() == m.text());
    CHECK(openHandle(f.win, SelectionHandle::Kind::Start));  // the other end is out of view
    CHECK(m.done == std::vector{wb::EditAction::Copy, wb::EditAction::SelectAll});
}

TEST_CASE("a touch hold's drag that loses its finger brings the bar back in the layout, and asks nothing before") {
    Fix f;
    auto& te = f.canvas.add<AskedEdit>();
    te.setText(lines(40));
    place(te, {0, kTop, 400, 200});
    f.ctx.update(0);
    f.hold(mid(1, 1));
    f.touch(A::Move, mid(1, 9));
    REQUIRE_FALSE(te.selections()[0].empty());
    REQUIRE(openBar(f.win) == nullptr);  // it hides while the finger drags
    te.asked = 0;
    auto& dialog = f.win.overlay().add<wb::Dialog>("D");
    const auto owner = std::make_shared<int>(1);
    SUBCASE("a system dialog") {
        wb::detail::InputBlockHook::block(f.win, owner);
        CHECK(te.asked == 0);
        wb::detail::InputBlockHook::release(f.win, owner.get());
        f.ctx.update(0);
        CHECK(te.asked > 0);
        CHECK(openBar(f.win) != nullptr);
    }
    SUBCASE("a modal, which takes the focus too") {
        dialog.open();
        CHECK(te.asked == 0);
        f.ctx.update(0);
        CHECK(openBar(f.win) == nullptr);
        dialog.close(0);
        f.touch(A::Up, mid(1, 9));
        te.focus();
        f.hold(mid(2, 1));
        f.touch(A::Up, mid(2, 1));
        CHECK(openBar(f.win) != nullptr);  // no drag is left over
    }
    SUBCASE("another finger drags before the layout") {
        wb::detail::InputBlockHook::block(f.win, owner);
        wb::detail::InputBlockHook::release(f.win, owner.get());
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Touch, mid(1, 9), 0, 1});
        f.hold(mid(2, 1), 2);
        f.touch(A::Move, mid(2, 9), 2);
        CHECK(openBar(f.win) == nullptr);
        f.touch(A::Up, mid(2, 9), 2);
        CHECK(openBar(f.win) != nullptr);
    }
}
