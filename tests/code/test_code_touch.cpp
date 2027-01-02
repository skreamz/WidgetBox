#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "code_fixture.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_edit.hpp"

// Touch holds in the code editor and its gutter (Layer 4b D4): a TextEdit with a CodeEditor
// attached, line numbers and folding on.

namespace {

using A = wb::PointerAction;
using wb::PointerType;
using wb::TextPosition;
using wb::TextSelection;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::test::CodeFixture;
using wb::code::test::HostService;

CodeOptions lua() {
    CodeOptions o;
    o.uri = "file:///a.lua";
    o.lexer = wb::code::luaLexer();
    return o;
}

constexpr std::string_view kSource = "local foo = 1\nlocal bar = 2\nif foo then\n  bar = 3\nend\n";

struct TouchFix : CodeFixture {
    CodeEditor ed;
    TouchFix() : CodeFixture(kSource), ed(te, lua()) {
        te.setLineNumbers(true);
        te.setFoldRegions({{2, 4}});
        ctx.update(0);
    }
    void touch(A a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        ctx.update(0);
    }
    void hold(wb::Vec2 p) {
        touch(A::Down, p);
        ctx.update(0.6);
    }
    // A point in a gutter column's cell on a line, found by clicking across the gutter with the
    // mouse (the code editor adds a diagnostics column first, so the widths are not known here).
    wb::Vec2 columnAt(std::size_t line, std::string_view id) {
        std::string seen;
        auto conn = te.gutterPressed.connect([&](std::string_view c, std::size_t, const wb::PointerEvent&) { seen = c; });
        const auto left = te.rectAt({line, 0})->x - te.gutterWidth();
        wb::Vec2 found{-1, -1};
        for (float x = 1; x < te.gutterWidth() && found.x < 0; x += 1) {
            seen.clear();
            const wb::Vec2 p{left + x, at({line, 0}).y};
            ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, p, 0, 0, 1});
            ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, p, 0, 0, 0});
            ctx.update(0);
            if (seen == id) found = p;
        }
        te.setSelection({{0, 0}, {0, 0}});
        ctx.update(0);
        conn.disconnect();
        REQUIRE(found.x >= 0);
        return found;
    }
    // The centre of a gutter column's cell on a line (columns by x from the gutter's left).
    wb::Vec2 gutterAt(std::size_t line, float xInGutter) const {
        const wb::Vec2 c = at({line, 0});
        const auto r = te.rectAt({line, 0});
        return {r->x - te.gutterWidth() + xInGutter, c.y};
    }
};

bool shown(wb::Window& win) {
    for (const auto& c : win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get());
            p && p->isOpen() && (p->typeName() == "SelectionHandle" || p->typeName() == "EditBar"))
            return true;
    return false;
}

wb::MenuItem* itemNamed(wb::Widget& w, std::string_view text) {
    if (auto* item = dynamic_cast<wb::MenuItem*>(&w); item && item->text() == text) return item;
    for (const auto& c : w.children())
        if (wb::MenuItem* r = itemNamed(*c, text)) return r;
    return nullptr;
}

}  // namespace

TEST_CASE("a hold in code selects the identifier") {
    TouchFix f;
    f.hold(f.at({0, 7}));
    CHECK(f.te.selectedText() == "foo");
    CHECK(shown(f.win));
}

TEST_CASE("a hold on the line numbers selects the line") {
    TouchFix f;
    f.hold(f.columnAt(1, "line-numbers"));
    CHECK(f.te.selections()[0] == TextSelection{{1, 0}, {2, 0}});
    CHECK(shown(f.win));
}

TEST_CASE("a hold on the folding column reports a secondary gutter press") {
    TouchFix f;
    // (found on line 1, which has no region: a click on a fold arrow would fold it)
    const wb::Vec2 fold{f.columnAt(1, "folding").x, f.at({2, 0}).y};
    f.te.setSelection({{0, 3}, {0, 3}});
    f.ctx.update(0);
    struct Press {
        std::string id;
        std::size_t line;
        int button;
    };
    std::vector<Press> presses;
    f.te.gutterPressed.connect(
        [&](std::string_view id, std::size_t line, const wb::PointerEvent& e) { presses.push_back({std::string(id), line, e.button}); });
    int changes = 0;
    f.te.selectionChanged.connect([&] { ++changes; });
    f.te.setSelection({{0, 3}, {0, 3}});
    f.ctx.update(0);
    f.hold(fold);
    REQUIRE(presses.size() == 1);
    CHECK(presses[0].id == "folding");
    CHECK(presses[0].line == 2);
    CHECK(presses[0].button == 2);
    CHECK(changes == 0);
    CHECK(f.te.selections()[0] == TextSelection{{0, 3}, {0, 3}});
    CHECK_FALSE(shown(f.win));
    f.touch(A::Up, fold);
    CHECK(presses.size() == 1);
    CHECK_FALSE(f.te.isFolded(2));
}

