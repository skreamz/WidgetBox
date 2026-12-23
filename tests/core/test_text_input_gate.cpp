#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/input_filter.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// The edit gate (max length, input filter, validator) on TextField and TextEdit.

namespace {

using wb::Key;
using wb::TextPosition;
using wb::TextSelection;

constexpr std::string_view kThumb = "\xF0\x9F\x91\x8D";       // U+1F44D
constexpr std::string_view kMedium = "\xF0\x9F\x8F\xBD";      // U+1F3FD, an emoji modifier
constexpr std::string_view kAcute = "\xCC\x81";               // U+0301, a combining mark

wb::Modifiers ctrl() { return {.ctrl = true}; }

// Caret stops at every code point except before an emoji modifier (U+1F3FB..1F3FF) or a
// combining acute accent: those continue the cluster before them, as a shaper's would.
struct ClusterFont : wb::MonoTestFont {
    std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view family, float size,
                                          float scale) override {
        auto all = MonoTestFont::caretStops(s, family, size, scale);
        std::vector<wb::CaretStop> out;
        for (const auto& st : all) {
            const std::string_view rest = s.substr(st.byte);
            const bool modifier = rest.size() >= 4 && rest.substr(0, 3) == "\xF0\x9F\x8F" &&
                                  static_cast<unsigned char>(rest[3]) >= 0xBB &&
                                  static_cast<unsigned char>(rest[3]) <= 0xBF;
            const bool acute = rest.substr(0, 2) == kAcute;
            if (!modifier && !acute) out.push_back(st);
        }
        return out;
    }
};

struct FieldFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& tf = col.add<wb::TextField>();
    wb::Button& other = col.add<wb::Button>("other");
    std::vector<std::string> changes;
    int rejections = 0;

    explicit FieldFixture(std::string text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        ctx.setFontProvider(std::make_unique<ClusterFont>());
        tf.setText(std::move(text));
        tf.onChange([this](const std::string& s) { changes.push_back(s); });
        tf.rejected.connect([this] { ++rejections; });
        ctx.update(0);
        tf.focus();
        tf.setSelection(tf.text().size(), tf.text().size());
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
    void compose(std::string s) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(s), -1, -1});
        ctx.update(0);
    }
    void paste(std::string s) {
        platform.clipboard = std::move(s);
        key(Key::V, ctrl());
    }
};

struct EditFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    int edits = 0;
    int rejections = 0;

    explicit EditFixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        ctx.setFontProvider(std::make_unique<ClusterFont>());
        te.setText(text);
        te.layout().stretch = 1;
        te.onEdited([this] { ++edits; });
        te.rejected.connect([this] { ++rejections; });
        ctx.update(0);
        te.focus();
        te.setSelection({te.document().endPosition(), te.document().endPosition()});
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
    void compose(std::string s) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{std::move(s), -1, -1});
        ctx.update(0);
    }
    void paste(std::string s) {
        platform.clipboard = std::move(s);
        key(Key::V, ctrl());
    }
};

// 0..255, as an app's range validator would check it.
bool byteValue(std::string_view s) {
    if (s.empty()) return true;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
        if (v > 255) return false;
    }
    return true;
}

}  // namespace

// ---- InputFilter -------------------------------------------------------------------------------

TEST_CASE("the ready-made input filters accept their characters") {
    const auto digits = wb::InputFilter::digits();
    CHECK(digits(U'0'));
    CHECK(digits(U'9'));
    CHECK_FALSE(digits(U'a'));
    CHECK_FALSE(digits(U'-'));
    const auto decimal = wb::InputFilter::decimal();
    for (char32_t c : {U'3', U'.', U',', U'-'}) CHECK(decimal(c));
    CHECK_FALSE(decimal(U'e'));
    CHECK_FALSE(decimal(U'+'));
    const auto alnum = wb::InputFilter::alphanumeric();
    for (char32_t c : {U'a', U'Z', U'5'}) CHECK(alnum(c));
    CHECK_FALSE(alnum(U'_'));
    CHECK_FALSE(alnum(U' '));
    const auto hex = wb::InputFilter::hex();
    for (char32_t c : {U'0', U'a', U'F'}) CHECK(hex(c));
    CHECK_FALSE(hex(U'g'));
    const auto noSpace = wb::InputFilter::noWhitespace();
    CHECK(noSpace(U'x'));
    for (char32_t c : {U' ', U'\t', U'\n', char32_t{0xA0}, char32_t{0x3000}, char32_t{0x2028}}) CHECK_FALSE(noSpace(c));
    const auto valid = wb::InputFilter::decimalValidator();
    for (std::string_view s : {"", "-", "1.", ".5", "-12,5", "007"}) CHECK(valid(s));
    for (std::string_view s : {"1.2.3", "1-", "--1", "1,2.3", "a"}) CHECK_FALSE(valid(s));
}

