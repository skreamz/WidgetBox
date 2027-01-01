// The texts of the edit bar and menu, the find bar, key names, prompts and BindingButton in
// another language, set before and while they show.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "menu_detail.hpp"
#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "touch_selection.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/text_search.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GamepadButton;
using wb::InputFamily;
using wb::Key;
using wb::PluralForm;
using wb::PointerAction;
using wb::PointerType;
using wb::SearchError;
using wb::StringId;
using wb::Strings;
using wb::detail::EditBar;

void put(Strings& s, StringId id, std::string text) { CHECK_FALSE(s.set(id, std::move(text))); }

Strings german() {
    Strings s;
    s.setLanguage("de");
    put(s, StringId::EditCut, "Ausschneiden");
    put(s, StringId::EditCopy, "Kopieren");
    put(s, StringId::EditMore, "Mehr");
    put(s, StringId::EditMenuUndo, "&R\u00fcckg\u00e4ngig");
    put(s, StringId::EditMenuCut, "&Ausschneiden");
    put(s, StringId::EditMenuCopy, "&Kopieren");
    put(s, StringId::EditMenuFind, "&Suchen...");
    put(s, StringId::FindName, "Suchleiste");
    put(s, StringId::FindPlaceholder, "Suchen");
    put(s, StringId::FindReplacePlaceholder, "Ersetzen durch");
    put(s, StringId::FindReplace, "Ersetzen");
    put(s, StringId::FindReplaceAll, "Alle ersetzen");
    put(s, StringId::FindReplaceAllTip, "Alle ersetzen ({shortcut})");
    put(s, StringId::FindMatchCase, "Gg");
    put(s, StringId::FindMatchCaseTip, "Gro\u00df/klein ({shortcut})");
    put(s, StringId::FindWholeWord, "GW");
    put(s, StringId::FindWholeWordTip, "Ganzes Wort ({shortcut})");
    put(s, StringId::FindCloseTip, "Schlie\u00dfen ({shortcut})");
    put(s, StringId::FindPreviousTip, "Vorheriger ({shortcut})");
    put(s, StringId::FindResults, "{count} Treffer");
    CHECK_FALSE(s.set(StringId::FindResults, PluralForm::One, "ein Treffer"));
    put(s, StringId::FindResultsSoFar, "mindestens {count} Treffer");
    put(s, StringId::FindNoResults, "Nichts gefunden");
    put(s, StringId::FindPosition, "{count}, Nummer {current}");
    put(s, StringId::FindPositionUnknown, "einer von {count}");
    put(s, StringId::FindReplaced, "{count} ersetzt");
    put(s, StringId::FindReplacedStopped, "{count} ersetzt (Suche abgebrochen)");
    put(s, StringId::FindErrorParenthesis, "Klammer fehlt bei {position}");
    put(s, StringId::KeyCtrl, "Strg");
    put(s, StringId::KeyShift, "Umschalt");
    put(s, StringId::KeyDelete, "Entf");
    put(s, StringId::ToolbarTip, "{name} [{shortcut}]");
    put(s, StringId::PromptXboxMenu, "Men\u00fc-Taste");
    put(s, StringId::PromptCross, "Kreuz");
    return s;
}

// Every text of the library between two marks.
Strings marked() {
    Strings s;
    for (const StringId id : Strings::all()) {
        const std::string one = Strings().get(id, PluralForm::One);
        put(s, id, "<" + std::string(Strings::english(id)) + ">");
        if (one != Strings::english(id)) CHECK_FALSE(s.set(id, PluralForm::One, "<" + one + ">"));
    }
    return s;
}

// The mono test font draws every glyph as the same quad, so a spy records what was shaped.
struct SpyFont : wb::MonoTestFont {
    std::set<std::string>* shaped;
    explicit SpyFont(std::set<std::string>* log) : shaped(log) {}
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped->emplace(t);
        return MonoTestFont::shape(t, family, size, scale, o);
    }
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{800, 500}});
    wb::Column& col = win.root().add<wb::Column>();

    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        platform.clipboard = "x";
        ctx.update(0);
    }
    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }
    void set(Strings s) {
        ctx.setStrings(std::move(s));
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void pointer(PointerAction a, wb::Vec2 p, int button, double dt = 0) {
        const PointerType type = button == 0 ? PointerType::Touch : PointerType::Mouse;
        ctx.queueEvent(win.id(), wb::PointerEvent{a, type, p, button, 1, 1, {}});
        ctx.update(dt);
    }
    // The accessible name and description of w, "name|description".
    std::string spoken(const wb::Widget& w) {
        const wb::AccessNode* n = ctx.accessibilityTree()->node({w.serial(), 0});
        return n ? n->info.name + "|" + n->info.description : std::string("(none)");
    }
};

// A widget whose children are made in its constructor, before it is in a window.
struct Composite : wb::Column {
    explicit Composite(const std::function<void(Composite&)>& build) { build(*this); }
};

