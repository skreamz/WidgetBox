#include <doctest/doctest.h>

#include <cstdint>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"

// Task 5 of Layer 4e: TextEdit's accessible description (a TextArea whose value is the whole
// document, copied only when the document changed) and its actions, each compared with the keys
// it stands for: the same signals, the same undo steps.

namespace {

using wb::AccessAction;
using wb::AccessRole;
using wb::Key;
using wb::TextPosition;
using wb::TextSelection;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

wb::Modifiers ctrl() { return {.ctrl = true}; }

std::string numberedLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += '\n';
        s += "line " + std::to_string(i);
    }
    return s;
}

// A TextEdit filling a Column in a 600 x 400 window, a platform (the clipboard) and a recording
// bridge; the edited and selectionChanged signals counted.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{600, 400}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextEdit& te = col.add<wb::TextEdit>();
    wb::test::RecordingAccessBridge bridge;
    int edits = 0, selectionChanges = 0;

    explicit Fixture(std::string_view text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        te.onEdited([this] { ++edits; });
        te.onSelectionChanged([this] { ++selectionChanges; });
        frame();
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    // Installs the bridge with an active reader and settles.
    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
        frame();
        bridge.clear();
    }
    // Requests the action on the editor's node and runs the update that performs it.
    bool act(AccessAction a, wb::AccessArgs args = {}) {
        if (!ctx.requestAccessibilityAction(idOf(te), a, std::move(args))) return false;
        frame();
        frame();
        return true;
    }
    void key(Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        frame();
        frame();
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        frame();
    }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
};

}  // namespace

TEST_CASE("a TextEdit exposes its document and selection") {
    Fixture f("hello\nw\xC3\xB6rld");  // "wörld": the o-umlaut is two bytes
    f.te.setLabel("Notes");
    wb::AccessInfo info = describe(f.te);
    CHECK(info.role == AccessRole::TextArea);
    CHECK(info.name == "Notes");
    CHECK(info.value == "hello\nw\xC3\xB6rld");
    CHECK(info.states.multiline);
    CHECK_FALSE(info.states.readOnly);
    CHECK(info.selectionStart == 0);
    CHECK(info.selectionEnd == 0);
    CHECK(info.actions.has(AccessAction::Focus));
    CHECK(info.actions.has(AccessAction::SetText));
    CHECK(info.actions.has(AccessAction::SetSelection));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));
    // The document fits: no paging.
    CHECK_FALSE(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));

    // The primary selection, as UTF-8 byte offsets: the anchor first (it may be after the caret).
    f.te.setSelections({TextSelection{{0, 1}, {0, 2}}, TextSelection{{1, 4}, {1, 1}}}, 1);
    info = describe(f.te);
    CHECK(info.selectionStart == 10);  // "hello\n" 6 + "w" 1 + the o-umlaut 2 + "r" 1
    CHECK(info.selectionEnd == 7);

    // The tree carries the same.
    f.activate();
    const wb::AccessNode* n = f.tree().node(idOf(f.te));
    REQUIRE(n != nullptr);
    CHECK(n->info.role == AccessRole::TextArea);
    CHECK(n->info.value == "hello\nw\xC3\xB6rld");
    CHECK(n->info.selectionStart == 10);
    CHECK(n->info.selectionEnd == 7);

    // Disabled: no editing actions.
    f.te.setEnabled(false);
    info = describe(f.te);
    CHECK(info.states.disabled);
    CHECK_FALSE(info.actions.has(AccessAction::SetText));
    CHECK_FALSE(info.actions.has(AccessAction::SetSelection));
    wb::AccessArgs set;
    set.text = "nope";
    f.act(AccessAction::SetText, set);
    CHECK(f.te.text() == "hello\nw\xC3\xB6rld");
}

