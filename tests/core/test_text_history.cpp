#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/text_document.hpp"

namespace {

using wb::EditMerge;
using wb::EditOptions;
using wb::TextChange;
using wb::TextDocument;
using wb::TextPosition;
using wb::TextRange;
using wb::TextReplace;
using wb::TextSelection;

TextRange at(std::size_t line, std::size_t column) { return {{line, column}, {line, column}}; }

void type(TextDocument& doc, TextPosition p, std::string_view s) {
    doc.replace({p, p}, s, EditMerge::Typing);
}

// One recorded applyEdits with the given merge kind and selections.
void edit(TextDocument& doc, std::vector<TextReplace> edits, EditMerge merge = EditMerge::Never,
          std::vector<TextSelection> before = {}, std::vector<TextSelection> after = {}) {
    EditOptions o;
    o.merge = merge;
    o.selectionsBefore = std::move(before);
    o.selectionsAfter = std::move(after);
    doc.applyEdits(edits, o);
}

void appendUnrecorded(TextDocument& doc, std::string text) {
    EditOptions o;
    o.recordUndo = false;
    const std::vector<TextReplace> edits{{{doc.endPosition(), doc.endPosition()}, std::move(text)}};
    doc.applyEdits(edits, o);
}

TextSelection caretAt(std::size_t line, std::size_t column) {
    return {{line, column}, {line, column}};
}

} // namespace

TEST_CASE("undo and redo restore text and return the recorded selections") {
    TextDocument doc("hello");
    CHECK_FALSE(doc.canUndo());
    CHECK_FALSE(doc.canRedo());
    CHECK_FALSE(doc.undo().has_value());
    CHECK_FALSE(doc.redo().has_value());

    edit(doc, {{{{0, 0}, {0, 5}}, "bye"}}, EditMerge::Never, {{{0, 0}, {0, 5}}}, {caretAt(0, 3)});
    CHECK(doc.text() == "bye");
    CHECK(doc.canUndo());
    CHECK(doc.undoCount() == 1);

    const auto u = doc.undo();
    REQUIRE(u.has_value());
    CHECK(*u == std::vector<TextSelection>{{{0, 0}, {0, 5}}});
    CHECK(doc.text() == "hello");
    CHECK_FALSE(doc.canUndo());
    CHECK(doc.canRedo());
    CHECK(doc.redoCount() == 1);

    const auto r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(*r == std::vector<TextSelection>{caretAt(0, 3)});
    CHECK(doc.text() == "bye");
    CHECK(doc.undoCount() == 1);
    CHECK(doc.redoCount() == 0);

    // A multi-line, multi-edit group.
    doc.setText("one\ntwo\nthree");
    edit(doc, {{{{0, 1}, {1, 1}}, "X\nY\nZ"}, {{{2, 0}, {2, 5}}, ""}});
    CHECK(doc.text() == "oX\nY\nZwo\n");
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "one\ntwo\nthree");
    REQUIRE(doc.redo().has_value());
    CHECK(doc.text() == "oX\nY\nZwo\n");
}

TEST_CASE("Typing edits merge until breakUndoMerge") {
    TextDocument doc("ab");
    type(doc, {0, 2}, "c");
    type(doc, {0, 3}, "d");
    type(doc, {0, 4}, "e");
    CHECK(doc.text() == "abcde");
    CHECK(doc.undoCount() == 1);
    doc.breakUndoMerge();
    type(doc, {0, 5}, "f");
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "abcde");
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "ab");
    CHECK_FALSE(doc.canUndo());

    // A merged run undoes as one change, and redo brings the whole run back.
    int changes = 0;
    doc.onChanged([&](const TextChange&) { ++changes; });
    REQUIRE(doc.redo().has_value());
    CHECK(changes == 1);
    CHECK(doc.text() == "abcde");

    // A Deleting run (Backspace) merges too, and undo restores every deleted byte.
    doc.setText("abcdef");
    for (std::size_t c = 6; c > 2; --c)
        doc.replace({{0, c - 1}, {0, c}}, "", EditMerge::Deleting);
    CHECK(doc.text() == "ab");
    CHECK(doc.undoCount() == 1);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "abcdef");

    // Forward Delete at a fixed caret merges as well.
    doc.setText("abcdef");
    for (int i = 0; i < 3; ++i) doc.replace({{0, 1}, {0, 2}}, "", EditMerge::Deleting);
    CHECK(doc.text() == "aef");
    CHECK(doc.undoCount() == 1);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "abcdef");
}

TEST_CASE("edits of different merge kinds or edit counts do not merge") {
    TextDocument doc("abc");
    type(doc, {0, 3}, "d");
    doc.replace({{0, 3}, {0, 4}}, "", EditMerge::Deleting);
    CHECK(doc.undoCount() == 2);

    // Never never merges.
    doc.setText("abc");
    doc.replace(at(0, 3), "d");
    doc.replace(at(0, 4), "e");
    CHECK(doc.undoCount() == 2);

    // One edit, then two.
    doc.setText("ab\ncd");
    type(doc, {0, 2}, "x");
    edit(doc, {{at(0, 3), "y"}, {at(1, 2), "y"}}, EditMerge::Typing);
    CHECK(doc.text() == "abxy\ncdy");
    CHECK(doc.undoCount() == 2);
    // Two and two (multi-caret typing) merge.
    edit(doc, {{at(0, 4), "z"}, {at(1, 3), "z"}}, EditMerge::Typing);
    CHECK(doc.undoCount() == 2);
    int changes = 0;
    bool counting = true;
    doc.onChanged([&](const TextChange&) { changes += counting ? 1 : 0; });
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "abx\ncd");
    CHECK(changes == 2);  // the run undoes as one change per caret
    counting = false;

    // Undo ends a run: typing after it starts a new group.
    type(doc, {0, 3}, "q");
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "abx\ncd");
}