struct EditorFixture : Fixture {
    wb::TextEdit& te = col.add<wb::TextEdit>();
    explicit EditorFixture(std::string_view text) {
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
        te.focus();
        ctx.update(0);
    }
    EditBar* openBar() {
        for (const auto& c : win.overlay().children())
            if (auto* b = dynamic_cast<EditBar*>(c.get()); b && b->isOpen()) return b;
        return nullptr;
    }
    wb::Menu& openMenu() {
        for (const auto& c : win.overlay().children())
            if (auto* m = dynamic_cast<wb::Menu*>(c.get()); m && m->isOpen()) return *m;
        FAIL("no menu is open");
        std::abort();
    }
    void hold(wb::Vec2 p) {
        pointer(PointerAction::Down, p, 0);
        ctx.update(0.6);
        pointer(PointerAction::Up, p, 0);
    }
    void rightClick(wb::Vec2 p) {
        pointer(PointerAction::Down, p, 2);
        pointer(PointerAction::Up, p, 2);
    }
    wb::TextFindBar& bar() {
        REQUIRE(te.findBar());
        return *te.findBar();
    }
    std::string status() { return bar().status().text(); }
    void find(std::string text) {
        bar().findField().selectAll();
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(text)});
        ctx.update(0);
        settle();
    }
    void settle() {
        ctx.update(wb::TextEdit::kFindDebounceSeconds);
        for (int i = 0; i < 1000 && !te.searchComplete(); ++i) ctx.update(0);
    }
};

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

wb::MenuItem* item(const wb::Menu& m, std::string_view text) {
    for (wb::MenuItem* it : all<wb::MenuItem>(m))
        if (it->text() == text) return it;
    return nullptr;
}

bool hasButton(const wb::Widget& w, std::string_view text, std::string_view tip) {
    return std::ranges::any_of(all<wb::Button>(w),
                               [&](wb::Button* b) { return b->text() == text && b->tooltip() == tip; });
}

std::vector<std::string> labels(const EditBar& b) {
    std::vector<std::string> out;
    for (const std::string_view l : b.itemLabels()) out.emplace_back(l);
    return out;
}

}  // namespace

TEST_CASE("the edit bar and the edit menu are translated") {
    EditorFixture f("alpha beta\ngamma");
    const wb::Vec2 word{30, 14};

    SUBCASE("the bar, opened before the change") {
        f.hold(word);
        EditBar* bar = f.openBar();
        REQUIRE(bar);
        CHECK(labels(*bar) == std::vector<std::string>{"Cut", "Copy", "Paste", "Select All", "More"});
        const float width = bar->bounds().w;
        const wb::TextRange selected = f.te.selections().front().range();
        CHECK_FALSE(selected.empty());
        f.set(german());
        REQUIRE(f.openBar() == bar);
        CHECK(labels(*bar) == std::vector<std::string>{"Ausschneiden", "Kopieren", "Paste", "Select All", "Mehr"});
        CHECK(bar->bounds().w == doctest::Approx(width + 13 * 8.4f));
        CHECK(bar->itemRect(0).w > bar->itemRect(1).w);
        CHECK(f.te.selections().front().range() == selected);
    }
    SUBCASE("the bar, opened after the change, painted between a change and its update") {
        f.set(german());
        f.hold(word);
        EditBar* bar = f.openBar();
        REQUIRE(bar);
        CHECK(labels(*bar).front() == "Ausschneiden");
        f.ctx.setStrings(Strings{});
        f.ctx.paintWindow(f.win);  // reads no text of the table that is gone
        CHECK(labels(*bar).front() == "Cut");
    }
    SUBCASE("the menu, opened after the change") {
        f.set(german());
        f.te.selectAll();
        f.rightClick(word);
        wb::Menu& m = f.openMenu();
        wb::MenuItem* cut = item(m, "Ausschneiden");
        REQUIRE(cut);
        CHECK(cut->mnemonic() == U'A');
        CHECK(cut->shortcutText() == "Strg+X");
        CHECK(item(m, "Paste"));  // not translated: English
        f.key(Key::K);            // the translated mnemonic
        CHECK_FALSE(m.isOpen());
        CHECK(f.platform.clipboard == "alpha beta\ngamma");
    }
    SUBCASE("the menu, open during the change") {
        f.te.onContextMenuOpening([](wb::Menu& m, wb::TextPosition) { m.addAction("&Undo", [] {}); });
        f.rightClick(word);
        wb::Menu& m = f.openMenu();
        f.key(Key::Down);
        const auto items = all<wb::MenuItem>(m);
        wb::MenuItem* cut = item(m, "Cut");
        REQUIRE(cut);
        CHECK(cut->mnemonic() == U't');
        REQUIRE(cut->hasFocus());
        const float width = m.bounds().w;
        f.set(german());
        CHECK(m.isOpen());
        CHECK(all<wb::MenuItem>(m) == items);
        CHECK(cut->text() == "Ausschneiden");
        CHECK(cut->mnemonic() == U'A');
        CHECK(cut->hasFocus());
        CHECK(cut->shortcutText() == "Strg+X");
        CHECK(items.front()->text() == "R\u00fcckg\u00e4ngig");
        CHECK(items.back()->text() == "Undo");  // the app's own item
        CHECK(m.bounds().w > width);
        CHECK(f.spoken(*cut) == "Ausschneiden|Strg+X");
        f.set(Strings{});
        CHECK(cut->text() == "Cut");
        CHECK(m.bounds().w == width);
    }
}