TEST_CASE("an unchanged document is not copied again") {
    Fixture f("abc");
    f.activate();  // the tree described the editor: one copy
    const std::size_t first = wb::TestAccess::accessValueCopies(f.te);
    CHECK(first == 1);
    // Frames that describe the window again (a focus change, the caret's blink) and direct
    // descriptions: the same document at the same revision is never copied again.
    f.te.focus();
    for (int i = 0; i < 4; ++i) {
        f.ctx.update(0.6 * (i + 1));
        f.ctx.render();
    }
    for (int i = 0; i < 3; ++i) CHECK(describe(f.te).value == "abc");
    CHECK(wb::TestAccess::accessValueCopies(f.te) == first);

    // An edit changes the revision: one copy at the next description, then none.
    f.key(Key::End);
    f.type("d");
    CHECK(wb::TestAccess::accessValueCopies(f.te) == first + 1);
    CHECK(f.tree().node(idOf(f.te))->info.value == "abcd");
    CHECK(describe(f.te).value == "abcd");
    CHECK(wb::TestAccess::accessValueCopies(f.te) == first + 1);

    // Another document (whatever its revision) is copied too.
    f.te.setDocument(std::make_shared<wb::TextDocument>("xyz"));
    CHECK(describe(f.te).value == "xyz");
    CHECK(wb::TestAccess::accessValueCopies(f.te) == first + 2);
    CHECK(describe(f.te).value == "xyz");
    CHECK(wb::TestAccess::accessValueCopies(f.te) == first + 2);
}

// FR-I2: a re-describe of an unchanged document neither copies the text into the reused
// description nor compares it: the description keeps the stamp it holds. A changed document gets
// a new stamp, and its new text reaches the tree.
TEST_CASE("an unchanged document keeps its stamp and the reused description's text") {
    Fixture f("stamped text long enough to live on the heap");
    f.activate();
    wb::AccessInfo info;
    f.te.describeAccessibilityInto(info);
    const std::uint64_t stamp = info.valueRevision;
    CHECK(stamp != 0);
    CHECK(info.value == "stamped text long enough to live on the heap");
    const char* const held = info.value.data();
    f.te.describeAccessibilityInto(info);  // held: kept as it is
    CHECK(info.valueRevision == stamp);
    CHECK(info.value.data() == held);
    CHECK(info.value == "stamped text long enough to live on the heap");
    // Another widget's description into the same AccessInfo resets the value and the stamp.
    wb::AccessInfo other = info;
    f.win.root().add<wb::Label>("Plain").describeAccessibilityInto(other);
    CHECK(other.value.empty());
    CHECK(other.valueRevision == 0);
    // A stamp the description does not hold is copied: a fresh AccessInfo.
    wb::AccessInfo fresh;
    fresh.valueRevision = stamp + 1;
    fresh.value = "stale";
    f.te.describeAccessibilityInto(fresh);
    CHECK(fresh.value == "stamped text long enough to live on the heap");
    CHECK(fresh.valueRevision == stamp);
    // Repaints describe it again without a NodeChanged; an edit is a new stamp and a change.
    f.bridge.clear();
    f.te.focus();
    for (int i = 0; i < 3; ++i) {
        f.ctx.update(0.6 * (i + 1));
        f.ctx.render();
    }
    CHECK(f.tree().node(idOf(f.te))->info.valueRevision == stamp);
    f.key(Key::End);
    f.type("!");
    const wb::AccessNode* n = f.tree().node(idOf(f.te));
    CHECK(n->info.value == "stamped text long enough to live on the heap!");
    CHECK(n->info.valueRevision != stamp);
    CHECK(n->info.valueRevision != 0);
}