TEST_CASE("a new edit clears redo") {
    TextDocument doc("a");
    doc.replace(at(0, 1), "b");
    doc.replace(at(0, 2), "c");
    REQUIRE(doc.undo().has_value());
    REQUIRE(doc.undo().has_value());
    CHECK(doc.redoCount() == 2);
    doc.replace(at(0, 1), "z");
    CHECK(doc.redoCount() == 0);
    CHECK_FALSE(doc.canRedo());
    CHECK(doc.undoCount() == 1);
    CHECK(doc.text() == "az");
}

TEST_CASE("the limit drops the oldest groups") {
    TextDocument doc;
    CHECK(doc.undoLimit() == TextDocument::kUndoLimit);
    CHECK(TextDocument::kUndoLimit == 1000);
    CHECK(&doc.setUndoLimit(3) == &doc);  // fluent
    CHECK(doc.undoLimit() == 3);
    for (int i = 0; i < 5; ++i) doc.replace({doc.endPosition(), doc.endPosition()}, std::to_string(i));
    CHECK(doc.undoCount() == 3);
    while (doc.canUndo()) REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "01");

    // Lowering the limit drops at once; 0 means 1.
    while (doc.canRedo()) REQUIRE(doc.redo().has_value());
    doc.setUndoLimit(0);
    CHECK(doc.undoLimit() == 1);
    CHECK(doc.undoCount() == 1);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "0123");
}

TEST_CASE("an unrecorded edit clears the history") {
    TextDocument doc("abc");
    doc.replace(at(0, 0), "x");
    doc.replace(at(0, 0), "y");
    REQUIRE(doc.undo().has_value());
    CHECK(doc.canUndo());
    CHECK(doc.canRedo());
    CHECK(doc.modified());

    doc.setUnmodified();
    EditOptions o;
    o.recordUndo = false;
    const std::vector<TextReplace> edits{{{{0, 0}, {0, 1}}, "Q"}};
    doc.applyEdits(edits, o);
    CHECK(doc.text() == "Qabc");
    CHECK_FALSE(doc.canUndo());
    CHECK_FALSE(doc.canRedo());
    CHECK(doc.modified());

    // An unrecorded insertion that is not at the end clears too.
    doc.replace(at(0, 4), "!");
    CHECK(doc.canUndo());
    const std::vector<TextReplace> mid{{at(0, 1), "m"}};
    doc.applyEdits(mid, o);
    CHECK_FALSE(doc.canUndo());
}

TEST_CASE("an unrecorded append at the end keeps the history") {
    TextDocument doc("start\n");
    doc.setUnmodified();
    int flips = 0;
    bool last = false;
    doc.onModifiedChanged([&](bool m) {
        ++flips;
        last = m;
    });
    type(doc, {1, 0}, "a");
    type(doc, {1, 1}, "b");
    CHECK(flips == 1);
    CHECK(last);
    appendUnrecorded(doc, "log\n");
    CHECK(doc.text() == "start\nablog\n");
    CHECK(doc.canUndo());
    CHECK(doc.undoCount() == 1);
    CHECK(flips == 1);  // still modified: no flip

    // The append ended the typing run: the next keystroke is a group of its own.
    type(doc, {1, 2}, "c");
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "start\nlog\n");
    // The mark is unreachable: the marked text never had the appended line.
    CHECK(doc.modified());
    CHECK(flips == 1);

    // Redo survives an append as well.
    REQUIRE(doc.redo().has_value());
    appendUnrecorded(doc, "more\n");
    CHECK(doc.canRedo());
    REQUIRE(doc.redo().has_value());
    CHECK(doc.text() == "start\nabclog\nmore\n");

    // An unmodified document becomes modified on an append.
    doc.setUnmodified();
    CHECK(flips == 2);
    CHECK_FALSE(last);
    appendUnrecorded(doc, "x");
    CHECK(doc.modified());
    CHECK(flips == 3);
    CHECK(last);

    // Several insertions all at the end count as an append.
    const std::vector<TextReplace> twice{{{doc.endPosition(), doc.endPosition()}, "1"},
                                         {{doc.endPosition(), doc.endPosition()}, "2"}};
    EditOptions o;
    o.recordUndo = false;
    doc.applyEdits(twice, o);
    CHECK(doc.text() == "start\nabclog\nmore\nx12");
    CHECK(doc.canUndo());
    // An unrecorded edit at the end that also removes is not an append: it clears.
    const std::vector<TextReplace> trim{{{{doc.endPosition().line, 0}, doc.endPosition()}, "y"}};
    doc.applyEdits(trim, o);
    CHECK_FALSE(doc.canUndo());
}