TEST_CASE("a menu filled before it is in a window is translated when it opens") {
    Fixture f;
    f.set(german());
    wb::Menu* menu = nullptr;
    wb::MenuItem* own = nullptr;
    f.col.add<Composite>([&](Composite& c) {
        menu = &c.add<wb::Menu>();
        own = &wb::detail::OwnMenuItem::add(*menu, StringId::EditMenuCut, [] {});
        menu->addAction("Cu&t", [] {});
        CHECK(own->text() == "Cut");
    });
    menu->moveTo(f.win.overlay());
    f.ctx.update(0);
    menu->showAt(f.col, {10, 10});
    f.ctx.update(0);
    REQUIRE(menu->isOpen());
    CHECK(own->text() == "Ausschneiden");
    CHECK(own->mnemonic() == U'A');
    CHECK(item(*menu, "Cut"));  // the app's
}

TEST_CASE("the find bar is translated while open") {
    EditorFixture f("one two one\none one one");
    f.te.openFind(true);
    f.ctx.update(0);
    f.find("one");
    wb::TextField& field = f.bar().findField();

    SUBCASE("English is as it always was") {
        CHECK(field.placeholder() == "Find");
        CHECK(f.bar().replaceField().placeholder() == "Replace");
        CHECK(hasButton(f.bar(), "Aa", "Match case (Alt+C)"));
        CHECK(hasButton(f.bar(), "W", "Whole word (Alt+W)"));
        CHECK(hasButton(f.bar(), ".*", "Regular expression (Alt+R)"));
        CHECK(hasButton(f.bar(), "\u00d7", "Close (Escape)"));
        CHECK(hasButton(f.bar(), "\u2191", "Previous match (Shift+Enter)"));
        CHECK(hasButton(f.bar(), "\u2193", "Next match (Enter)"));
        CHECK(hasButton(f.bar(), "Replace", "Replace (Enter)"));
        CHECK(hasButton(f.bar(), "Replace All", "Replace all (Ctrl+Alt+Enter)"));
        CHECK(f.spoken(f.bar()) == "Find|");
        CHECK(f.status() == "5 results");
        f.te.findNext();
        f.ctx.update(0);
        CHECK(f.status() == "1 of 5");
    }
    SUBCASE("the texts change, and what the user did stays") {
        f.te.findNext();
        f.ctx.update(0);
        const auto selections = f.te.selections();
        field.setSelection(1, 2);
        REQUIRE(field.hasFocus());
        f.set(german());
        CHECK(field.placeholder() == "Suchen");
        CHECK(f.bar().replaceField().placeholder() == "Ersetzen durch");
        CHECK(hasButton(f.bar(), "Gg", "Gro\u00df/klein (Alt+C)"));
        CHECK(hasButton(f.bar(), "GW", "Ganzes Wort (Alt+W)"));
        CHECK(hasButton(f.bar(), "\u00d7", "Schlie\u00dfen (Esc)"));
        CHECK(hasButton(f.bar(), "\u2191", "Vorheriger (Umschalt+Enter)"));
        CHECK(hasButton(f.bar(), "Ersetzen", "Replace (Enter)"));
        CHECK(hasButton(f.bar(), "Alle ersetzen", "Alle ersetzen (Strg+Alt+Enter)"));
        CHECK(f.spoken(f.bar()) == "Suchleiste|");
        CHECK(f.status() == "5, Nummer 1");
        CHECK(field.text() == "one");
        CHECK(field.selectedText() == "n");
        CHECK(field.hasFocus());
        CHECK(f.te.searchMatches().size() == 5);
        CHECK(f.te.selections() == selections);
        f.set(Strings{});
        CHECK(field.placeholder() == "Find");
        CHECK(f.status() == "1 of 5");
    }
    SUBCASE("a count in each of its forms") {
        f.set(german());
        CHECK(f.status() == "5 Treffer");
        f.find("two");
        CHECK(f.status() == "ein Treffer");
        f.set(Strings{});
        CHECK(f.status() == "1 result");
        f.set(german());
        f.find("three");
        CHECK(f.status() == "Nichts gefunden");
    }
    SUBCASE("a replacement's note") {
        f.te.replaceAll("x");
        CHECK(f.status() == "Replaced 5");
        f.set(german());
        CHECK(f.status() == "5 ersetzt");
    }
    SUBCASE("what the app set stays, also when it is the English text") {
        field.setPlaceholder("Find");
        f.bar().replaceField().setPlaceholder("New text");
        wb::Button* close = nullptr;
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "\u00d7") close = b;
        REQUIRE(close);
        static_cast<wb::Widget*>(close)->setTooltip("Close (Escape)");
        wb::Button* replace = nullptr;
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "Replace") replace = b;
        REQUIRE(replace);
        replace->setText("Replace");
        f.bar().status().setText("5 results");
        f.set(german());
        CHECK(field.placeholder() == "Find");
        CHECK(f.bar().replaceField().placeholder() == "New text");
        CHECK(close->tooltip() == "Close (Escape)");
        CHECK(replace->text() == "Replace");
        CHECK(f.status() == "5 results");
        f.te.closeFind();
        f.te.openFind(true);
        f.ctx.update(0);
        CHECK(field.placeholder() == "Find");
        CHECK(f.status() == "5 Treffer");  // the bar's again, as before with a new count
    }
    SUBCASE("a button that the app took out is left alone") {
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "\u00d7" || b->text() == "Replace All") b->remove(wb::Transition::Immediate);
        f.ctx.update(0);
        f.set(german());
        CHECK(hasButton(f.bar(), "Ersetzen", "Replace (Enter)"));
    }
    SUBCASE("a toggle, a field or the status that the app took out is left alone") {
        wb::Widget* gone = nullptr;
        SUBCASE("the first toggle") {
            for (wb::Button* b : all<wb::Button>(f.bar()))
                if (b->text() == "Aa") gone = b;
        }
        SUBCASE("the find field") { gone = &field; }
        SUBCASE("the replace field") { gone = &f.bar().replaceField(); }
        SUBCASE("the status") { gone = &f.bar().status(); }
        REQUIRE(gone);
        const bool replaceGone = gone == &f.bar().replaceField();
        gone->remove(wb::Transition::Immediate);
        f.ctx.update(0);
        f.set(german());
        CHECK(hasButton(f.bar(), "GW", "Ganzes Wort (Alt+W)"));
        // The rest of the bar works on, with what is left of it.
        const std::string text = f.te.text();
        f.te.focus();
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "GW") b->focus();
        f.key(Key::C, {.alt = true});
        f.key(Key::F, {.ctrl = true, .primary = true});
        f.key(Key::H, {.ctrl = true, .primary = true});
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "GW") b->focus();
        f.key(Key::Enter, {.ctrl = true, .alt = true, .primary = true});
        if (replaceGone) CHECK(f.te.text() == text);  // no field says what to put there
        f.te.setSearch("two", {});
        f.te.closeFind();
        f.te.openFind(true);
        f.ctx.update(0);
        CHECK(f.te.searchPattern() == "two");
        CHECK(f.te.searchMatches().size() == 1);
    }
    SUBCASE("closed during the change, and opened after it") {
        f.te.closeFind();
        f.set(german());
        f.te.openFind();
        f.ctx.update(0);
        CHECK(field.placeholder() == "Suchen");
        CHECK(f.status() == "5 Treffer");
    }
    SUBCASE("a tooltip that shows follows") {
        wb::Button* up = nullptr;
        for (wb::Button* b : all<wb::Button>(f.bar()))
            if (b->text() == "\u2191") up = b;
        REQUIRE(up);
        f.win.showTooltip(*up);
        f.ctx.update(0);
        f.set(german());
        REQUIRE(f.win.tooltipAnchor() == up);
        const auto over = f.win.overlay().children();
        CHECK(std::ranges::any_of(over, [](const auto& c) {
            return c->role() == wb::Role::Tooltip && c->label() == "Vorheriger (Umschalt+Enter)";
        }));
    }
}

