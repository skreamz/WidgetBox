// Text drag and drop for TextField and TextEdit (gap 47): dragging a selection out, dropping text
// in through the edit gate, and the session rules they follow.
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/input_filter.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4. A field's padding is
// {8, 6, 8, 6}, so its text box starts 8 right of its bounds.

namespace {

using A = wb::PointerAction;
using wb::DropAction;
using wb::Key;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;

constexpr float kCell = 8.4f;

wb::Modifiers ctrl() { return {.ctrl = true}; }

// Two fields and an editor in a Column, and a plain widget below them that can be made a drop
// target.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{500, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& a = col.add<wb::TextField>();
    wb::TextField& b = col.add<wb::TextField>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    wb::Widget& plain = col.add<wb::Widget>();
    std::vector<std::string> aChanges, bChanges;
    int aRejected = 0, bRejected = 0, teEdits = 0, teRejected = 0;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
        a.layout().crossAlign = wb::Align::Start;
        b.layout().crossAlign = wb::Align::Start;
        te.layout().preferred = wb::Size{400, 120};
        plain.layout().preferred = wb::Size{400, 40};
        a.onChange([this](const std::string& s) { aChanges.push_back(s); });
        b.onChange([this](const std::string& s) { bChanges.push_back(s); });
        a.rejected.connect([this] { ++aRejected; });
        b.rejected.connect([this] { ++bRejected; });
        te.onEdited([this] { ++teEdits; });
        te.rejected.connect([this] { ++teRejected; });
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    // Each press comes a second after the last, so none counts as a double click.
    void ptr(A act, wb::Vec2 p, wb::Modifiers m = {}, PointerType t = PointerType::Mouse) {
        if (act == A::Down) ctx.update(1);
        ctx.queueEvent(win.id(), wb::PointerEvent{act, t, p, 0, 0, 0, m});
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    // The middle of the cluster after stop i of a field.
    static wb::Vec2 mid(const wb::TextField& f, std::size_t i) {
        return {f.bounds().x + 8 + kCell * static_cast<float>(i) + kCell / 2, f.bounds().center().y};
    }
    // Exactly at stop i of a field.
    static wb::Vec2 stop(const wb::TextField& f, std::size_t i) {
        return {f.bounds().x + 8 + kCell * static_cast<float>(i) + 0.5f, f.bounds().center().y};
    }
    wb::Vec2 stop(TextPosition p) const {
        const std::optional<wb::Rect> r = te.rectAt(p);
        REQUIRE(r);
        return {r->x + 0.5f, r->y + r->h / 2};
    }
    wb::Vec2 mid(TextPosition p) const {
        const std::optional<wb::Rect> r = te.rectAt(p);
        REQUIRE(r);
        return {r->x + kCell / 2, r->y + r->h / 2};
    }
    // Presses at `from`, moves past the drag threshold and on to `to`.
    void dragTo(wb::Vec2 from, wb::Vec2 to, wb::Modifiers m = {}) {
        ptr(A::Down, from, m);
        ptr(A::Move, from + wb::Vec2{0, 6}, m);
        ptr(A::Move, to, m);
    }
    void dragDrop(wb::Vec2 from, wb::Vec2 to, wb::Modifiers m = {}) {
        dragTo(from, to, m);
        ptr(A::Up, to, m);
    }
};

}  // namespace