TEST_CASE("modified follows the unmodified mark through undo and redo") {
    TextDocument doc("abc");
    CHECK_FALSE(doc.modified());
    std::vector<bool> seen;
    doc.onModifiedChanged([&](bool m) { seen.push_back(m); });

    doc.setUnmodified();
    CHECK(seen.empty());
    doc.replace(at(0, 3), "d");
    CHECK(doc.modified());
    CHECK(seen == std::vector<bool>{true});
    REQUIRE(doc.undo().has_value());
    CHECK_FALSE(doc.modified());
    CHECK(seen == std::vector<bool>{true, false});
    REQUIRE(doc.redo().has_value());
    CHECK(doc.modified());
    CHECK(seen == std::vector<bool>{true, false, true});

    // Marking after an edit: undo leaves the mark, redo returns to it.
    doc.setUnmodified();
    CHECK(seen == std::vector<bool>{true, false, true, false});
    REQUIRE(doc.undo().has_value());
    CHECK(doc.modified());
    REQUIRE(doc.redo().has_value());
    CHECK_FALSE(doc.modified());

    // setUnmodified ends a typing run, so undo can get back to the mark.
    doc.setText("");
    seen.clear();
    type(doc, {0, 0}, "a");
    doc.setUnmodified();
    type(doc, {0, 1}, "b");
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    CHECK_FALSE(doc.modified());

    // A mark on a redo state is lost when a new edit clears redo.
    doc.setText("x");
    doc.replace(at(0, 1), "y");
    doc.setUnmodified();
    REQUIRE(doc.undo().has_value());
    doc.replace(at(0, 1), "y");
    CHECK(doc.text() == "xy");
    CHECK(doc.modified());

    // A mark dropped by the limit stays modified.
    doc.setText("");
    doc.setUndoLimit(2);
    for (int i = 0; i < 3; ++i) doc.replace({doc.endPosition(), doc.endPosition()}, "z");
    while (doc.canUndo()) REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "z");
    CHECK(doc.modified());

    // clearHistory keeps an unmodified document unmodified and a modified one modified.
    doc.setText("q");
    doc.clearHistory();
    CHECK_FALSE(doc.modified());
    doc.replace(at(0, 1), "r");
    doc.clearHistory();
    CHECK_FALSE(doc.canUndo());
    CHECK(doc.modified());
}

TEST_CASE("undo emits changed for each inverted edit") {
    TextDocument doc("abc\ndef");
    edit(doc, {{{{0, 1}, {0, 2}}, "XY"}, {{{1, 0}, {1, 3}}, "Z"}});
    CHECK(doc.text() == "aXYc\nZ");

    std::vector<std::string> texts;
    std::vector<TextChange> changes;
    std::vector<std::string> removed, inserted;
    doc.onChanged([&](const TextChange& c) {
        texts.push_back(doc.text());
        changes.push_back(c);
        removed.emplace_back(c.removed);
        inserted.emplace_back(c.inserted);
        // The document is consistent at each emission: `after` holds the inserted text.
        CHECK(doc.text(c.after) == c.inserted);
    });
    REQUIRE(doc.undo().has_value());
    REQUIRE(changes.size() == 2);
    // Last to first.
    CHECK(changes[0].before == TextRange{{1, 0}, {1, 1}});
    CHECK(removed[0] == "Z");
    CHECK(inserted[0] == "def");
    CHECK(texts[0] == "aXYc\ndef");
    CHECK(changes[1].before == TextRange{{0, 1}, {0, 3}});
    CHECK(removed[1] == "XY");
    CHECK(inserted[1] == "b");
    CHECK(texts[1] == "abc\ndef");
    CHECK(changes[1].revision == doc.revision());

    changes.clear();
    texts.clear();
    REQUIRE(doc.redo().has_value());
    REQUIRE(changes.size() == 2);
    CHECK(texts[0] == "abc\nZ");
    CHECK(texts[1] == "aXYc\nZ");
}

TEST_CASE("setText clears the history and is unmodified") {
    TextDocument doc("a");
    doc.replace(at(0, 1), "b");
    doc.replace(at(0, 2), "c");
    REQUIRE(doc.undo().has_value());
    std::vector<bool> seen;
    doc.onModifiedChanged([&](bool m) { seen.push_back(m); });
    doc.setText("new");
    CHECK_FALSE(doc.canUndo());
    CHECK_FALSE(doc.canRedo());
    CHECK_FALSE(doc.modified());
    CHECK(seen == std::vector<bool>{false});
}

TEST_CASE("undo from a changed handler throws a logic error") {
    TextDocument doc("a");
    doc.replace(at(0, 1), "b");
    doc.replace(at(0, 2), "c");
    int threw = 0;
    bool active = true;
    doc.onChanged([&](const TextChange&) {
        if (!active) return;
        try {
            (void)doc.undo();
        } catch (const std::logic_error&) {
            ++threw;
        }
        try {
            (void)doc.redo();
        } catch (const std::logic_error&) {
            ++threw;
        }
    });
    doc.replace(at(0, 3), "d");
    CHECK(threw == 2);
    REQUIRE(doc.undo().has_value());  // from an undo's own changed handler as well
    CHECK(threw == 4);
    active = false;
    CHECK(doc.text() == "abc");
    CHECK(doc.undoCount() == 2);
    CHECK(doc.redoCount() == 1);
}

TEST_CASE("an undo group joins several applyEdits into one step") {
    TextDocument doc("abc");
    doc.replace(at(0, 3), "0");
    doc.beginUndoGroup();
    edit(doc, {{at(0, 0), "x"}}, EditMerge::Never, {caretAt(0, 0)}, {caretAt(0, 1)});
    doc.beginUndoGroup();  // nested: still one group
    edit(doc, {{at(0, 2), "y"}, {at(0, 5), "z"}}, EditMerge::Typing, {caretAt(9, 9)}, {caretAt(0, 7)});
    doc.endUndoGroup();
    CHECK_THROWS_AS((void)doc.undo(), std::logic_error);
    CHECK_THROWS_AS((void)doc.redo(), std::logic_error);
    type(doc, {0, 7}, "w");
    doc.endUndoGroup();
    CHECK(doc.text() == "xaybc0zw");
    CHECK(doc.undoCount() == 2);

    // The next Typing edit does not merge into the closed group.
    type(doc, {0, 8}, "v");
    CHECK(doc.undoCount() == 3);
    REQUIRE(doc.undo().has_value());

    const auto u = doc.undo();
    REQUIRE(u.has_value());
    CHECK(*u == std::vector<TextSelection>{caretAt(0, 0)});  // from the first
    CHECK(doc.text() == "abc0");
    const auto r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(r->empty());  // from the last, which recorded none
    CHECK(doc.text() == "xaybc0zw");

    // An empty group records nothing and leaves the redo list alone.
    REQUIRE(doc.undo().has_value());
    doc.beginUndoGroup();
    doc.endUndoGroup();
    CHECK(doc.undoCount() == 1);
    CHECK(doc.redoCount() == 2);  // the group and the "v" step after it

    // A Typing edit right after beginUndoGroup does not merge into the previous group.
    doc.setText("");
    type(doc, {0, 0}, "a");
    doc.beginUndoGroup();
    type(doc, {0, 1}, "b");
    doc.endUndoGroup();
    CHECK(doc.undoCount() == 2);

    // Unbalanced end.
    CHECK_THROWS_AS(doc.endUndoGroup(), std::logic_error);
}