TEST_CASE("the find bar works on without a row that the app took out") {
    EditorFixture f("one two one");
    f.te.openFind(true);
    f.ctx.update(0);
    f.find("one");
    const auto rows = [&] { return f.bar().children().size(); };
    REQUIRE(rows() == 3);
    const auto take = [&](std::size_t i) { f.bar().children()[i]->remove(wb::Transition::Immediate); };
    bool replaces = true;
    std::size_t left = 2;
    SUBCASE("the find row") { take(0); }
    SUBCASE("the row of the status") { take(1); }
    SUBCASE("the replace row") {
        take(2);
        replaces = false;
    }
    SUBCASE("the find row and the replace row") {
        take(2);
        take(0);
        replaces = false;
        left = 1;
    }
    SUBCASE("all of them") {
        take(2);
        take(1);
        take(0);
        replaces = false;
        left = 0;
    }
    f.ctx.update(0);
    REQUIRE(rows() == left);
    CHECK(f.bar().replaceShown() == replaces);
    // What is left lies inside the bar.
    const wb::Rect box = f.bar().bounds();
    for (const auto& row : f.bar().children()) {
        CHECK(row->bounds().w > 0);
        CHECK(row->bounds().x >= box.x);
        CHECK(row->bounds().x + row->bounds().w <= box.x + box.w + 0.01f);
        CHECK(row->bounds().y + row->bounds().h <= box.y + box.h + 0.01f);
    }
    f.set(german());
    f.te.setReadOnly(true);  // hides the replace row
    f.ctx.update(0);
    f.te.setReadOnly(false);
    f.te.closeFind();
    f.te.openFind(true);
    f.ctx.update(0);
    f.ctx.render();
    CHECK(f.bar().replaceShown() == replaces);
    f.te.focus();
    f.key(Key::H, {.ctrl = true, .primary = true});
    f.key(Key::F3);
    f.te.setSearch("two", {});
    f.settle();
    CHECK(f.te.searchMatches().size() == 1);
}

