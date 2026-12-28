// Touch holds and touch selection in steady state (Layer 4b): the window's hold, the shared
// controller, its handles and edit bar allocate nothing once the overlay widgets exist. 3a's
// convention: the whole scripted cycle runs once as warm-up (the first show creates the overlay
// widgets; vectors reach their peak), then the second, identical cycle is counted.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// Both text widgets have padding {8, 6, 8, 6}.

namespace {

using A = wb::PointerAction;
using wb::PointerType;
using wb::detail::EditBar;
using wb::detail::SelectionHandle;

constexpr double kFrame = 1.0 / 60;
constexpr float kCell = 8.4f;
constexpr float kLine = 16.8f;
// Longer than any small-string buffer (libstdc++ 15, libc++ 22, MSVC 15): copying it allocates.
constexpr std::string_view kWord = "supercalifragilisticexpialidocious";

// FakePlatform without its call logs (they grow without bound, which is the test double's cost,
// not the library's). The clipboard stays: reading it is what the edit bar does at each show.
struct QuietPlatform final : wb::test::FakePlatform {
    void setTextInput(wb::WindowId, const std::optional<wb::TextInputOptions>&) override {}
    void setTextInputArea(wb::WindowId, const wb::TextInputArea&) override {}
    void clearComposition(wb::WindowId) override {}
    bool setPointerCapture(wb::WindowId, bool) override { return false; }
};

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

SelectionHandle* openHandle(wb::Window& win, SelectionHandle::Kind k) {
    const std::span<const std::unique_ptr<wb::Widget>> kids = win.overlay().children();
    for (const auto& c : kids)
        if (auto* h = dynamic_cast<SelectionHandle*>(c.get()); h && h->isOpen() && h->kind() == k) return h;
    return nullptr;
}
EditBar* openBar(wb::Window& win) {
    const std::span<const std::unique_ptr<wb::Widget>> kids = win.overlay().children();
    for (const auto& c : kids)
        if (auto* b = dynamic_cast<EditBar*>(c.get()); b && b->isOpen()) return b;
    return nullptr;
}
bool anythingShown(wb::Window& win) {
    const std::span<const std::unique_ptr<wb::Widget>> kids = win.overlay().children();
    for (const auto& c : kids) {
        auto* p = dynamic_cast<wb::Popup*>(c.get());
        if (p && p->isOpen() && (dynamic_cast<SelectionHandle*>(p) || dynamic_cast<EditBar*>(p))) return true;
    }
    return false;
}

// What one cycle saw: each step counts when it found what it acts on, so the counted cycle is
// shown to do the warm-up's work.
struct Seen {
    int words = 0;       // a hold selected kWord
    int handleDrags = 0;  // a handle found and dragged
    int copies = 0;       // Copy found and tapped, and the clipboard holds kWord
    int hidden = 0;       // a tap elsewhere hid everything
    int caretDrags = 0;   // a caret handle found and dragged
    int caretGone = 0;    // the caret handle hid on its timer
};

// A 400 x 300 window whose Canvas holds a TextField at y 10 ("ab <kWord> cd ef") and a 400 x 180
// TextEdit at y 80 (ten lines "ln <kWord> N"). The clipboard starts with a long string.
struct Rig {
    QuietPlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Canvas& canvas = win.root().add<wb::Canvas>();
    wb::TextField& tf = canvas.add<wb::TextField>("ab supercalifragilisticexpialidocious cd ef");
    wb::TextEdit& te = canvas.add<wb::TextEdit>();
    std::size_t sink = 0;

    static constexpr float kFieldY = 10, kEditY = 80;

    Rig() {
        ctx.setPlatform(&platform);
        platform.clipboard = "a clipboard string longer than any small buffer";
        std::string text;
        for (int i = 0; i < 10; ++i) {
            if (i) text += '\n';
            text += "ln ";
            text += kWord;
            text += ' ';
            text += std::to_string(i);
        }
        te.setText(text);
        place(tf, {0, kFieldY, 400, 28.8f});
        place(te, {0, kEditY, 400, 180});
        ctx.update(0);
    }