TEST_CASE("SetText is one undo step") {
    Fixture f("abc");
    f.te.focus();
    f.key(Key::End, ctrl());
    f.type("d");
    REQUIRE(f.te.text() == "abcd");
    const std::size_t steps = f.te.document().undoCount();
    const int edited = f.edits;

    // By hand: Primary+A, Primary+V. One edited, one undo step.
    f.platform.clipboard = "pasted";
    f.key(Key::A, ctrl());
    f.key(Key::V, ctrl());
    REQUIRE(f.te.text() == "pasted");
    CHECK(f.edits == edited + 1);
    CHECK(f.te.document().undoCount() == steps + 1);

    // SetText: the same.
    f.activate();
    wb::AccessArgs set;
    set.text = "replaced\nby voice";
    CHECK(f.act(AccessAction::SetText, set));
    CHECK(f.te.text() == "replaced\nby voice");
    CHECK(f.edits == edited + 2);
    CHECK(f.te.document().undoCount() == steps + 2);
    CHECK(f.te.caret() == TextPosition{1, 8});  // after the text, as a paste leaves it

    // Undo takes back SetText alone, then the paste, then the typing.
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "pasted");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abcd");
    f.key(Key::Z, ctrl());
    CHECK(f.te.text() == "abc");
    wb::Modifiers redo = ctrl();
    redo.shift = true;
    f.key(Key::Z, redo);
    f.key(Key::Z, redo);
    f.key(Key::Z, redo);
    CHECK(f.te.text() == "replaced\nby voice");

    // An empty text clears the document (one more step).
    set.text.clear();
    CHECK(f.act(AccessAction::SetText, set));
    CHECK(f.te.text().empty());
    CHECK(f.te.document().undoCount() == steps + 3);
}

TEST_CASE("SetSelection moves the caret") {
    Fixture f("hello\nw\xC3\xB6rld");
    f.activate();
    wb::AccessArgs sel;
    sel.selectionStart = 10;
    sel.selectionEnd = 6;
    CHECK(f.act(AccessAction::SetSelection, sel));
    REQUIRE(f.te.selections().size() == 1);
    CHECK(f.te.selections()[0] == TextSelection{{1, 4}, {1, 0}});
    CHECK(f.te.caret() == TextPosition{1, 0});
    CHECK(f.selectionChanges == 1);  // as input: once
    CHECK(f.edits == 0);
    wb::AccessInfo info = describe(f.te);
    CHECK(info.selectionStart == 10);
    CHECK(info.selectionEnd == 6);

    // Clamped to the document; an offset inside a code point rounds down to its start.
    sel.selectionStart = -3;
    sel.selectionEnd = 8;  // the o-umlaut's second byte
    CHECK(f.act(AccessAction::SetSelection, sel));
    CHECK(f.te.selections()[0] == TextSelection{{0, 0}, {1, 1}});
    CHECK(f.selectionChanges == 2);
    sel.selectionStart = 99;
    sel.selectionEnd = 99;
    CHECK(f.act(AccessAction::SetSelection, sel));
    CHECK(f.te.selections()[0] == TextSelection{{1, 6}, {1, 6}});
    CHECK(f.selectionChanges == 3);
    // The same selection again changes nothing and emits nothing.
    CHECK(f.act(AccessAction::SetSelection, sel));
    CHECK(f.selectionChanges == 3);

    // Several selections become the one set.
    f.te.setSelections({TextSelection{{0, 0}, {0, 1}}, TextSelection{{1, 0}, {1, 1}}}, 0);
    sel.selectionStart = 2;
    sel.selectionEnd = 2;
    CHECK(f.act(AccessAction::SetSelection, sel));
    CHECK(f.te.selections().size() == 1);
    CHECK(f.te.caret() == TextPosition{0, 2});
}