TEST_CASE("the find bar's marks are whole in a narrow editor") {
    EditorFixture f("one two one");
    f.te.layout().stretch = 0;
    f.te.layout().crossAlign = wb::Align::Start;
    f.te.layout().preferred = wb::Size{330, 200};
    Strings s;
    for (const StringId id : Strings::all()) {
        const std::string text(Strings::english(id));
        if (Strings::key(id).starts_with("find.") && text.find('{') == std::string::npos) put(s, id, text + text);
    }
    f.te.openFind(true);
    f.set(std::move(s));
    REQUIRE(f.te.bounds().w == doctest::Approx(330));
    constexpr float kNone = std::numeric_limits<float>::infinity();
    int marks = 0;
    for (wb::Button* b : all<wb::Button>(f.bar())) {
        CAPTURE(b->text());
        const bool cut = b->measure({kNone, kNone}).w > b->bounds().w + 0.01f;
        if (b->text() == "\u00d7" || b->text() == "\u2191" || b->text() == "\u2193") {
            ++marks;
            CHECK_FALSE(cut);
        }
        // Words may be cut: the tooltip says them.
        if (cut) CHECK_FALSE(b->tooltip().empty());
        CHECK(b->bounds().x + b->bounds().w <= f.bar().bounds().x + f.bar().bounds().w);
    }
    CHECK(marks == 3);
}

TEST_CASE("a tooltip of the find bar whose content sets other strings while it is worded again") {
    EditorFixture f("a");
    f.te.openFind(true);
    f.ctx.update(0);
    wb::Button* toggle = nullptr;
    for (wb::Button* b : all<wb::Button>(f.bar()))
        if (b->text() == "Aa") toggle = b;
    REQUIRE(toggle);
    int made = 0;
    static_cast<wb::Widget*>(toggle)->setTooltipContent([&] {
        if (++made == 2) f.ctx.setStrings(german());
        return std::make_unique<wb::Label>("content");
    });
    f.win.showTooltip(*toggle);
    f.ctx.update(0);
    REQUIRE(made == 1);
    f.set(marked());
    REQUIRE(made >= 2);
    f.ctx.update(0);
    CHECK(hasButton(f.bar(), "Alle ersetzen", "Alle ersetzen (Strg+Alt+Enter)"));
    CHECK(hasButton(f.bar(), "\u00d7", "Schlie\u00dfen (Esc)"));
}

TEST_CASE("a find bar made before its editor is in a window is translated") {
    Fixture f;
    f.set(german());
    wb::TextEdit* te = nullptr;
    f.col.add<Composite>([&](Composite& c) {
        te = &c.add<wb::TextEdit>();
        te->setText("a");
        te->openFind();
        CHECK(te->findBar()->findField().placeholder() == "Find");
    });
    const wb::TextEdit& in = *te;
    f.ctx.update(0);
    CHECK(in.findBar()->findField().placeholder() == "Suchen");
    CHECK(hasButton(*in.findBar(), "\u2191", "Vorheriger (Umschalt+Enter)"));
}

TEST_CASE("the find bar's tooltips follow the Apple modifiers") {
    EditorFixture f("a");
    f.te.openFind(true);
    f.ctx.update(0);
    f.ctx.setAppleModifiers(true);
    f.te.invalidateLayout();
    f.bar().invalidateLayout();
    f.ctx.update(0);
    CHECK(hasButton(f.bar(), "Aa", "Match case (\u2325C)"));
    CHECK(hasButton(f.bar(), "Replace All", "Replace all (\u2325\u2318Enter)"));
    CHECK(hasButton(f.bar(), "\u00d7", "Close (Escape)"));
}