// ---- TextField ---------------------------------------------------------------------------------

TEST_CASE("TextField: typing at the max length does nothing and fires rejected") {
    FieldFixture f("abc");
    f.tf.setMaxLength(4);
    CHECK(f.tf.maxLength() == 4);
    f.type("d");
    CHECK(f.tf.text() == "abcd");
    CHECK(f.rejections == 0);
    f.type("e");
    CHECK(f.tf.text() == "abcd");
    CHECK(f.tf.caret() == 4);
    CHECK(f.rejections == 1);
    CHECK(f.changes.size() == 1);
    f.key(Key::Backspace);  // deletions are never refused
    CHECK(f.tf.text() == "abc");
}

TEST_CASE("TextField: a paste past the max length is cut at a cluster boundary") {
    FieldFixture f("abc");
    f.tf.setMaxLength(4);
    const std::string thumbsUp = std::string(kThumb) + std::string(kMedium);
    f.paste(thumbsUp + "z");
    // The emoji and its modifier are one cluster: they go in together, never split.
    CHECK(f.tf.text() == "abc" + thumbsUp);
    CHECK(f.tf.caret() == f.tf.text().size());
    CHECK(f.rejections == 1);
    CHECK(f.changes.size() == 1);

    FieldFixture g("ab");
    g.tf.setMaxLength(3);
    g.paste("e" + std::string(kAcute) + "x");  // e + combining acute is one cluster
    CHECK(g.tf.text() == "ab" "e" + std::string(kAcute));
    CHECK(g.rejections == 1);
}

TEST_CASE("TextField: a paste no cluster of which fits changes nothing") {
    FieldFixture f("abcd");
    f.tf.setMaxLength(4);
    f.tf.setSelection(1, 2);
    f.paste("xy");  // replacing one cluster by two: "axycd" is five
    CHECK(f.tf.text() == "axcd");
    CHECK(f.rejections == 1);
    f.tf.setMaxLength(3);
    f.tf.setSelection(1, 1);
    f.paste("q");  // already past the limit
    CHECK(f.tf.text() == "axcd");
    CHECK(f.tf.anchor() == 1);
    CHECK(f.tf.caret() == 1);
    CHECK(f.rejections == 2);
}

TEST_CASE("TextField: an IME commit past the max length is cut, and its preedit is not counted") {
    FieldFixture f("ab");
    f.tf.setMaxLength(4);
    f.compose("wxyz");  // the preedit shows past the limit
    CHECK(f.tf.text() == "ab");
    CHECK(f.rejections == 0);
    f.type("wxyz");  // the commit
    CHECK(f.tf.text() == "abwx");
    CHECK(f.rejections == 1);
}

TEST_CASE("TextField: the input filter drops typed characters and the failing part of a paste") {
    FieldFixture f;
    f.tf.setInputFilter(wb::InputFilter::digits());
    f.type("a");
    CHECK(f.tf.text().empty());
    CHECK(f.rejections == 1);
    CHECK(f.changes.empty());
    f.type("5");
    CHECK(f.tf.text() == "5");
    f.paste("1a2b");
    CHECK(f.tf.text() == "512");
    CHECK(f.rejections == 2);  // once for the paste
    CHECK(f.changes.back() == "512");
    // A selection a refused character would replace stays.
    f.tf.setSelection(0, 1);
    f.type("x");
    CHECK(f.tf.text() == "512");
    CHECK(f.tf.anchor() == 0);
    CHECK(f.tf.caret() == 1);
}