TEST_CASE("setUndoSelectionsAfter replaces the newest group's selections") {
    TextDocument doc("abc");
    edit(doc, {{at(0, 3), "d"}}, EditMerge::Never, {caretAt(0, 3)}, {});
    doc.setUndoSelectionsAfter({caretAt(0, 4)});
    REQUIRE(doc.undo().has_value());
    auto r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(*r == std::vector<TextSelection>{caretAt(0, 4)});

    // After an undo the newest recorded change is not the latest edit: a no-op.
    REQUIRE(doc.undo().has_value());
    doc.setUndoSelectionsAfter({caretAt(0, 0)});
    r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(*r == std::vector<TextSelection>{caretAt(0, 4)});

    // After an unrecorded append: a no-op too.
    appendUnrecorded(doc, "!");
    doc.setUndoSelectionsAfter({caretAt(0, 0)});
    REQUIRE(doc.undo().has_value());
    r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(*r == std::vector<TextSelection>{caretAt(0, 4)});

    // With an empty history: a no-op.
    doc.clearHistory();
    doc.setUndoSelectionsAfter({caretAt(0, 0)});
    CHECK_FALSE(doc.canUndo());
}

TEST_CASE("a Join edit joins the newest group and keeps a typing run open") {
    // An input plug-in's edit after each typed event (a closing bracket): typing stays one step.
    TextDocument doc;
    type(doc, {0, 0}, "f");
    type(doc, {0, 1}, "(");
    edit(doc, {{at(0, 2), ")"}}, EditMerge::Join, {caretAt(0, 2)}, {caretAt(0, 2)});
    CHECK(doc.undoCount() == 1);
    type(doc, {0, 2}, "x");
    CHECK(doc.text() == "f(x)");
    CHECK(doc.undoCount() == 1);
    auto u = doc.undo();
    REQUIRE(u.has_value());
    CHECK(doc.text().empty());
    CHECK_FALSE(doc.canUndo());
    auto r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(doc.text() == "f(x)");

    // Every typed event followed by a plug-in's Join edit (a marker after the caret): one step.
    TextDocument wrapped;
    for (std::size_t i = 0; i < 5; ++i) {
        type(wrapped, {0, i}, "k");
        edit(wrapped, {{at(0, i + 1), "|"}}, EditMerge::Join);
        edit(wrapped, {{{{0, i + 1}, {0, i + 2}}, ""}}, EditMerge::Join);
    }
    CHECK(wrapped.text() == "kkkkk");
    CHECK(wrapped.undoCount() == 1);
    REQUIRE(wrapped.undo().has_value());
    CHECK(wrapped.text().empty());

    // After a Never edit (an Enter): the hook's edit joins that step.
    edit(doc, {{at(0, 4), "\n"}}, EditMerge::Never, {caretAt(0, 4)}, {caretAt(1, 0)});
    edit(doc, {{at(1, 0), "  "}}, EditMerge::Join, {caretAt(1, 0)}, {caretAt(1, 2)});
    CHECK(doc.undoCount() == 2);
    u = doc.undo();
    REQUIRE(u.has_value());
    CHECK(*u == std::vector<TextSelection>{caretAt(0, 4)});  // the first edit's
    CHECK(doc.text() == "f(x)");
    r = doc.redo();
    REQUIRE(r.has_value());
    CHECK(*r == std::vector<TextSelection>{caretAt(1, 2)});  // the joined edit's
    CHECK(doc.text() == "f(x)\n  ");

    // After a redo (nothing recorded since): a new group, as setUndoSelectionsAfter's rule.
    edit(doc, {{at(1, 2), "y"}}, EditMerge::Join, {caretAt(1, 2)}, {caretAt(1, 3)});
    CHECK(doc.undoCount() == 3);
    // A Typing edit after a Join group made on its own does not merge into it.
    type(doc, {1, 3}, "z");
    CHECK(doc.undoCount() == 4);

    // With an empty history: a new group.
    doc.clearHistory();
    edit(doc, {{at(0, 0), "-"}}, EditMerge::Join, {caretAt(0, 0)}, {caretAt(0, 1)});
    CHECK(doc.undoCount() == 1);

    // Inside an undo group the group's rule wins; a Join first in a group joins the newest group,
    // and the group's later edits join it too.
    type(doc, {0, 1}, "a");
    CHECK(doc.undoCount() == 2);
    doc.beginUndoGroup();
    edit(doc, {{at(0, 2), "b"}}, EditMerge::Join, {}, {});
    edit(doc, {{at(0, 3), "c"}}, EditMerge::Never, {}, {});
    doc.endUndoGroup();
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "-f(x)\n  yz");
}