TEST_CASE("the note of a replacement that stopped early is translated") {
    // A plain search takes a step a byte, the cheapest there is: one long line, out of
    // view, spends the budget.
    EditorFixture f("a\na\n" + std::string(100, '\n') + std::string(wb::SearchPattern::kStepBudget, '-') + "\na");
    f.te.openFind(true);
    f.te.setSearch("a", {.caseSensitive = true});
    REQUIRE(f.te.replaceAll("x") == 2);
    CHECK(f.status() == "Replaced 2 (search stopped early)");
    f.set(german());
    CHECK(f.status() == "2 ersetzt (Suche abgebrochen)");
}

TEST_CASE("the find bar's counts past the limit are translated") {
    std::string text;
    for (int i = 0; i < 401; ++i) text += std::string(50, 'a') + "\n";
    EditorFixture f(text);
    f.te.openFind();
    f.ctx.update(0);
    f.find("a");
    CHECK(f.status() == "20000+ results");
    f.set(german());
    CHECK(f.status() == "mindestens 20000+ Treffer");
    f.te.findNext();
    f.ctx.update(0);
    CHECK(f.status() == "20000+, Nummer 1");
    f.te.setSelection({{400, 0}, {400, 0}});
    f.te.findNext();
    f.ctx.update(0);
    CHECK(f.status() == "einer von 20000+");
    f.set(Strings{});
    CHECK(f.status() == "? of 20000+");
}

TEST_CASE("every search error has a code and a text of its own") {
    struct Case {
        std::string pattern;
        SearchError code;
        std::size_t position;
        std::string english;
    };
    std::string deep;
    for (int i = 0; i < 101; ++i) deep += '(';
    const std::vector<Case> cases{
        {"a", SearchError::NoError, 0, ""},
        {"x(a", SearchError::UnbalancedParenthesis, 1, "Unbalanced parenthesis at 1"},
        {"ab)", SearchError::UnbalancedParenthesis, 2, "Unbalanced parenthesis at 2"},
        {"a|*", SearchError::NothingToRepeat, 2, "Nothing to repeat at 2"},
        {"a{1001}", SearchError::RepeatTooLarge, 1, "Repeat count too large at 1"},
        {"a{3,2}", SearchError::InvalidRepeatRange, 1, "Invalid repeat range at 1"},
        {deep, SearchError::NestedTooDeeply, 100, "Pattern nested too deeply at 100"},
        {"ab\\", SearchError::TrailingBackslash, 2, "Trailing backslash at 2"},
        {"\\q", SearchError::InvalidEscape, 0, "Invalid escape at 0"},
        {"a[b", SearchError::UnterminatedClass, 1, "Unterminated character class at 1"},
        {"[z-a]", SearchError::InvalidRange, 1, "Invalid range at 1"},
        {"(abcde){1000}", SearchError::TooComplex, 0, "Pattern too complex"},
    };
    EditorFixture f("a");
    f.te.openFind();
    f.ctx.update(0);
    f.key(Key::R, {.alt = true});
    std::set<std::string> shown;
    for (const Case& c : cases) {
        CAPTURE(c.pattern);
        const wb::SearchPattern p(c.pattern, {.regex = true});
        CHECK(p.errorCode() == c.code);
        CHECK(p.errorPosition() == c.position);
        CHECK(p.error() == c.english);
        CHECK(p.valid() == (c.code == SearchError::NoError));
        if (c.code == SearchError::NoError) continue;
        f.te.setSearch(c.pattern, {.regex = true});
        f.set(marked());
        CHECK(f.status() == "<" + c.english + ">");
        CHECK(f.bar().status().tag() == "find-error");
        CHECK(p.error() == c.english);
        f.set(Strings{});
        CHECK(f.status() == c.english);
    }
    f.te.setSearch("x(a", {.regex = true});
    f.set(german());
    CHECK(f.status() == "Klammer fehlt bei 1");
}