TEST_CASE("TextField: a refused edit keeps the text, the selection and the undo history") {
    FieldFixture f;
    f.tf.setValidator(byteValue);
    f.type("2");
    f.type("5");  // one typing run
    CHECK(f.tf.text() == "25");
    f.type("6");  // 256
    CHECK(f.tf.text() == "25");
    CHECK(f.tf.caret() == 2);
    CHECK(f.rejections == 1);
    f.tf.setSelection(0, 1);
    f.paste("9");  // 95: fine
    CHECK(f.tf.text() == "95");
    f.tf.setSelection(0, 1);
    f.paste("x");  // not a number
    CHECK(f.tf.text() == "95");
    CHECK(f.tf.anchor() == 0);
    CHECK(f.tf.caret() == 1);
    CHECK(f.rejections == 2);
    // Undo right after a refusal undoes the last accepted edit (the paste), then the run.
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "25");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text().empty());
    // Redo is never checked again.
    f.tf.setValidator([](std::string_view) { return false; });
    f.key(Key::Z, {.shift = true, .ctrl = true});
    CHECK(f.tf.text() == "25");
}

TEST_CASE("TextField: the validator refuses an IME commit") {
    FieldFixture f("1");
    f.tf.setValidator(byteValue);
    f.compose("999");
    f.type("999");
    CHECK(f.tf.text() == "1");
    CHECK(f.rejections == 1);
    CHECK(f.changes.empty());
}

TEST_CASE("TextField: setText is never limited") {
    FieldFixture f;
    f.tf.setMaxLength(3);
    f.tf.setInputFilter(wb::InputFilter::digits());
    f.tf.setValidator([](std::string_view) { return false; });
    f.tf.setText("abcdef");
    CHECK(f.tf.text() == "abcdef");
    CHECK(f.rejections == 0);
}

namespace {
struct OpenField : wb::TextField {
    using TextField::performAccessibilityAction;
};
}  // namespace

TEST_CASE("TextField: the accessibility SetText goes through the gate") {
    FieldFixture f;
    auto& open = f.col.add<OpenField>();
    open.setText("12");
    open.setMaxLength(3);
    int rejections = 0;
    open.rejected.connect([&] { ++rejections; });
    wb::AccessArgs args;
    args.text = "98765";
    CHECK(open.performAccessibilityAction(wb::AccessAction::SetText, args));
    CHECK(open.text() == "987");
    CHECK(rejections == 1);
}

TEST_CASE("TextField: with no rules set an edit fires no rejected") {
    FieldFixture f;
    f.paste(std::string(500, 'x'));
    CHECK(f.tf.text().size() == 500);
    CHECK(f.rejections == 0);
}

// ---- TextEdit ----------------------------------------------------------------------------------

TEST_CASE("TextEdit: typing at the max length does nothing and fires rejected") {
    EditFixture f("ab");
    f.te.setMaxLength(4);
    CHECK(f.te.maxLength() == 4);
    f.key(Key::Enter);  // a line break counts as one
    CHECK(f.te.text() == "ab\n");
    f.type("c");
    CHECK(f.te.text() == "ab\nc");
    CHECK(f.rejections == 0);
    const int edits = f.edits;
    f.type("d");
    CHECK(f.te.text() == "ab\nc");
    CHECK(f.rejections == 1);
    CHECK(f.edits == edits);
    f.key(Key::Enter);
    CHECK(f.te.text() == "ab\nc");
    CHECK(f.rejections == 2);
    f.key(Key::Backspace);
    CHECK(f.te.text() == "ab\n");
}

TEST_CASE("TextEdit: a paste past the max length is cut at a cluster boundary") {
    EditFixture f("x\nab");
    f.te.setMaxLength(5);  // x, \n, a, b: one more
    const std::string thumbsUp = std::string(kThumb) + std::string(kMedium);
    f.paste(thumbsUp + "z");
    CHECK(f.te.text() == "x\nab" + thumbsUp);
    CHECK(f.te.selections().front().caret == TextPosition{1, 2 + thumbsUp.size()});
    CHECK(f.rejections == 1);
}