TEST_CASE("a throwing handler during undo still applies the group and records it") {
    TextDocument doc("ab");
    doc.setUnmodified();
    edit(doc, {{at(0, 0), "x"}, {at(0, 2), "y"}});
    int calls = 0;
    std::vector<std::string> order;
    doc.onChanged([&](const TextChange&) {
        ++calls;
        order.push_back("changed");
        throw std::runtime_error("boom");
    });
    doc.onModifiedChanged([&](bool m) {
        order.push_back(m ? "modified" : "unmodified");
        // History and text are consistent when modifiedChanged runs, and editing is allowed.
        CHECK(doc.canRedo());
        CHECK(doc.text() == "ab");
    });
    CHECK_THROWS_AS((void)doc.undo(), std::runtime_error);
    CHECK(calls == 2);
    CHECK(doc.text() == "ab");
    CHECK(doc.redoCount() == 1);
    CHECK_FALSE(doc.canUndo());
    CHECK(order == std::vector<std::string>{"changed", "changed", "unmodified"});
}

TEST_CASE("a handler that destroys the document ends an undo safely") {
    auto holder = std::make_shared<TextDocument>("a");
    TextDocument* raw = holder.get();
    holder->replace(at(0, 1), "b");
    int calls = 0;
    holder->onChanged([&](const TextChange&) {
        ++calls;
        holder.reset();
    });
    CHECK_FALSE(raw->undo().has_value());
    CHECK(calls == 1);
    CHECK(holder == nullptr);

    // From modifiedChanged, after an edit.
    holder = std::make_shared<TextDocument>("a");
    raw = holder.get();
    holder->onModifiedChanged([&](bool) { holder.reset(); });
    CHECK(raw->replace(at(0, 1), "b") == TextRange{{0, 1}, {0, 2}});
    CHECK(holder == nullptr);
}

TEST_CASE("random edits, undos and redos restore every earlier text") {
    std::mt19937 rng(0x2e2);
    TextDocument doc("seed\ntext\n");
    doc.setUndoLimit(1000000);
    std::vector<std::string> states{doc.text()};  // states[i]: the text after i undo groups
    std::size_t pos = 0;  // index into states of the current text
    std::vector<TextRange> last;  // the ranges the previous edit returned
    std::size_t merged = 0;
    const char* pieces[] = {"a", "bc", "\n", "", "\xC3\xA9", "xyz\nq"};
    const EditMerge merges[] = {EditMerge::Never, EditMerge::Typing, EditMerge::Deleting};
    for (int step = 0; step < 3000; ++step) {
        const int op = static_cast<int>(rng() % 10);
        if (op < 2 && doc.canUndo()) {
            REQUIRE(doc.undo().has_value());
            --pos;
            REQUIRE(doc.text() == states[pos]);
            last.clear();
            continue;
        }
        if (op < 3 && doc.canRedo()) {
            REQUIRE(doc.redo().has_value());
            ++pos;
            REQUIRE(doc.text() == states[pos]);
            last.clear();
            continue;
        }
        if (op == 3) doc.breakUndoMerge();
        std::vector<TextReplace> edits;
        EditMerge merge = merges[rng() % 3];
        if (op >= 7 && !last.empty()) {
            // Continue a run at the previous call's ranges: type after each, or delete the
            // byte before each (both touch only their own edit's text).
            const bool typing = rng() % 2;
            merge = typing ? EditMerge::Typing : EditMerge::Deleting;
            for (const TextRange& r : last) {
                if (typing) {
                    edits.push_back({{r.end, r.end}, pieces[rng() % 6]});
                } else {
                    const std::size_t a = doc.offsetOf(r.start);
                    edits.push_back({{doc.positionOf(a == 0 ? 0 : a - 1), r.start}, ""});
                }
            }
        } else {
            // One to three non-overlapping edits at sorted random offsets.
            const std::size_t n = 1 + rng() % 3;
            std::vector<std::size_t> offs;
            for (std::size_t i = 0; i < 2 * n; ++i) offs.push_back(rng() % (doc.length() + 1));
            std::sort(offs.begin(), offs.end());
            for (std::size_t i = 0; i < n; ++i) {
                std::size_t a = offs[2 * i], b = offs[2 * i + 1];
                if (rng() % 2) b = a;  // insertion
                edits.push_back({{doc.positionOf(a), doc.positionOf(b)}, pieces[rng() % 6]});
            }
        }
        const std::size_t groupsBefore = doc.undoCount();
        const std::uint64_t rev = doc.revision();
        EditOptions o;
        o.merge = merge;
        try {
            last = doc.applyEdits(edits, o);
        } catch (const std::invalid_argument&) {
            last.clear();  // a deletion run whose ranges now overlap
            continue;
        }
        if (doc.revision() == rev) continue;  // a no-op call records nothing
        if (doc.undoCount() == groupsBefore) {
            states.resize(pos + 1);
            states[pos] = doc.text();  // merged into the newest group
            ++merged;
        } else {
            states.resize(pos + 1);
            states.push_back(doc.text());
            ++pos;
        }
        REQUIRE(doc.undoCount() == pos);
    }
    CHECK(merged > 200);
    while (doc.canUndo()) {
        REQUIRE(doc.undo().has_value());
        --pos;
        REQUIRE(doc.text() == states[pos]);
    }
    CHECK(doc.text() == "seed\ntext\n");
    while (doc.canRedo()) {
        REQUIRE(doc.redo().has_value());
        ++pos;
        REQUIRE(doc.text() == states[pos]);
    }
    CHECK(pos == states.size() - 1);
}