TEST_CASE("text drag: a move within a TextField is one undo step that restores both ends") {
    Fixture f;
    f.a.setText("hello world");
    f.a.focus();
    f.a.setSelection(0, 5);
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.a, 2), Fixture::stop(f.a, 11));
    REQUIRE(f.ctx.dragActive());
    // The drop caret shows at the hit position; the real selection stays until the drop.
    CHECK(f.a.dropCaret() == std::optional<std::size_t>{11});
    CHECK(f.a.anchor() == 0);
    CHECK(f.a.caret() == 5);
    f.ptr(A::Up, Fixture::stop(f.a, 11));
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.a.text() == " worldhello");
    CHECK(f.a.caret() == 11);
    CHECK(f.a.anchor() == 11);
    CHECK_FALSE(f.a.dropCaret());
    CHECK(f.aChanges == std::vector<std::string>{" worldhello"});
    f.key(Key::Z, ctrl());
    CHECK(f.a.text() == "hello world");
    CHECK(f.a.anchor() == 0);
    CHECK(f.a.caret() == 5);
    // Backwards: "world" to the start.
    f.a.setSelection(6, 11);
    f.dragDrop(Fixture::mid(f.a, 8), Fixture::stop(f.a, 0));
    CHECK(f.a.text() == "worldhello ");
    CHECK(f.a.caret() == 5);
    f.key(Key::Z, ctrl());
    CHECK(f.a.text() == "hello world");
    CHECK(f.a.anchor() == 6);
    CHECK(f.a.caret() == 11);
}

TEST_CASE("text drag: a move within a TextEdit is one undo step that restores both ends") {
    Fixture f;
    f.te.setText("one two\nthree");
    f.te.focus();
    f.te.setSelection({{0, 0}, {0, 4}});
    f.ctx.update(0);
    f.teEdits = 0;
    f.dragTo(f.mid({0, 1}), f.stop({1, 5}));
    REQUIRE(f.ctx.dragActive());
    CHECK(f.te.dropCaret() == std::optional<TextPosition>{TextPosition{1, 5}});
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 0}, {0, 4}}});
    f.ptr(A::Up, f.stop({1, 5}));
    CHECK(f.te.text() == "two\nthreeone ");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{1, 9}, {1, 9}}});
    CHECK_FALSE(f.te.dropCaret());
    CHECK(f.teEdits == 1);
    f.te.undo();
    CHECK(f.te.text() == "one two\nthree");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 0}, {0, 4}}});
    // Backwards, within one line.
    f.te.setSelection({{0, 4}, {0, 7}});
    f.ctx.update(0);
    f.dragDrop(f.mid({0, 5}), f.stop({0, 0}));
    CHECK(f.te.text() == "twoone \nthree");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 3}, {0, 3}}});
    f.te.undo();
    CHECK(f.te.text() == "one two\nthree");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 4}, {0, 7}}});
}

TEST_CASE("text drag: between widgets it copies, and Ctrl copies within one") {
    Fixture f;
    f.a.setText("abc def");
    f.b.setText("xyz");
    f.a.focus();
    f.a.setSelection(0, 3);
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.a, 1), Fixture::stop(f.b, 3));
    CHECK(f.b.dropCaret() == std::optional<std::size_t>{3});
    CHECK_FALSE(f.a.dropCaret());
    f.ptr(A::Up, Fixture::stop(f.b, 3));
    CHECK(f.b.text() == "xyzabc");
    CHECK(f.a.text() == "abc def");  // a copy: the source keeps its text
    CHECK(f.aChanges.empty());
    CHECK(f.b.hasFocus());  // the target takes focus, with its caret after the drop
    CHECK(f.b.caret() == 6);
    f.key(Key::Z, ctrl());
    CHECK(f.b.text() == "xyz");

    // Into the editor, from a field.
    f.a.focus();
    f.a.setSelection(4, 7);
    f.ctx.update(0);
    f.te.setText("12");
    f.dragDrop(Fixture::mid(f.a, 5), f.stop({0, 1}));
    CHECK(f.te.text() == "1def2");
    CHECK(f.a.text() == "abc def");
    // From the editor into a field: line breaks become spaces there.
    f.te.setText("p\nq");
    f.te.focus();
    f.te.setSelection({{0, 0}, {1, 1}});
    f.ctx.update(0);
    f.b.setText("");
    f.dragDrop(f.mid({0, 0}), Fixture::stop(f.b, 0));
    CHECK(f.b.text() == "p q");
    CHECK(f.te.text() == "p\nq");

    // Ctrl within one field copies.
    f.a.focus();
    f.a.setSelection(0, 3);
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), Fixture::stop(f.a, 7), ctrl());
    CHECK(f.a.text() == "abc defabc");
}