TEST_CASE("ScrollForward and ScrollBackward page the TextEdit's view and leave the carets") {
    Fixture f(numberedLines(200));
    int scrolls = 0;
    f.te.scrolled.connect([&](wb::Vec2) { ++scrolls; });
    wb::AccessInfo info = describe(f.te);
    CHECK(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));  // the view at the start

    // A selection a reader made stays through the paging.
    f.activate();
    wb::AccessArgs sel;
    sel.selectionStart = 2;
    sel.selectionEnd = 4;
    CHECK(f.act(AccessAction::SetSelection, sel));
    const std::vector<TextSelection> kept = f.te.selections();
    const int changes = f.selectionChanges;
    const std::size_t steps = f.te.document().undoCount();

    CHECK(f.act(AccessAction::ScrollForward));
    const float paged = f.te.scrollOffset().y;
    CHECK(paged > 100);  // about one view down
    CHECK(f.te.selections() == kept);
    CHECK(f.selectionChanges == changes);
    CHECK(f.edits == 0);
    CHECK(scrolls == 1);
    info = describe(f.te);
    CHECK(info.actions.has(AccessAction::ScrollForward));
    CHECK(info.actions.has(AccessAction::ScrollBackward));
    CHECK(info.selectionStart == 2);
    CHECK(info.selectionEnd == 4);

    CHECK(f.act(AccessAction::ScrollForward));
    CHECK(f.te.scrollOffset().y > paged);
    CHECK(f.act(AccessAction::ScrollBackward));
    CHECK(f.te.scrollOffset().y == doctest::Approx(paged));
    CHECK(f.act(AccessAction::ScrollBackward));
    CHECK(f.te.scrollOffset().y == doctest::Approx(0));
    CHECK(scrolls == 4);
    CHECK(f.te.selections() == kept);
    CHECK(f.selectionChanges == changes);
    CHECK(f.te.document().undoCount() == steps);
    CHECK_FALSE(f.te.hasFocus());  // an unfocused editor scrolls too, and stays unfocused
    info = describe(f.te);
    CHECK(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));

    // At the end of the view only back, wherever the caret is.
    f.te.setScrollOffset({0, 1e6f});
    f.frame();
    info = describe(f.te);
    CHECK_FALSE(info.actions.has(AccessAction::ScrollForward));
    CHECK(info.actions.has(AccessAction::ScrollBackward));

    // A document that fits offers neither, even with the caret at its start.
    f.te.setText("short");
    f.frame();
    info = describe(f.te);
    CHECK_FALSE(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));
}

TEST_CASE("a read-only TextEdit lists no SetText") {
    Fixture f("log line");
    f.te.setReadOnly(true);
    wb::AccessInfo info = describe(f.te);
    CHECK(info.role == AccessRole::TextArea);
    CHECK(info.states.readOnly);
    CHECK(info.states.multiline);
    CHECK(info.value == "log line");
    CHECK_FALSE(info.actions.has(AccessAction::SetText));
    CHECK(info.actions.has(AccessAction::SetSelection));  // a reader may still select to copy

    f.activate();
    wb::AccessArgs set;
    set.text = "changed";
    f.act(AccessAction::SetText, set);
    CHECK(f.te.text() == "log line");
    CHECK(f.edits == 0);
    CHECK(f.te.document().undoCount() == 0);
    wb::AccessArgs sel;
    sel.selectionStart = 0;
    sel.selectionEnd = 3;
    CHECK(f.act(AccessAction::SetSelection, sel));
    CHECK(f.te.selectedText() == "log");
}

TEST_CASE("a TextEdit tells its max length") {
    using K = wb::AccessEvent::Kind;
    Fixture f("a\nb");
    CHECK(describe(f.te).maxLength == -1);
    f.activate();
    f.te.setMaxLength(200);
    f.frame();
    CHECK(f.bridge.count(K::NodeChanged, idOf(f.te)) == 1);
    CHECK(describe(f.te).maxLength == 200);
    f.te.setEnabled(false);
    CHECK(describe(f.te).maxLength == 200);
    f.te.setEnabled(true);
    f.te.setReadOnly(true);
    CHECK(describe(f.te).maxLength == -1);
    f.te.setReadOnly(false);
    f.te.setMaxLength(0);
    CHECK(describe(f.te).maxLength == -1);
}