TEST_CASE("setUnmodified from a handler takes effect when the running operation ends") {
    // applyEdits: the document ends unmodified, at the position after the edit.
    TextDocument doc("abc");
    int flips = 0;
    doc.onModifiedChanged([&](bool) { ++flips; });
    bool mark = true;
    doc.onChanged([&](const TextChange&) {
        if (mark) doc.setUnmodified();
    });
    doc.replace(at(0, 3), "d");
    CHECK_FALSE(doc.modified());
    CHECK(flips == 0);
    mark = false;
    REQUIRE(doc.undo().has_value());
    CHECK(doc.modified());  // the mark is after the edit
    CHECK(flips == 1);
    REQUIRE(doc.redo().has_value());
    CHECK_FALSE(doc.modified());
    CHECK(flips == 2);

    // A merged Typing run: the mark ends the run.
    doc.setText("");
    flips = 0;
    type(doc, {0, 0}, "a");
    mark = true;
    type(doc, {0, 1}, "b");
    mark = false;
    CHECK_FALSE(doc.modified());
    type(doc, {0, 2}, "c");
    CHECK(doc.undoCount() == 2);
    REQUIRE(doc.undo().has_value());
    CHECK_FALSE(doc.modified());

    // undo: the document ends unmodified, at the position after the undo.
    doc.setText("");
    doc.replace(at(0, 0), "x");
    doc.replace(at(0, 1), "y");
    CHECK(doc.modified());
    flips = 0;
    mark = true;
    REQUIRE(doc.undo().has_value());
    mark = false;
    CHECK(doc.text() == "x");
    CHECK_FALSE(doc.modified());
    CHECK(flips == 1);
    REQUIRE(doc.redo().has_value());
    CHECK(doc.modified());

    // redo: likewise.
    REQUIRE(doc.undo().has_value());
    REQUIRE(doc.undo().has_value());
    CHECK(doc.modified());
    mark = true;
    REQUIRE(doc.redo().has_value());
    mark = false;
    CHECK(doc.text() == "x");
    CHECK_FALSE(doc.modified());
    REQUIRE(doc.undo().has_value());
    CHECK(doc.modified());

    // setText: from a reset handler, after an edit that left the document modified.
    TextDocument doc2("a");
    doc2.replace(at(0, 1), "b");
    CHECK(doc2.modified());
    std::vector<bool> seen2;
    doc2.onModifiedChanged([&](bool m) { seen2.push_back(m); });
    doc2.onReset([&] { doc2.setUnmodified(); });
    doc2.setText("new");
    CHECK_FALSE(doc2.modified());
    CHECK(seen2 == std::vector<bool>{false});
    doc2.replace(at(0, 3), "!");
    CHECK(doc2.modified());
    REQUIRE(doc2.undo().has_value());
    CHECK_FALSE(doc2.modified());
}

namespace {

// Runs `presses` Deleting edits of `chunk` bytes each, every one just before the previous
// (Backspace over existing text), as one merged group.
void backspaceRun(TextDocument& doc, std::size_t presses, std::size_t chunk) {
    doc.setText(std::string(presses * chunk, 'a'));
    for (std::size_t c = presses * chunk; c > 0; c -= chunk)
        doc.replace({{0, c - chunk}, {0, c}}, "", EditMerge::Deleting);
    REQUIRE(doc.text().empty());
    REQUIRE(doc.undoCount() == 1);
}

} // namespace

TEST_CASE("a Backspace run over existing text records in linear time") {
    // Counted, not timed: merging a press into the run copies or moves only that press's
    // bytes. Recording that copies the run so far would count about presses^2 * chunk / 2.
    TextDocument doc;
    const std::size_t before = doc.undoMergeBytesCopied();
    backspaceRun(doc, 1000, 4);
    CHECK(doc.undoMergeBytesCopied() - before <= 2 * 1000 * 4);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == std::string(4000, 'a'));

    // Forward Delete and typing runs are linear too.
    doc.setText(std::string(4000, 'b'));
    std::size_t start = doc.undoMergeBytesCopied();
    for (int i = 0; i < 1000; ++i) doc.replace({{0, 0}, {0, 4}}, "", EditMerge::Deleting);
    CHECK(doc.text().empty());
    CHECK(doc.undoMergeBytesCopied() - start <= 2 * 4000);
    doc.setText("");
    start = doc.undoMergeBytesCopied();
    for (std::size_t c = 0; c < 4000; c += 4) type(doc, {0, c}, "wxyz");
    CHECK(doc.undoCount() == 1);
    CHECK(doc.undoMergeBytesCopied() - start <= 2 * 4000);

    // 80k one-byte presses stay one group, with linear merge work.
    start = doc.undoMergeBytesCopied();
    backspaceRun(doc, 80000, 1);
    CHECK(doc.undoMergeBytesCopied() - start <= 2 * 80000);

    // Multi-byte deletions keep their byte order when the run is undone and redone.
    TextDocument words("one two three\xC3\xA9");
    words.replace({{0, 11}, {0, 15}}, "", EditMerge::Deleting);   // "ee\xC3\xA9"
    words.replace({{0, 8}, {0, 11}}, "", EditMerge::Deleting);    // "thr"
    words.replace({{0, 3}, {0, 8}}, "", EditMerge::Deleting);     // " two "
    CHECK(words.text() == "one");
    CHECK(words.undoCount() == 1);
    REQUIRE(words.undo().has_value());
    CHECK(words.text() == "one two three\xC3\xA9");
    REQUIRE(words.redo().has_value());
    CHECK(words.text() == "one");

    // The run still undoes as one step and restores every byte.
    doc.setText("0123456789");
    for (std::size_t c = 10; c > 2; --c) doc.replace({{0, c - 1}, {0, c}}, "", EditMerge::Deleting);
    CHECK(doc.text() == "01");
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "0123456789");
    REQUIRE(doc.redo().has_value());
    CHECK(doc.text() == "01");
}