TEST_CASE("TextEdit: an IME commit past the max length is cut") {
    EditFixture f("ab");
    f.te.setMaxLength(4);
    f.compose("wxyz");
    CHECK(f.rejections == 0);
    f.type("wxyz");
    CHECK(f.te.text() == "abwx");
    CHECK(f.rejections == 1);
}

TEST_CASE("TextEdit: the input filter drops typed characters and the failing part of a paste") {
    EditFixture f;
    f.te.setInputFilter(wb::InputFilter::hex());
    f.type("g");
    CHECK(f.te.text().empty());
    CHECK(f.rejections == 1);
    f.paste("1g2\n3");
    CHECK(f.te.text() == "123");
    CHECK(f.rejections == 2);
}

TEST_CASE("TextEdit: a refused edit keeps the text, the selections and the undo history") {
    EditFixture f;
    f.te.setValidator(byteValue);
    f.type("2");
    f.type("5");
    CHECK(f.te.text() == "25");
    const std::size_t steps = f.te.document().undoCount();
    f.te.setSelection({{0, 0}, {0, 1}});
    f.type("x");
    CHECK(f.te.text() == "25");
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.selections().front().anchor == TextPosition{0, 0});
    CHECK(f.te.selections().front().caret == TextPosition{0, 1});
    CHECK(f.te.document().undoCount() == steps);
    CHECK(f.rejections == 1);
    // Undo right after the refusal undoes the typing run.
    f.key(Key::Z, ctrl());
    CHECK(f.te.text().empty());
}

TEST_CASE("TextEdit: an edit at several carets is refused as a whole") {
    EditFixture f("ab\ncd");
    f.te.setMaxLength(6);  // a, b, \n, c, d: room for one more, not two
    f.te.setSelections({{{0, 2}, {0, 2}}, {{1, 2}, {1, 2}}}, 1);
    f.type("x");
    CHECK(f.te.text() == "ab\ncd");
    CHECK(f.te.selections().size() == 2);
    CHECK(f.rejections == 1);
    // A filter failing at one caret's piece refuses the whole edit too.
    f.te.setMaxLength(0);
    f.te.setInputFilter(wb::InputFilter::digits());
    f.paste("1\nz");  // one line per caret: "z" fails
    CHECK(f.te.text() == "ab\ncd");
    CHECK(f.rejections == 2);
    f.paste("1\n2");
    CHECK(f.te.text() == "ab1\ncd2");
}

TEST_CASE("TextEdit: the validator sees the whole document and refuses the find bar's Replace All") {
    EditFixture f("one two one");
    std::string seen;
    f.te.setValidator([&](std::string_view s) {
        seen = s;
        return s.size() <= 12;
    });
    f.type("!");
    CHECK(seen == "one two one!");
    CHECK(f.te.text() == "one two one!");
    f.te.setSearch("one", {});
    CHECK(f.te.replaceAll("three") == 0);  // refused: nothing replaced
    CHECK(f.te.text() == "one two one!");
    CHECK(f.rejections == 1);
}

TEST_CASE("TextEdit: applyEdits is checked inside an input event, not by code") {
    EditFixture f("ab");
    f.te.setMaxLength(3);
    f.te.applyEdits({{{{0, 2}, {0, 2}}, "xyz"}}, {}, wb::EditMerge::Never);  // by code
    CHECK(f.te.text() == "abxyz");
    CHECK(f.rejections == 0);
    f.te.setText("ab");
    // Inside an input event it is a structured edit: refused whole, never trimmed.
    f.te.runAsInputEvent([&] { f.te.applyEdits({{{{0, 2}, {0, 2}}, "xyz"}}, {}, wb::EditMerge::Never); });
    CHECK(f.te.text() == "ab");
    CHECK(f.rejections == 1);
    f.te.runAsInputEvent([&] { f.te.applyEdits({{{{0, 2}, {0, 2}}, "x"}}, {}, wb::EditMerge::Never); });
    CHECK(f.te.text() == "abx");
    // Nor filtered: the filter is for typed and pasted text.
    f.te.setMaxLength(0);
    f.te.setInputFilter(wb::InputFilter::digits());
    f.te.runAsInputEvent([&] { f.te.applyEdits({{{{0, 3}, {0, 3}}, "yz"}}, {}, wb::EditMerge::Never); });
    CHECK(f.te.text() == "abxyz");
    CHECK(f.rejections == 1);
}