TEST_CASE("shortcut names are shown translated in menus, tooltips, prompts and rich text") {
    Fixture f;
    const auto shortcut = *wb::Shortcut::parse("Ctrl+Delete");
    wb::Command& cmd = f.ctx.commands().add("wipe", "&Wipe", shortcut);
    wb::Toolbar& tools = f.col.add<wb::Toolbar>();
    wb::ToolButton& tool = tools.addCommand(cmd);
    wb::ToolButton& named = tools.addCommand(cmd);
    static_cast<wb::Widget&>(named).setTooltip("Wipe (Ctrl+Del)");  // the app's, in the same words
    wb::ButtonPrompt& prompt = f.col.add<wb::ButtonPrompt>(shortcut);
    wb::Label& label = f.col.add<wb::Label>("");
    label.setRichText(wb::RichText::parse("Press [prompt=Ctrl+Delete] or [prompt=Start]"));
    wb::Label& plain = f.col.add<wb::Label>("");
    plain.setRichText(wb::RichText::parse("Ctrl+Del"));
    wb::Button& tipped = f.col.add<wb::Button>("b");
    tipped.setTooltip(wb::RichText::parse("With [prompt=Ctrl+Delete]"));
    wb::Menu& menu = f.win.overlay().add<wb::Menu>();
    wb::MenuItem& entry = menu.addCommand(cmd);
    menu.showAt(f.win.root(), {10, 10});
    f.ctx.update(0);
    CHECK(tool.tooltip() == "Wipe (Ctrl+Del)");
    CHECK(prompt.accessibleName() == "Ctrl+Del");
    CHECK(label.text() == "Press Ctrl+Del or Menu");
    CHECK(tipped.tooltip() == "With Ctrl+Del");
    CHECK(entry.shortcutText() == "Ctrl+Del");
    const float promptWidth = prompt.measure({800, 500}).w;
    const float menuWidth = menu.bounds().w;

    std::set<std::string> shaped;
    f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
    f.set(german());
    shaped.clear();
    f.ctx.paintWindow(f.win);
    CHECK(tool.tooltip() == "Wipe [Strg+Entf]");
    CHECK(named.tooltip() == "Wipe (Ctrl+Del)");
    CHECK(prompt.accessibleName() == "Strg+Entf");
    CHECK(prompt.measure({800, 500}).w == doctest::Approx(promptWidth + 8.4f));
    CHECK(label.text() == "Press Strg+Entf or Men\u00fc-Taste");
    CHECK(plain.text() == "Ctrl+Del");
    CHECK(tipped.tooltip() == "With Strg+Entf");
    CHECK(entry.shortcutText() == "Strg+Entf");
    CHECK(menu.isOpen());
    CHECK(menu.bounds().w == doctest::Approx(menuWidth + 8.4f));
    CHECK(f.spoken(entry) == "Wipe|Strg+Entf");
    CHECK(f.spoken(label) == "Press Strg+Entf or Men\u00fc-Taste|");
    CHECK(f.spoken(tipped) == "b|With Strg+Entf");
    CHECK(shaped.contains("Strg+Entf"));
    CHECK_FALSE(shaped.contains("Ctrl+Del"));

    // Added after the change, and texts made before the widget was in a window.
    wb::ToolButton& late = tools.addCommand(cmd);
    wb::Label* joined = nullptr;
    f.col.add<Composite>([&](Composite& c) {
        joined = &c.add<wb::Label>("");
        joined->setRichText(wb::RichText::parse("[prompt=Ctrl+Delete]"));
        CHECK(joined->text() == "Ctrl+Del");
    });
    f.ctx.update(0);
    CHECK(late.tooltip() == "Wipe [Strg+Entf]");
    CHECK(joined->text() == "Strg+Entf");
    // Read before the update that tells the widgets.
    f.ctx.setStrings(Strings{});
    CHECK(prompt.accessibleName() == "Ctrl+Del");
    CHECK(label.text() == "Press Ctrl+Del or Menu");
    CHECK(tipped.tooltip() == "With Ctrl+Del");
}

TEST_CASE("the toolbar's overflow button is translated") {
    Fixture f;
    wb::Toolbar& tools = f.col.add<wb::Toolbar>();
    tools.layout().crossAlign = wb::Align::Start;
    tools.layout().maxSize.w = 60;
    f.set(marked());
    for (const char* id : {"first", "second", "third"}) tools.addCommand(f.ctx.commands().add(id, id));
    f.ctx.update(0);
    wb::ToolbarOverflow* more = tools.overflowButton();
    REQUIRE(more);
    CHECK(more->tooltip() == "<More>");
    CHECK(f.spoken(*more) == "<More>|");
    f.set(Strings{});
    CHECK(more->tooltip() == "More");
    more->setTooltip("More");
    f.set(marked());
    CHECK(more->tooltip() == "More");
}

TEST_CASE("a menu that nothing names is translated") {
    Fixture f;
    wb::Menu& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("a", [] {});
    menu.showAt(f.win.root(), {10, 10});
    f.ctx.update(0);
    CHECK(f.spoken(menu) == "Menu|");
    f.set(marked());
    CHECK(f.spoken(menu) == "<Menu>|");
}