TEST_CASE("text drag: a field whose text a drag moved out commits without the focus") {
    Fixture f;
    std::vector<std::string> commits;
    auto& n = f.col.add<wb::NumberField>(1234);
    f.ctx.update(0);
    f.b.onCommit([&](const std::string& s) { commits.push_back("b:" + s); });
    n.onCommit([&](const std::string& s) { commits.push_back("n:" + s); });
    f.plain.setDropHandler({.over = [](const wb::DragEvent&) { return DropAction::Move; },
                            .drop =
                                [&](const wb::DragEvent&, DropAction) {
                                    f.win.clearFocus();
                                    return true;
                                }});
    SUBCASE("TextField") {
        f.b.setText("hello world");
        f.b.focus();
        f.b.setSelection(0, 6);
        f.ctx.update(0);
        f.dragDrop(Fixture::mid(f.b, 1), f.plain.bounds().center());
        CHECK(f.b.text() == "world");
        CHECK(commits == std::vector<std::string>{"b:world"});
    }
    SUBCASE("NumberField") {
        n.focus();
        n.setSelection(0, 2);
        f.ctx.update(0);
        f.dragDrop(Fixture::mid(n, 1), f.plain.bounds().center());
        CHECK(n.value() == 34);
        CHECK(commits == std::vector<std::string>{"n:34"});
    }
}

TEST_CASE("text drag: the source deletes its selection after a Move to another widget, as one undo step") {
    Fixture f;
    std::vector<std::uint8_t> allowed;
    std::vector<std::string> got;
    f.plain.setDropHandler({.over = [&](const wb::DragEvent& e) {
                                allowed.push_back(e.allowed);
                                return wb::allowsAction(e.allowed, DropAction::Move) ? DropAction::Move
                                                                                    : DropAction::Ignore;
                            },
                            .drop =
                                [&](const wb::DragEvent& e, DropAction) {
                                    got.emplace_back(e.data.text(wb::kTextFormat).value_or(""));
                                    return true;
                                }});
    f.a.setText("hello world");
    f.a.focus();
    f.a.setSelection(0, 6);
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), f.plain.bounds().center());
    REQUIRE(got == std::vector<std::string>{"hello "});
    CHECK(allowed.back() == (DropAction::Copy | DropAction::Move));
    CHECK(f.a.text() == "world");
    CHECK(f.aChanges == std::vector<std::string>{"world"});
    f.key(Key::Z, ctrl());
    CHECK(f.a.text() == "hello world");
    CHECK(f.a.anchor() == 0);
    CHECK(f.a.caret() == 6);

    // The editor too.
    f.te.setText("alpha beta");
    f.te.focus();
    f.te.setSelection({{0, 6}, {0, 10}});
    f.ctx.update(0);
    f.teEdits = 0;
    f.dragDrop(f.mid({0, 7}), f.plain.bounds().center());
    CHECK(got.back() == "beta");
    CHECK(f.te.text() == "alpha ");
    CHECK(f.teEdits == 1);
    f.te.undo();
    CHECK(f.te.text() == "alpha beta");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 6}, {0, 10}}});
}

TEST_CASE("text drag: a password field never starts a drag, but takes drops") {
    Fixture f;
    f.a.setText("secret");
    f.a.setPassword(true);
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.a, 2), Fixture::stop(f.b, 0));
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, Fixture::stop(f.b, 0));
    CHECK(f.b.text().empty());
    CHECK(f.a.text() == "secret");
    // The press selected from where it went down, as before.
    CHECK(f.a.anchor() == 2);

    f.b.setText("pw");
    f.b.focus();
    f.b.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.b, 1), Fixture::stop(f.a, 6));
    CHECK(f.a.text() == "secretpw");
}