    void frame() {
        ctx.update(kFrame);
        sink += ctx.paintWindow(win).vertices.size();
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }
    void touch(A a, wb::Vec2 p, std::uint64_t id = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
        frame();
    }
    void tap(wb::Vec2 p, std::uint64_t id = 1) {
        touch(A::Down, p, id);
        touch(A::Up, p, id);
    }
    // Held still past longPressSeconds (0.5): 36 frames.
    void hold(wb::Vec2 p) {
        touch(A::Down, p);
        frames(36);
    }
    // A drag of the open handle of kind k by finger 2: out by dx, dy and back, then lifted.
    bool dragHandle(SelectionHandle::Kind k, float dx, float dy) {
        SelectionHandle* h = openHandle(win, k);
        if (!h) return false;
        const wb::Vec2 at = h->knobRect().center();
        touch(A::Down, at, 2);
        for (int i = 1; i <= 4; ++i) touch(A::Move, {at.x + dx * static_cast<float>(i) / 4, at.y + dy * static_cast<float>(i) / 4}, 2);
        for (int i = 3; i >= 0; --i) touch(A::Move, {at.x + dx * static_cast<float>(i) / 4, at.y + dy * static_cast<float>(i) / 4}, 2);
        touch(A::Up, at, 2);
        return true;
    }
    bool tapItem(std::string_view label) {
        EditBar* b = openBar(win);
        if (!b) return false;
        const std::span<const std::string_view> l = b->itemLabels();
        for (std::size_t i = 0; i < l.size(); ++i)
            if (l[i] == label) {
                tap(b->itemRect(i).center(), 3);
                return true;
            }
        return false;
    }

    // The field's text row is y 16 to 32.8; cell k's middle is 8 + 8.4 (k + 0.5).
    static wb::Vec2 fieldCell(float k) { return {8 + kCell * (k + 0.5f), kFieldY + 9}; }
    // The editor's row r, cell k (unscrolled).
    static wb::Vec2 editCell(int r, float k) {
        return {8 + kCell * (k + 0.5f), kEditY + 6 + kLine * (static_cast<float>(r) + 0.5f)};
    }

    // One widget's part of the cycle: a hold on kWord, a drag after it (out to the next word and
    // back), each handle dragged, Copy, a tap elsewhere, a tap placing the caret and a drag of
    // the caret handle.
    void selectionSteps(Seen& seen, wb::Vec2 wordAt, wb::Vec2 nextWordAt, wb::Vec2 caretAt,
                        bool (*selectedIsWord)(const Rig&)) {
        hold(wordAt);
        if (selectedIsWord(*this)) ++seen.words;
        for (int i = 1; i <= 4; ++i) touch(A::Move, {wordAt.x + (nextWordAt.x - wordAt.x) * static_cast<float>(i) / 4, nextWordAt.y});
        for (int i = 3; i >= 0; --i) touch(A::Move, {wordAt.x + (nextWordAt.x - wordAt.x) * static_cast<float>(i) / 4, wordAt.y});
        touch(A::Up, wordAt);
        frames(5);
        if (dragHandle(SelectionHandle::Kind::Start, -3 * kCell, 0)) ++seen.handleDrags;
        frames(5);
        if (dragHandle(SelectionHandle::Kind::End, 3 * kCell, 0)) ++seen.handleDrags;
        frames(5);
        if (tapItem("Copy") && platform.clipboard == kWord) ++seen.copies;
        frames(5);
        tap({200, 285});  // the Canvas below both widgets
        frames(5);
        if (!anythingShown(win)) ++seen.hidden;
        tap(caretAt);
        frames(5);
        if (dragHandle(SelectionHandle::Kind::Caret, 4 * kCell, 0)) ++seen.caretDrags;
        frames(5);
    }

    void cycle(Seen& seen) {
        selectionSteps(seen, fieldCell(10), fieldCell(38), fieldCell(1.6f),
                       [](const Rig& r) { return r.tf.selectedText() == kWord; });
        // selections() rather than selectedText(), which returns a string (the word allocates).
        selectionSteps(seen, editCell(2, 10), editCell(2, 38), editCell(5, 1.6f), [](const Rig& r) {
            const wb::TextRange s = r.te.selections()[0].range();
            return r.te.selections().size() == 1 && s.start == wb::TextPosition{2, 3} &&
                   s.end == wb::TextPosition{2, 3 + kWord.size()};
        });
        // Wait out the caret handle's timer.
        frames(static_cast<int>(wb::detail::TouchSelection::kCaretHandleSeconds * 60) + 10);
        if (!anythingShown(win)) ++seen.caretGone;
    }
};

}  // namespace