TEST_CASE("TextEdit: setText is never limited") {
    EditFixture f;
    f.te.setMaxLength(2);
    f.te.setText("abcdef");
    CHECK(f.te.text() == "abcdef");
    f.type("g");
    CHECK(f.te.text() == "abcdef");
    CHECK(f.rejections == 1);
}

// ---- refused edits leave the view alone ---------------------------------------------------------

TEST_CASE("TextField: a refused accessibility SetText keeps the composition and the scroll") {
    FieldFixture f;
    auto& open = f.col.add<OpenField>();
    open.setText(std::string(60, 'a'));  // wider than the field
    f.ctx.update(0);
    open.focus();
    open.setSelection(0, 0);  // scrolled to the start
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"k", -1, -1});
    f.ctx.update(0);
    const float x = open.textInputArea()->cursorX;
    open.setValidator([](std::string_view) { return false; });
    int rejections = 0;
    open.rejected.connect([&] { ++rejections; });
    const std::size_t cleared = f.platform.clearedCompositions.size();
    wb::AccessArgs args;
    args.text = "other";
    CHECK(open.performAccessibilityAction(wb::AccessAction::SetText, args));
    CHECK(rejections == 1);
    CHECK(open.text() == std::string(60, 'a'));
    CHECK(f.platform.clearedCompositions.size() == cleared);  // the composition goes on
    CHECK(open.textInputArea()->cursorX == x);                // not scrolled to the end
    CHECK(open.anchor() == 0);
    CHECK(open.caret() == 0);
}

namespace {
struct OpenEdit : wb::TextEdit {
    using TextEdit::performAccessibilityAction;
};
}  // namespace

TEST_CASE("TextEdit: a refused accessibility SetText selects nothing") {
    EditFixture f;
    auto& open = f.col.add<OpenEdit>();
    open.setText("abc");
    f.ctx.update(0);
    open.focus();
    open.setSelection({{0, 1}, {0, 1}});
    f.ctx.update(0);
    open.setValidator([](std::string_view) { return false; });
    int rejections = 0, selectionChanges = 0;
    open.rejected.connect([&] { ++rejections; });
    open.onSelectionChanged([&] { ++selectionChanges; });
    wb::AccessArgs args;
    args.text = "xyz";
    CHECK(open.performAccessibilityAction(wb::AccessAction::SetText, args));
    f.ctx.update(0);
    CHECK(open.text() == "abc");
    CHECK(rejections == 1);
    CHECK(selectionChanges == 0);
    REQUIRE(open.selections().size() == 1);
    CHECK(open.selections().front().anchor == TextPosition{0, 1});
    CHECK(open.selections().front().caret == TextPosition{0, 1});
}

TEST_CASE("TextEdit: a refused find-bar Replace keeps the selection on the match") {
    EditFixture f("foo foo");
    f.te.setSearch("foo", {});
    f.te.setSelection({{0, 0}, {0, 3}});
    f.ctx.update(0);
    f.te.setValidator([](std::string_view) { return false; });
    CHECK_FALSE(f.te.replaceCurrent("bar"));
    CHECK(f.te.text() == "foo foo");
    CHECK(f.te.selections().front().anchor == TextPosition{0, 0});
    CHECK(f.te.selections().front().caret == TextPosition{0, 3});
    CHECK(f.rejections == 1);
}

TEST_CASE("TextEdit: the max length's cluster count follows a font provider change") {
    EditFixture f("e" + std::string(kAcute));
    f.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());  // a stop at every code point
    f.ctx.update(0);
    f.te.setMaxLength(2);
    f.te.setSelection({{0, 3}, {0, 3}});
    f.type("x");  // e, the accent and x are three
    CHECK(f.te.text() == "e" + std::string(kAcute));
    CHECK(f.rejections == 1);
    f.ctx.setFontProvider(std::make_unique<ClusterFont>());  // e and its accent are one cluster
    f.ctx.update(0);
    f.te.setSelection({{0, 3}, {0, 3}});
    f.type("x");
    CHECK(f.te.text() == "e" + std::string(kAcute) + "x");
    CHECK(f.rejections == 1);
}