TEST_CASE("text drag: read-only fields drag out as a copy only and refuse drops") {
    Fixture f;
    std::vector<std::uint8_t> allowed;
    f.plain.setDropHandler({.over = [&](const wb::DragEvent& e) {
        allowed.push_back(e.allowed);
        return DropAction::Ignore;
    }});
    f.a.setText("fixed");
    f.a.setReadOnly(true);
    f.a.focus();
    f.a.setSelection(0, 5);
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.a, 1), f.plain.bounds().center());
    REQUIRE(f.ctx.dragActive());
    REQUIRE_FALSE(allowed.empty());
    CHECK(allowed.back() == static_cast<std::uint8_t>(DropAction::Copy));
    f.ptr(A::Move, Fixture::stop(f.b, 0));
    f.ptr(A::Up, Fixture::stop(f.b, 0));
    CHECK(f.b.text() == "fixed");
    CHECK(f.a.text() == "fixed");

    // Dropping onto the read-only field: refused (dragOver answers nothing, no caret shows).
    f.b.focus();
    f.b.selectAll();
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.b, 1), Fixture::stop(f.a, 2));
    CHECK_FALSE(f.a.dropCaret());
    f.ptr(A::Up, Fixture::stop(f.a, 2));
    CHECK(f.a.text() == "fixed");
    CHECK(f.b.text() == "fixed");

    // A read-only or disabled editor refuses too.
    f.te.setText("ro");
    f.te.setReadOnly(true);
    f.b.focus();
    f.b.selectAll();
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.b, 1), f.stop({0, 1}));
    CHECK_FALSE(f.te.dropCaret());
    f.ptr(A::Up, f.stop({0, 1}));
    CHECK(f.te.text() == "ro");
    f.te.setReadOnly(false);
    f.te.setEnabled(false);
    f.ctx.update(0);
    f.b.focus();
    f.b.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.b, 1), f.stop({0, 1}));
    CHECK(f.te.text() == "ro");
}

TEST_CASE("text drag: a drop the gate refuses or trims (Review Focus 3)") {
    Fixture f;
    f.a.setText("abc");
    const auto dragAll = [&](wb::Vec2 to) {
        f.a.focus();
        f.a.selectAll();
        f.ctx.update(0);
        f.dragDrop(Fixture::mid(f.a, 1), to);
    };

    SUBCASE("a full max-length field refuses it and stays usable") {
        f.b.setText("xyz");
        f.b.setMaxLength(3);
        dragAll(Fixture::stop(f.b, 3));
        CHECK(f.b.text() == "xyz");
        CHECK(f.bChanges.empty());
        CHECK(f.bRejected == 1);
        CHECK(f.a.text() == "abc");
        CHECK(f.aChanges.empty());
        // Still usable: delete one, type one.
        f.b.focus();
        f.b.setSelection(3, 3);
        f.ctx.update(0);
        f.key(Key::Backspace);
        f.type("q");
        CHECK(f.b.text() == "xyq");
    }
    SUBCASE("a max length trims it, as one undo step") {
        f.b.setText("xyz");
        f.b.setMaxLength(5);
        dragAll(Fixture::stop(f.b, 3));
        CHECK(f.b.text() == "xyzab");
        CHECK(f.bRejected == 1);
        CHECK(f.bChanges == std::vector<std::string>{"xyzab"});
        f.key(Key::Z, ctrl());
        CHECK(f.b.text() == "xyz");
    }
    SUBCASE("a filter that drops every character refuses it") {
        f.b.setText("12");
        f.b.setInputFilter(wb::InputFilter::digits());
        dragAll(Fixture::stop(f.b, 1));
        CHECK(f.b.text() == "12");
        CHECK(f.bRejected == 1);
        CHECK(f.b.caret() == 2);  // the selection stays too
        f.b.focus();
        f.b.setSelection(2, 2);
        f.type("3");
        CHECK(f.b.text() == "123");
    }
    SUBCASE("a drop onto its own selection, or at its edges, does nothing") {
        f.a.setText("hello world");
        for (std::size_t at : {std::size_t{0}, std::size_t{2}, std::size_t{5}}) {
            f.a.focus();
            f.a.setSelection(0, 5);
            f.ctx.update(0);
            f.dragDrop(Fixture::mid(f.a, 1), Fixture::stop(f.a, at));
            CHECK(f.a.text() == "hello world");
        }
        CHECK(f.aChanges.empty());
        CHECK(f.aRejected == 0);
        f.key(Key::Z, ctrl());  // nothing to undo
        CHECK(f.a.text() == "hello world");
        f.type("!");
        CHECK(f.aChanges.size() == 1);
    }
    SUBCASE("the editor: a full max length refuses, and a smaller room trims") {
        f.te.setText("12345");
        f.te.setMaxLength(5);
        dragAll(f.stop({0, 5}));
        CHECK(f.te.text() == "12345");
        CHECK(f.teRejected == 1);
        CHECK(f.teEdits == 0);
        f.te.setMaxLength(7);
        dragAll(f.stop({0, 5}));
        CHECK(f.te.text() == "12345ab");
        CHECK(f.teRejected == 2);
        f.te.undo();
        CHECK(f.te.text() == "12345");
    }
    SUBCASE("a move within a field the filter would trim is refused") {
        f.a.setText("ab12");
        f.a.setInputFilter(wb::InputFilter::digits());
        f.a.focus();
        f.a.setSelection(1, 3);  // "b1"
        f.ctx.update(0);
        f.dragDrop(Fixture::mid(f.a, 1), Fixture::stop(f.a, 4));
        CHECK(f.a.text() == "ab12");
        CHECK(f.aRejected == 1);
        CHECK(f.aChanges.empty());
    }
}