TEST_CASE("more reaches go to definition while a service is open") {
    TouchFix f;
    auto svc = std::make_shared<HostService>();
    f.ed.addService(svc);
    f.hold(f.at({2, 4}));
    f.touch(A::Up, f.at({2, 4}));
    REQUIRE(f.te.selectedText() == "foo");
    wb::Widget* more_item = nullptr;
    for (const auto& c : f.win.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen() && p->typeName() == "EditBar") more_item = p;
    REQUIRE(more_item);
    // The bar's items are not widgets: find "More" by tapping the bar's rightmost item.
    const wb::Rect br = more_item->bounds();
    const wb::Vec2 more{br.x + br.w - 6, br.y + br.h / 2};
    f.touch(A::Down, more);
    f.touch(A::Up, more);
    wb::Menu* menu = f.te.contextMenu();
    REQUIRE(menu);
    REQUIRE(menu->isOpen());
    CHECK(itemNamed(*menu, "Go to Definition"));
}

// ---- the phone keyboard ------------------------------------------------------------------------

TEST_CASE("a CodeEditor turns autocorrect and capitals off") {
    CodeFixture f("x");
    f.te.focus();
    f.ctx.update(0);
    auto& sent = f.platform.textInputOptions;
    sent.clear();
    {
        CodeEditor ed(f.te, lua());
        CHECK_FALSE(f.te.autocorrect());
        CHECK(f.te.capitalization() == wb::Capitalization::Off);
        REQUIRE(sent.size() == 1);  // the focused editor's keyboard changes at once
        REQUIRE(sent.back().has_value());
        CHECK(*sent.back() == wb::TextInputOptions{.autocorrect = false, .capitalization = wb::Capitalization::Off});
    }
    // Detaching does not undo it.
    CHECK_FALSE(f.te.autocorrect());
    CHECK(f.te.capitalization() == wb::Capitalization::Off);
    // What the app sets afterwards counts, also for a second CodeEditor.
    f.te.setAutocorrect(true);
    CodeEditor again(f.te, lua());
    CHECK(f.te.autocorrect());
    CHECK(f.te.capitalization() == wb::Capitalization::Off);
}

TEST_CASE("a CodeEditor keeps what the app set") {
    CodeFixture f("x");
    SUBCASE("autocorrect, also at its default") {
        f.te.setAutocorrect(true);
        CodeEditor ed(f.te, lua());
        CHECK(f.te.autocorrect());
        CHECK(f.te.capitalization() == wb::Capitalization::Off);
    }
    SUBCASE("capitals, also at their default") {
        f.te.setCapitalization(wb::Capitalization::Default);
        CodeEditor ed(f.te, lua());
        CHECK_FALSE(f.te.autocorrect());
        CHECK(f.te.capitalization() == wb::Capitalization::Default);
    }
    SUBCASE("the kind and the return key") {
        f.te.setInputKind(wb::TextInputKind::Url).setReturnKey(wb::ReturnKey::Go);
        CodeEditor ed(f.te, lua());
        CHECK(f.te.inputKind() == wb::TextInputKind::Url);
        CHECK(f.te.returnKey() == wb::ReturnKey::Go);
    }
}

TEST_CASE("Enter submits in a CodeEditor, but not with the completion list open") {
    CodeFixture f("");
    auto svc = std::make_shared<HostService>();
    CodeEditor ed(f.te, lua());  // auto-indent on
    ed.addService(svc);
    int sends = 0;
    f.te.setEnterSubmits(true).onSubmit([&] { ++sends; });
    f.caret({0, 0});
    f.type("p");
    REQUIRE(svc->completions.size() == 1);
    wb::code::CompletionResult r;
    r.items.push_back({.label = "print"});
    svc->completionReplies[0](r);
    f.ctx.update(0);
    REQUIRE(ed.completionOpen());
    f.key(wb::Key::Enter);  // the list's: it accepts
    CHECK(sends == 0);
    CHECK(f.te.text() == "print");
    REQUIRE_FALSE(ed.completionOpen());
    f.key(wb::Key::Enter);
    CHECK(sends == 1);
    CHECK(f.te.text() == "print");
    // Shift+Enter is auto-indent's new line.
    f.te.setText("if a then");
    f.caret({0, 9});
    f.key(wb::Key::Enter, {.shift = true});
    CHECK(sends == 1);
    CHECK(f.te.text() == "if a then\n\t");
}