TEST_CASE("prompt names are translated") {
    struct Case {
        InputFamily family;
        GamepadButton button;
        std::string shown;  // empty: a drawn shape
        std::string spoken;
    };
    const std::vector<Case> words{
        {InputFamily::Xbox, GamepadButton::Start, "Menu", "Menu"},
        {InputFamily::Xbox, GamepadButton::Back, "View", "View"},
        {InputFamily::Xbox, GamepadButton::Guide, "Guide", "Guide"},
        {InputFamily::Xbox, GamepadButton::Misc, "Share", "Share"},
        {InputFamily::Gamepad, GamepadButton::Touchpad, "Pad", "Pad"},
        {InputFamily::PlayStation, GamepadButton::Start, "Options", "Options"},
        {InputFamily::PlayStation, GamepadButton::Back, "Share", "Share"},
        {InputFamily::PlayStation, GamepadButton::Misc, "Mic", "Mic"},
        {InputFamily::PlayStation, GamepadButton::Touchpad, "Pad", "Pad"},
        {InputFamily::Nintendo, GamepadButton::Guide, "Home", "Home"},
        {InputFamily::Nintendo, GamepadButton::Misc, "Capture", "Capture"},
        {InputFamily::PlayStation, GamepadButton::A, "", "Cross"},
        {InputFamily::PlayStation, GamepadButton::B, "", "Circle"},
        {InputFamily::PlayStation, GamepadButton::X, "", "Square"},
        {InputFamily::PlayStation, GamepadButton::Y, "", "Triangle"},
        {InputFamily::Xbox, GamepadButton::DPadUp, "", "D-pad Up"},
        {InputFamily::PlayStation, GamepadButton::DPadDown, "", "D-pad Down"},
        {InputFamily::Nintendo, GamepadButton::DPadLeft, "", "D-pad Left"},
        {InputFamily::Gamepad, GamepadButton::DPadRight, "", "D-pad Right"},
    };
    // What is printed on the button is the same in every language.
    const std::vector<Case> printed{
        {InputFamily::Xbox, GamepadButton::A, "A", "A"},
        {InputFamily::Xbox, GamepadButton::LeftShoulder, "LB", "LB"},
        {InputFamily::PlayStation, GamepadButton::RightTrigger, "R2", "R2"},
        {InputFamily::PlayStation, GamepadButton::Guide, "PS", "PS"},
        {InputFamily::Nintendo, GamepadButton::LeftTrigger, "ZL", "ZL"},
        {InputFamily::Nintendo, GamepadButton::Start, "+", "+"},
    };
    const auto check = [&](const Case& c, bool translated) {
        std::set<std::string> shaped;
        Fixture f;
        f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
        CAPTURE(c.spoken);
        const auto text = [&](const std::string& s) { return translated && !s.empty() ? "<" + s + ">" : s; };
        wb::ButtonPrompt& p = f.col.add<wb::ButtonPrompt>(c.button);
        p.setFamily(c.family);
        wb::ButtonPrompt& own = f.col.add<wb::ButtonPrompt>(c.button, "Jump");
        own.setFamily(c.family);
        const std::string api(wb::gamepadButtonName(c.button));
        f.set(Strings{});
        CHECK(p.accessibleName() == c.spoken);
        f.set(marked());
        shaped.clear();
        f.ctx.paintWindow(f.win);
        CHECK(p.accessibleName() == text(c.spoken));
        CHECK(f.spoken(p) == text(c.spoken) + "|");
        CHECK(own.accessibleName() == "Jump");
        if (!c.shown.empty()) CHECK(shaped.contains(text(c.shown)));
        CHECK(wb::gamepadButtonName(c.button) == api);
    };
    for (const Case& c : words) check(c, true);
    for (const Case& c : printed) check(c, false);
}

TEST_CASE("the app's capturing text stays") {
    Fixture f;
    wb::BindingButton& b = f.col.add<wb::BindingButton>(GamepadButton::A);
    f.ctx.update(0);
    CHECK(b.capturingText() == "Press a button\u2026");

    SUBCASE("without one the text follows, also while it captures") {
        b.focus();
        f.key(Key::Enter);
        REQUIRE(b.capturing());
        CHECK(b.text() == "Press a button\u2026");
        f.set(marked());
        CHECK(b.capturing());
        CHECK(b.text() == "<Press a button\u2026>");
        CHECK(b.capturingText() == "<Press a button\u2026>");
        CHECK(f.spoken(b) == "A|<Press a button\u2026>");
    }
    SUBCASE("a reference to it outlives the table, and shows what the text is now") {
        f.set(marked());
        const std::string& kept = b.capturingText();
        f.ctx.setStrings(Strings{});             // frees the table
        CHECK(kept == "<Press a button\u2026>");  // before the update
        f.ctx.update(0);
        CHECK(kept == "Press a button\u2026");
        b.setCapturingText("Press!");
        CHECK(kept == "Press!");
        CHECK(&b.capturingText() == &kept);
    }
    SUBCASE("set in the default's own words") {
        b.setCapturingText("Press a button\u2026");
        b.focus();
        f.key(Key::Enter);
        REQUIRE(b.capturing());
        f.set(marked());
        CHECK(b.text() == "Press a button\u2026");
        CHECK(b.capturingText() == "Press a button\u2026");
    }
    SUBCASE("set while it captures") {
        b.focus();
        f.key(Key::Enter);
        b.setCapturingText("Press!");
        CHECK(b.text() == "Press!");
        f.set(marked());
        CHECK(b.text() == "Press!");
    }
}