TEST_CASE("text drag: Escape cancels with no change") {
    Fixture f;
    f.a.setText("hello");
    f.b.setText("xyz");
    f.a.focus();
    f.a.setSelection(0, 5);
    f.ctx.update(0);
    f.dragTo(Fixture::mid(f.a, 1), Fixture::stop(f.b, 1));
    REQUIRE(f.ctx.dragActive());
    CHECK(f.b.dropCaret() == std::optional<std::size_t>{1});
    f.key(Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK_FALSE(f.b.dropCaret());
    f.ptr(A::Up, Fixture::stop(f.b, 1));
    CHECK(f.a.text() == "hello");
    CHECK(f.b.text() == "xyz");
    CHECK(f.a.anchor() == 0);
    CHECK(f.a.caret() == 5);
    CHECK(f.aChanges.empty());
    CHECK(f.bChanges.empty());
}

TEST_CASE("text drag: a click inside the selection without a drag places the caret there") {
    Fixture f;
    f.a.setText("hello world");
    f.a.focus();
    f.a.setSelection(0, 5);
    f.ctx.update(0);
    f.ptr(A::Down, Fixture::stop(f.a, 3));
    CHECK(f.a.anchor() == 0);  // not yet: the press may become a drag
    CHECK(f.a.caret() == 5);
    f.ptr(A::Up, Fixture::stop(f.a, 3));
    CHECK(f.a.anchor() == 3);
    CHECK(f.a.caret() == 3);

    f.te.setText("hello world");
    f.te.focus();
    f.te.setSelection({{0, 0}, {0, 5}});
    f.ctx.update(0);
    f.ptr(A::Down, f.stop({0, 3}));
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 0}, {0, 5}}});
    f.ptr(A::Up, f.stop({0, 3}));
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 3}, {0, 3}}});
    // A press outside the selection selects as before.
    f.te.setSelection({{0, 0}, {0, 5}});
    f.ctx.update(0);
    f.ptr(A::Down, f.stop({0, 7}));
    f.ptr(A::Move, f.stop({0, 9}));
    f.ptr(A::Up, f.stop({0, 9}));
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 7}, {0, 9}}});
}