TEST_CASE("the byte limit drops the oldest groups and keeps the newest") {
    TextDocument doc;
    CHECK(TextDocument::kUndoByteLimit == std::size_t{64} * 1024 * 1024);
    CHECK(doc.undoByteLimit() == TextDocument::kUndoByteLimit);
    CHECK(&doc.setUndoByteLimit(100) == &doc);
    CHECK(doc.undoByteLimit() == 100);
    for (int i = 0; i < 5; ++i)
        doc.replace({doc.endPosition(), doc.endPosition()}, std::string(30, static_cast<char>('a' + i)));
    CHECK(doc.undoCount() == 3);  // 90 bytes stored
    while (doc.canUndo()) REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == std::string(30, 'a') + std::string(30, 'b'));
    CHECK(doc.modified());  // the mark was dropped with the oldest groups

    // One group over the budget on its own is kept (removed 150 + inserted 10 bytes).
    while (doc.canRedo()) REQUIRE(doc.redo().has_value());
    const std::string full = doc.text();
    doc.replace({{0, 0}, doc.endPosition()}, "0123456789");
    CHECK(doc.undoCount() == 1);
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == full);
    REQUIRE(doc.redo().has_value());

    // Lowering the limit trims at once.
    doc.setUndoByteLimit(TextDocument::kUndoByteLimit);
    for (int i = 0; i < 3; ++i) doc.replace({doc.endPosition(), doc.endPosition()}, "0123456789");
    CHECK(doc.undoCount() == 4);
    doc.setUndoByteLimit(25);
    CHECK(doc.undoCount() == 2);

    // A merged typing run counts as it grows.
    doc.setText("");
    doc.setUndoByteLimit(30);
    doc.replace(at(0, 0), "0123456789");
    for (std::size_t c = 10; c < 30; ++c) type(doc, {0, c}, "x");
    CHECK(doc.undoCount() == 2);  // 10 + 20 bytes
    type(doc, {0, 30}, "x");
    CHECK(doc.undoCount() == 1);  // 31 bytes: the oldest group goes
    REQUIRE(doc.undo().has_value());
    CHECK(doc.text() == "0123456789");

    // The group limit and the byte limit both apply.
    doc.setText("");
    doc.setUndoByteLimit(1000);
    doc.setUndoLimit(2);
    for (int i = 0; i < 4; ++i) doc.replace({doc.endPosition(), doc.endPosition()}, "z");
    CHECK(doc.undoCount() == 2);
}

namespace {

// A model of the history rules (Decisions "Undo history", P1, P10): every group's text before
// and after, its position id, its merge kind, its last call's edit count and its selections.
struct ModelGroup {
    std::string beforeText, afterText;
    long beforeId = 0, afterId = 0;
    EditMerge merge = EditMerge::Never;
    std::size_t lastCount = 0;
    std::vector<TextSelection> selBefore, selAfter;
};

struct HistoryModel {
    std::string cur;
    long curId = 1, mark = 1, nextId = 2;
    std::vector<ModelGroup> undo, redo;
    std::size_t limit = TextDocument::kUndoLimit;
    bool broken = true, started = false, settable = false, reported = false;
    int depth = 0;
    bool modified() const { return curId != mark; }
    void clear() {
        undo.clear();
        redo.clear();
        started = false;
        broken = true;
        settable = false;
    }
    void trim() {
        while (undo.size() > limit) undo.erase(undo.begin());
    }
    void append(const std::string& add) {
        cur += add;
        for (auto& g : undo) g.beforeText += add, g.afterText += add;
        for (auto& g : redo) g.beforeText += add, g.afterText += add;
        mark = -1;
        broken = true;
        settable = false;
    }
};

TextSelection randomSelection(std::mt19937& r) {
    return {{r() % 5, r() % 9}, {r() % 5, r() % 9}};
}

} // namespace