TEST_CASE("touch selection cycles allocate nothing in steady state") {
    Rig rig;
    Seen warm;
    rig.cycle(warm);  // warm-up: the whole measured script once
    CHECK(warm.words == 2);
    CHECK(warm.handleDrags == 4);
    CHECK(warm.copies == 2);
    CHECK(warm.hidden == 2);
    CHECK(warm.caretDrags == 2);
    CHECK(warm.caretGone == 1);
    Seen counted;
    const std::size_t before = wb::test::allocations();
    rig.cycle(counted);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // The counted cycle did the warm-up's work.
    CHECK(counted.words == 2);
    CHECK(counted.handleDrags == 4);
    CHECK(counted.copies == 2);
    CHECK(counted.hidden == 2);
    CHECK(counted.caretDrags == 2);
    CHECK(counted.caretGone == 1);
}

TEST_CASE("touches on widgets that want no hold arm nothing and allocate nothing") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Widget& panel = win.root().add<wb::Panel>();
    panel.layout().preferred = wb::Size{300, 300};
    std::size_t sink = 0;
    int armed = 0;
    const auto frame = [&] {
        ctx.update(kFrame);
        sink += ctx.paintWindow(win).vertices.size();
    };
    const auto touch = [&](A a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        frame();
        if (ctx.timeUntilNextTimer()) ++armed;
    };
    // 120 frames: taps and holds (a hold is a Down held still for 36 frames).
    const auto script = [&] {
        int n = 0;
        while (n < 120) {
            touch(A::Down, {100, 100});
            touch(A::Up, {100, 100});
            n += 2;
            touch(A::Down, {150, 150});
            for (int i = 0; i < 36; ++i) {
                frame();
                if (ctx.timeUntilNextTimer()) ++armed;
            }
            touch(A::Up, {150, 150});
            n += 38;
        }
    };
    script();  // warm-up
    CHECK(armed == 0);
    const std::size_t before = wb::test::allocations();
    script();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(armed == 0);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
    CHECK(sink > 0);
}

// The edit bar reads its labels from Context::strings at each paint.
TEST_CASE("a translated edit bar painted unchanged allocates nothing") {
    for (const bool translated : {false, true}) {
        CAPTURE(translated);
        Rig rig;
        if (translated) {
            wb::Strings s;
            for (const wb::StringId id : {wb::StringId::EditCut, wb::StringId::EditCopy, wb::StringId::EditPaste})
                REQUIRE_FALSE(s.set(id, "a label that is too long for the small string buffer"));
            rig.ctx.setStrings(std::move(s));
        }
        rig.hold(Rig::fieldCell(10));
        rig.touch(A::Up, Rig::fieldCell(10));
        REQUIRE(openBar(rig.win));
        const auto step = [&] {
            rig.ctx.requestRedraw();
            rig.frame();
        };
        for (int i = 0; i < 120; ++i) step();  // the caret's blink included
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 120; ++i) step();
        const std::size_t after = wb::test::allocations();
        CHECK(after - before == 0);
        CHECK(openBar(rig.win));
    }
}

TEST_CASE("a selection in several boxes painted unchanged allocates nothing") {
    Rig rig;
    rig.tf.setText("ab \u05D0\u05D1\u05D2 12 \u05D3\u05D4 cd supercalifragilisticexpialidocious");
    rig.tf.focus();
    rig.tf.setSelection(1, 11);
    const auto step = [&] {
        rig.ctx.requestRedraw();
        rig.frame();
    };
    for (int i = 0; i < 120; ++i) step();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(rig.sink > 0);
}

TEST_CASE("an editor with mixed directions painted and scrolled allocates nothing once warm") {
    Rig rig;
    std::string line;
    for (int i = 0; i < 60; ++i) line += "ab \u05D0\u05D1\u05D2 12 (\u05D3\u05D4) cd ";
    rig.te.setText(line + "\n" + line);
    // (No decorations: those in view are collected anew for each frame, on any line.)
    rig.te.setSearch("ab", {});
    rig.te.focus();
    rig.te.setSelection({{0, 1}, {1, 200}});
    rig.frames(5);
    // The same places in the warm-up as in the measured frames.
    const auto cycle = [&] {
        for (int i = 0; i < 60; ++i) {
            rig.te.setScrollOffset({static_cast<float>(i) * 37, 0});
            rig.ctx.requestRedraw();
            rig.frame();
        }
    };
    cycle();
    cycle();
    const std::size_t before = wb::test::allocations();
    cycle();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(rig.sink > 0);
}