TEST_CASE("text drag: touch never starts a text drag") {
    Fixture f;
    f.a.setText("hello world");
    f.a.focus();
    f.a.setSelection(0, 5);
    f.ctx.update(0);
    f.ptr(A::Down, Fixture::mid(f.a, 1), {}, PointerType::Touch);
    f.ptr(A::Move, Fixture::mid(f.a, 1) + wb::Vec2{20, 0}, {}, PointerType::Touch);
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, Fixture::mid(f.a, 1) + wb::Vec2{20, 0}, {}, PointerType::Touch);
    CHECK(f.a.text() == "hello world");
}

TEST_CASE("text drag: a multi-caret editor drags its primary selection and a drop leaves one caret") {
    Fixture f;
    f.te.setText("aa bb cc");
    f.te.focus();
    f.te.setSelections({{{0, 0}, {0, 2}}, {{0, 3}, {0, 5}}}, 1);
    f.ctx.update(0);
    f.b.setText("");
    f.dragDrop(f.mid({0, 3}), Fixture::stop(f.b, 0));
    CHECK(f.b.text() == "bb");
    // Dropping into a multi-caret editor collapses it to one caret after the dropped text.
    f.te.setSelections({{{0, 0}, {0, 0}}, {{0, 8}, {0, 8}}}, 0);
    f.ctx.update(0);
    f.b.focus();
    f.b.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.b, 1), f.stop({0, 3}));
    CHECK(f.te.text() == "aa bbbb cc");
    CHECK(f.te.selections() == std::vector<TextSelection>{{{0, 5}, {0, 5}}});
}

TEST_CASE("text drag: setDropEnabled(false) and a drop handler take precedence") {
    Fixture f;
    f.a.setText("abc");
    f.b.setDropEnabled(false);
    CHECK_FALSE(f.b.dropEnabled());
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), Fixture::stop(f.b, 0));
    CHECK(f.b.text().empty());
    f.b.setDropEnabled(true);
    // A DropHandler the app set wins over the text drop.
    int handled = 0;
    f.b.setDropHandler({.over = [](const wb::DragEvent&) { return DropAction::Copy; },
                        .drop =
                            [&](const wb::DragEvent&, DropAction) {
                                ++handled;
                                return true;
                            }});
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), Fixture::stop(f.b, 0));
    CHECK(handled == 1);
    CHECK(f.b.text().empty());
    f.te.setDropEnabled(false);
    CHECK_FALSE(f.te.dropEnabled());
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), f.stop({0, 0}));
    CHECK(f.te.text().empty());
}

TEST_CASE("text drag: text dropped from another app goes through the same gate") {
    Fixture f;
    f.b.setText("x");
    f.b.setMaxLength(4);
    const wb::Vec2 at = Fixture::stop(f.b, 1);
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Begin, at, {}});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Move, at, {}});
    f.ctx.update(0);
    CHECK(f.b.dropCaret() == std::optional<std::size_t>{1});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, "hello"});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
    f.ctx.update(0);
    CHECK(f.b.text() == "xhel");
    CHECK(f.bRejected == 1);
}

TEST_CASE("text drag: a drop into askText's field runs its filter and max length") {
    Fixture f;
    std::optional<std::string> answer;
    wb::InputOptions options;
    options.maxLength = 4;
    options.filter = wb::InputFilter::digits();
    wb::Dialog& d = wb::askText(
        f.win, "Code", "Code:", "", [&](std::optional<std::string> s) { answer = std::move(s); }, std::move(options));
    f.ctx.update(0);
    REQUIRE(d.isOpen());
    wb::TextField* field = nullptr;
    std::vector<wb::Widget*> stack{&d};
    while (!stack.empty() && !field) {
        wb::Widget* w = stack.back();
        stack.pop_back();
        if (auto* tf = dynamic_cast<wb::TextField*>(w)) field = tf;
        for (const auto& c : w->children()) stack.push_back(c.get());
    }
    REQUIRE(field);
    const wb::Vec2 at = field->bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Begin, at, {}});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Move, at, {}});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, "12ab345"});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
    f.ctx.update(0);
    CHECK(field->text() == "1234");
    f.key(Key::Enter);
    CHECK(answer == std::optional<std::string>{"1234"});
}