TEST_CASE("the history matches a model over random operations") {
    const char* pieces[] = {"a", "bc", "\n", "", "\xC3\xA9", "xyz\nq", "Z"};
    for (unsigned seed = 1; seed <= 24; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        TextDocument doc("seed\ntext\n");
        HistoryModel m;
        m.cur = doc.text();
        int emitted = 0;
        bool lastEmitted = false;
        doc.onModifiedChanged([&](bool v) {
            ++emitted;
            lastEmitted = v;
        });
        auto checkModified = [&] {
            const bool mm = m.modified();
            REQUIRE(doc.modified() == mm);
            if (mm != m.reported) {
                CHECK(emitted == 1);
                CHECK(lastEmitted == mm);
                m.reported = mm;
            } else {
                CHECK(emitted == 0);
            }
            emitted = 0;
        };
        std::vector<TextRange> last;
        for (int step = 0; step < 500; ++step) {
            CAPTURE(step);
            const int op = static_cast<int>(rng() % 100);
            if (op < 14 || op < 22) {
                const bool isUndo = op < 14;
                if (m.depth > 0) {
                    CHECK_THROWS_AS((void)(isUndo ? doc.undo() : doc.redo()), std::logic_error);
                    continue;
                }
                auto& from = isUndo ? m.undo : m.redo;
                auto& to = isUndo ? m.redo : m.undo;
                const auto r = isUndo ? doc.undo() : doc.redo();
                if (from.empty()) {
                    CHECK_FALSE(r.has_value());
                } else {
                    ModelGroup g = from.back();
                    from.pop_back();
                    m.cur = isUndo ? g.beforeText : g.afterText;
                    m.curId = isUndo ? g.beforeId : g.afterId;
                    REQUIRE(r.has_value());
                    CHECK(*r == (isUndo ? g.selBefore : g.selAfter));
                    to.push_back(g);
                    m.trim();
                    m.broken = true;
                    m.settable = false;
                }
                last.clear();
            } else if (op < 25) {
                doc.breakUndoMerge();
                m.broken = true;
                continue;
            } else if (op < 28) {
                doc.setUnmodified();
                m.mark = m.curId;
                m.broken = true;
            } else if (op < 31) {  // an unrecorded append
                EditOptions o;
                o.recordUndo = false;
                std::vector<TextReplace> e{{{doc.endPosition(), doc.endPosition()}, pieces[rng() % 7]}};
                if (rng() % 3 == 0) e.push_back({{{99, 99}, {99, 99}}, "Q"});  // clamps to the end
                doc.applyEdits(e, o);
                std::string add;
                for (const auto& x : e) add += x.text;
                if (!add.empty()) m.append(add);
                last.clear();
            } else if (op < 32) {  // an unrecorded edit that is not an append (unless empty)
                EditOptions o;
                o.recordUndo = false;
                const std::vector<TextReplace> e{{{{0, 0}, {0, 1}}, "U"}};
                const bool wasEmpty = doc.length() == 0;
                doc.applyEdits(e, o);
                if (wasEmpty) {
                    m.append("U");
                } else {
                    m.cur = doc.text();
                    m.clear();
                    m.curId = m.nextId++;
                }
                last.clear();
            } else if (op < 34) {
                doc.clearHistory();
                m.clear();
                last.clear();
            } else if (op < 36) {
                const std::size_t n = rng() % 12;
                doc.setUndoLimit(n);
                m.limit = std::max<std::size_t>(n, 1);
                m.trim();
            } else if (op < 37) {
                doc.setText(rng() % 2 ? "fresh\ntext" : "");
                m.cur = doc.text();
                m.clear();
                m.curId = m.nextId++;
                m.mark = m.curId;
                last.clear();
            } else if (op < 40) {
                if (m.depth < 3) {
                    doc.beginUndoGroup();
                    if (m.depth++ == 0) {
                        m.started = false;
                        m.broken = true;
                    }
                }
                continue;
            } else if (op < 44) {
                if (m.depth > 0) {
                    doc.endUndoGroup();
                    if (--m.depth == 0) {
                        m.started = false;
                        m.broken = true;
                    }
                } else {
                    CHECK_THROWS_AS(doc.endUndoGroup(), std::logic_error);
                }
                continue;
            } else if (op < 46) {
                const std::vector<TextSelection> s{randomSelection(rng)};
                doc.setUndoSelectionsAfter(s);
                if (m.settable && !m.undo.empty()) m.undo.back().selAfter = s;
                continue;
            } else {  // a recorded edit: a run continuation or random ranges
                std::vector<TextReplace> edits;
                auto merge = static_cast<EditMerge>(rng() % 3);
                if (rng() % 2 == 0 && !last.empty()) {
                    const int kind = static_cast<int>(rng() % 3);
                    merge = kind == 0 ? EditMerge::Typing : EditMerge::Deleting;
                    for (const TextRange& r : last) {
                        if (kind == 0) {
                            edits.push_back({{r.end, r.end}, pieces[rng() % 7]});
                        } else if (kind == 1) {
                            const std::size_t a = doc.offsetOf(r.start);
                            edits.push_back({{doc.positionOf(a == 0 ? 0 : a - 1), r.start}, ""});
                        } else {
                            edits.push_back({{r.end, doc.positionOf(doc.offsetOf(r.end) + 1)}, ""});
                        }
                    }
                } else {
                    const std::size_t n = 1 + rng() % 3;
                    std::vector<std::size_t> offs;
                    for (std::size_t i = 0; i < 2 * n; ++i) offs.push_back(rng() % (doc.length() + 1));
                    std::sort(offs.begin(), offs.end());
                    for (std::size_t i = 0; i < n; ++i) {
                        const std::size_t a = offs[2 * i], b = rng() % 2 ? a : offs[2 * i + 1];
                        edits.push_back({{doc.positionOf(a), doc.positionOf(b)}, pieces[rng() % 7]});
                    }
                }
                EditOptions o;
                o.merge = merge;
                o.selectionsBefore = {randomSelection(rng)};
                o.selectionsAfter = {randomSelection(rng)};
                std::size_t count = 0;
                for (const auto& e : edits)
                    if (!(doc.clamp(e.range.start) == doc.clamp(e.range.end) && e.text.empty())) ++count;
                const std::string before = doc.text();
                const std::uint64_t rev = doc.revision();
                try {
                    last = doc.applyEdits(edits, o);
                } catch (const std::invalid_argument&) {
                    last.clear();
                    continue;
                }
                if (doc.revision() == rev) {
                    checkModified();
                    continue;
                }
                m.redo.clear();
                m.settable = true;
                const long id = m.nextId++;
                if (m.depth > 0 && m.started && !m.undo.empty()) {
                    ModelGroup& g = m.undo.back();
                    g.afterText = doc.text();
                    g.afterId = id;
                    g.selAfter = o.selectionsAfter;
                    g.lastCount = count;
                } else if (!m.broken && merge != EditMerge::Never && !m.undo.empty() &&
                           m.undo.back().merge == merge && m.undo.back().lastCount == count) {
                    ModelGroup& g = m.undo.back();
                    g.afterText = doc.text();
                    g.afterId = id;
                    g.selAfter = o.selectionsAfter;
                } else {
                    m.undo.push_back({before, doc.text(), m.curId, id, merge, count, o.selectionsBefore,
                                      o.selectionsAfter});
                    m.broken = false;
                    if (m.depth > 0) m.started = true;
                    m.trim();
                }
                m.cur = doc.text();
                m.curId = id;
            }
            REQUIRE(doc.text() == m.cur);
            REQUIRE(doc.undoCount() == m.undo.size());
            REQUIRE(doc.redoCount() == m.redo.size());
            checkModified();
        }
        while (m.depth > 0) {
            doc.endUndoGroup();
            --m.depth;
        }
        while (doc.canUndo()) {
            REQUIRE(doc.undo().has_value());
            CHECK(doc.text() == m.undo.back().beforeText);
            m.redo.push_back(m.undo.back());
            m.undo.pop_back();
        }
        while (doc.canRedo()) {
            REQUIRE(doc.redo().has_value());
            CHECK(doc.text() == m.redo.back().afterText);
            m.redo.pop_back();
        }
    }
}