TEST_CASE("text drag: an item-view drag over a field reaches its container, and an app format too") {
    Fixture f;
    auto& list = f.col.add<wb::ListView>();
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"Row 0", "Row 1"}))
        .setRowHeight(20)
        .setDragEnabled(true);
    list.layout().preferred = wb::Size{400, 40};
    auto& box = f.col.add<wb::Panel>();
    auto& field = box.add<wb::TextField>();
    int drops = 0;
    box.setDropHandler({.over = [](const wb::DragEvent& e) {
                            return e.data.has(wb::kItemsFormat) || e.data.has("app/asset") ? DropAction::Copy
                                                                                            : DropAction::Ignore;
                        },
                        .drop =
                            [&](const wb::DragEvent&, DropAction) {
                                ++drops;
                                return true;
                            }});
    f.ctx.update(0);
    const wb::Rect row = list.itemRect(0);
    const wb::Vec2 from{row.x + 30, row.y + row.h / 2};
    f.dragTo(from, field.bounds().center());
    REQUIRE(f.ctx.dragActive());
    CHECK_FALSE(field.dropCaret());
    f.ptr(A::Up, field.bounds().center());
    CHECK(drops == 1);
    CHECK(field.text().empty());

    // An app drag with a format of its own (and text beside it) goes to the container too.
    f.plain.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText("app/asset", "/a.png");
        d.setText(std::string(wb::kTextFormat), "a.png");
        return true;
    });
    const wb::Vec2 p = f.plain.bounds().center();
    f.dragDrop(p, field.bounds().center());
    CHECK(drops == 2);
    CHECK(field.text().empty());
}

TEST_CASE("text drag: a DropHandler on the field alone answers") {
    Fixture f;
    int asks = 0;
    f.b.setDropHandler({.over = [&](const wb::DragEvent&) {
        ++asks;
        return DropAction::Ignore;
    }});
    const wb::Vec2 at = Fixture::stop(f.b, 0);
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Begin, at, {}});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Move, at, {}});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Text, at, "hello"});
    f.ctx.queueEvent(f.win.id(), wb::OsDropEvent{wb::OsDropAction::Complete, at, {}});
    f.ctx.update(0);
    CHECK(asks > 0);
    CHECK_FALSE(f.b.dropCaret());
    CHECK(f.b.text().empty());
    // An in-app text drag too.
    f.a.setText("abc");
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 1), at);
    CHECK(f.b.text().empty());
    CHECK(f.a.text() == "abc");
}

TEST_CASE("text drag: a press past a line's end is not on the selection") {
    Fixture f;
    f.te.setText("ab\ncd");
    f.te.focus();
    f.te.setSelection({{0, 0}, {0, 2}});
    f.ctx.update(0);
    const wb::Vec2 past = f.stop({0, 2}) + wb::Vec2{60, 0};
    f.ptr(A::Down, past);
    f.ptr(A::Move, past + wb::Vec2{0, 20});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, past + wb::Vec2{0, 20});
    // With the line break selected, the space past the text is on it.
    f.te.setSelection({{0, 0}, {1, 1}});
    f.ctx.update(0);
    f.dragTo(past, Fixture::stop(f.b, 0));
    CHECK(f.ctx.dragActive());
    f.key(Key::Escape);
}

TEST_CASE("text drag: undo of a drop into a field restores its selection") {
    Fixture f;
    f.b.setText("hello");
    f.b.focus();
    f.b.setSelection(1, 3);
    f.a.setText("X");
    f.a.focus();
    f.a.selectAll();
    f.ctx.update(0);
    f.dragDrop(Fixture::mid(f.a, 0), Fixture::stop(f.b, 5));
    CHECK(f.b.text() == "helloX");
    f.key(Key::Z, ctrl());
    CHECK(f.b.text() == "hello");
    CHECK(f.b.anchor() == 1);
    CHECK(f.b.caret() == 3);
}
