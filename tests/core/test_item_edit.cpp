// Editing in place in ListView, TreeView and GridView (ItemView::setEditable).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/access_binding.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemKey;
using wb::Key;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::TextField;
using Ended = std::tuple<ItemKey, std::size_t, bool>;
using Strings = std::vector<std::string>;

constexpr Modifiers kShift{.shift = true};

// A StringListModel that counts commits, may refuse them, and may run a hook inside one.
struct EditModel : wb::StringListModel {
    using StringListModel::StringListModel;
    int commits = 0;
    std::function<std::optional<std::string>(const std::string&)> refuse;
    std::function<void()> inCommit;
    std::function<bool(std::size_t)> can;

    bool canEdit(std::size_t row, std::size_t column) const override {
        return StringListModel::canEdit(row, column) && (!can || can(row));
    }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text) override {
        ++commits;
        if (inCommit) inCommit();
        if (refuse)
            if (auto r = refuse(text)) return r;
        return StringListModel::commitEdit(row, column, std::move(text));
    }
    Strings all() const {
        Strings v;
        for (std::size_t i = 0; i < rowCount(); ++i) v.push_back(at(i));
        return v;
    }
};

std::optional<std::string> refuseEmpty(const std::string& t) {
    return t.empty() ? std::optional<std::string>("Give it a name") : std::nullopt;
}

// Counts the keys that reach it from below.
struct KeyPanel : wb::Panel {
    std::vector<Key> keys;
    bool handleEvent(const wb::Event& e) override {
        if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return Panel::handleEvent(e);
    }
};

// A 300 x 200 window: the view under test (20-unit rows), 160 high, above a button.
template <class View>
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    KeyPanel& panel = win.root().template add<KeyPanel>();
    wb::Column& column = panel.add<wb::Column>();
    View* view = &column.add<View>();
    wb::Button& other = column.add<wb::Button>("Other");
    std::vector<Ended> ended;
    std::vector<std::pair<ItemKey, std::size_t>> started;
    std::vector<ItemKey> activations;
    int errors = 0;
    wb::ScopedConnection viewGone;

    Fixture() {
        ctx.setAppleModifiers(false);
        view->layout().preferred = wb::Size{300, 160};
        view->setRowHeight(20);
        view->setEditable(true);
        view->editStarted.connect([this](ItemKey k, std::size_t c, TextField&) { started.emplace_back(k, c); });
        view->editEnded.connect([this](ItemKey k, std::size_t c, bool ok) { ended.emplace_back(k, c, ok); });
        view->activated.connect([this](ItemKey k) { activations.push_back(k); });
        viewGone = view->destroyed.connect([this] { view = nullptr; });
        ctx.feedback.connect([this](wb::UiFeedback f, wb::Widget*) { errors += f == wb::UiFeedback::Error ? 1 : 0; });
    }
    void update() { ctx.update(0); }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    // Types over the selection (the whole text, right after the edit began).
    void type(const std::string& text) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{text});
        ctx.update(0);
    }
    void compose(const std::string& text) {
        ctx.queueEvent(win.id(), wb::TextEditingEvent{text});
        ctx.update(0);
    }
    void clearText() {
        editor()->selectAll();
        key(Key::Backspace);
    }
    void pointer(PointerAction a, wb::Vec2 p, int button = 0, int clicks = 1, PointerType t = PointerType::Mouse) {
        wb::PointerEvent e{a, t, p, button, 0};
        e.clicks = a == PointerAction::Down ? clicks : 0;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    }
    void click(wb::Vec2 p, int clicks = 1, PointerType t = PointerType::Mouse) {
        pointer(PointerAction::Down, p, 0, clicks, t);
        pointer(PointerAction::Up, p, 0, 1, t);
    }
    void doubleClick(wb::Vec2 p) {
        click(p, 1);
        click(p, 2);
    }
    wb::Vec2 row(std::size_t i) const {
        const wb::Rect r = view->itemRect(i);
        return {r.x + 100, r.y + r.h / 2};
    }
    // The editor's field, null without one.
    TextField* editor() const {
        if (!view) return nullptr;
        for (const auto& c : view->children())
            if (auto* f = dynamic_cast<TextField*>(c.get())) return f;
        return nullptr;
    }
    // Removes the view (at the end of the dispatch, as remove() does).
    void destroyView() {
        if (view) view->remove(wb::Transition::Immediate);
    }
};

struct ListFixture : Fixture<wb::ListView> {
    std::shared_ptr<EditModel> model;
    explicit ListFixture(Strings rows = {"one", "two"}) : model(std::make_shared<EditModel>(std::move(rows))) {
        view->setModel(model);
        update();
        view->focus();
        update();
    }
    void edit(ItemKey k, const std::string& text) {
        REQUIRE(view->beginEdit(k));
        type(text);
        REQUIRE(editor());
        REQUIRE(editor()->text() == text);
    }
};

struct TreeFixture : Fixture<wb::TreeView> {
    std::shared_ptr<wb::TreeStore> store = std::make_shared<wb::TreeStore>();
    ItemKey a = store->add(wb::kRootItem, "a"), a1 = store->add(a, "a1"), a2 = store->add(a, "a2"),
            b = store->add(wb::kRootItem, "b");
    TreeFixture() {
        view->setModel(store);
        update();
        view->focus();
        update();
    }
};

Strings numbered(std::size_t n) {
    Strings v;
    for (std::size_t i = 0; i < n; ++i) v.push_back("r" + std::to_string(i));
    return v;
}

// What a screen reader reads as the widget's name.
std::string nameOf(const wb::Widget* w) {
    REQUIRE(w);
    wb::AccessInfo info;
    w->describeAccessibilityInto(info);
    return info.name;
}

bool near(float a, float b) { return std::abs(a - b) < 0.01f; }

}  // namespace

TEST_CASE("F2 edits the current row and Enter commits") {
    ListFixture f;
    f.key(Key::Down);
    f.key(Key::F2);
    REQUIRE(f.view->editing());
    REQUIRE(f.editor());
    CHECK(f.started == std::vector<std::pair<ItemKey, std::size_t>>{{0, 0}});
    CHECK(f.editor()->hasFocus());
    CHECK(f.editor()->text() == "one");
    CHECK(f.editor()->selectedText() == "one");
    f.type("zwei");
    CHECK(f.model->at(0) == "one");
    f.key(Key::Enter);
    CHECK(f.model->all() == Strings{"zwei", "two"});
    CHECK(f.ended == std::vector<Ended>{{0, 0, true}});
    CHECK_FALSE(f.view->editing());
    CHECK_FALSE(f.editor());
    CHECK(f.view->hasFocus());
    CHECK(f.view->current() == ItemKey{0});
    CHECK(f.activations.empty());
    CHECK(f.panel.keys == std::vector<Key>{Key::F2});  // offered to the ancestors, as before a binding
}

TEST_CASE("Escape cancels an edit") {
    ListFixture f;
    f.edit(1, "changed");
    f.panel.keys.clear();
    f.key(Key::Escape);
    CHECK(f.panel.keys.empty());
    CHECK(f.model->all() == Strings{"one", "two"});
    CHECK(f.model->commits == 0);
    CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
    CHECK_FALSE(f.editor());
    CHECK(f.view->hasFocus());
    CHECK(f.view->current() == ItemKey{1});
}

TEST_CASE("unchanged text ends as cancelled") {
    ListFixture f({"one", "tab\there"});
    REQUIRE(f.view->beginEdit(0));
    f.key(Key::Enter);
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    // The field turns a tab into a space: still unchanged.
    REQUIRE(f.view->beginEdit(1));
    CHECK(f.view->commitEditor());
    CHECK(f.ended.size() == 2);
    CHECK(f.model->commits == 0);
    CHECK(f.model->at(1) == "tab\there");
}

TEST_CASE("editing is off by default") {
    wb::ListView plain;
    CHECK_FALSE(plain.editable());
    CHECK_FALSE(plain.editOnDoubleClick());
    CHECK_FALSE(plain.editing());
}

TEST_CASE("a view that is not editable leaves F2 and double clicks alone") {
    ListFixture f;
    f.view->setEditable(false).setEditOnDoubleClick(true);
    f.key(Key::Down);
    f.panel.keys.clear();
    f.key(Key::F2);
    CHECK(f.panel.keys == std::vector<Key>{Key::F2});
    CHECK_FALSE(f.view->beginEdit(0));
    f.doubleClick(f.row(1));
    CHECK(f.activations == std::vector<ItemKey>{1});
    CHECK_FALSE(f.view->editing());
    CHECK(f.started.empty());
    // Turning it off ends an open edit.
    f.view->setEditable(true);
    f.edit(0, "x");
    f.view->setEditable(false);
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    CHECK(f.model->commits == 0);
}

TEST_CASE("an application command on F2 wins over the edit") {
    ListFixture f;
    f.key(Key::Down);
    int renamed = 0;
    wb::Command& cmd = f.ctx.commands().add("rename", "Rename", *wb::Shortcut::parse("F2"));
    cmd.onTriggered([&] { ++renamed; });
    f.key(Key::F2);
    CHECK(renamed == 1);
    CHECK_FALSE(f.view->editing());
    // Disabled, it does not take the key.
    cmd.setEnabled(false);
    f.key(Key::F2);
    CHECK(renamed == 1);
    CHECK(f.view->editing());
}

TEST_CASE("double-click edits only when asked") {
    ListFixture f;
    f.doubleClick(f.row(1));
    CHECK(f.activations == std::vector<ItemKey>{1});
    CHECK_FALSE(f.view->editing());
    f.activations.clear();
    f.view->setEditOnDoubleClick(true).setDragEnabled(true);
    int drags = 0;
    f.view->onDragStarting([&](const std::vector<ItemKey>&, wb::DragData&, wb::DragOptions&) { ++drags; });
    f.click(f.row(1), 1);
    f.pointer(PointerAction::Down, f.row(1), 0, 2);
    CHECK(f.view->editing());
    // The press that opened it neither drags the row nor takes the focus back.
    f.pointer(PointerAction::Move, {90, 60});
    f.pointer(PointerAction::Up, {90, 60});
    CHECK(drags == 0);
    CHECK(f.view->editing());
    REQUIRE(f.editor());
    CHECK(f.editor()->hasFocus());
    CHECK(f.activations.empty());
    f.key(Key::Escape);
    // A row the model does not let the user edit is activated as ever.
    f.model->can = [](std::size_t r) { return r != 1; };
    f.doubleClick(f.row(1));
    CHECK_FALSE(f.view->editing());
    CHECK(f.activations == std::vector<ItemKey>{1});
}

TEST_CASE("clicks in the editor a double click opened") {
    ListFixture f({"one two", "three"});
    f.view->setEditOnDoubleClick(true);
    const wb::Rect r = f.view->itemRect(0);
    const wb::Vec2 p{r.x + 20, r.y + r.h / 2};
    f.doubleClick(p);
    REQUIRE(f.editor());
    CHECK(f.editor()->selectedText() == "one two");
    f.click(p, 3);  // goes on counting from the row's clicks: a caret
    REQUIRE(f.editor());
    CHECK(f.editor()->selectedText().empty());
    f.doubleClick(p);
    REQUIRE(f.editor());
    CHECK(f.editor()->selectedText() == "one");
}

TEST_CASE("a double click that edits a tree item does not toggle it") {
    TreeFixture f;
    f.view->setEditOnDoubleClick(true);
    f.doubleClick(f.row(0));
    CHECK(f.view->editing());
    CHECK_FALSE(f.view->isExpanded(f.a));
    CHECK(f.activations.empty());
    CHECK(f.started == std::vector<std::pair<ItemKey, std::size_t>>{{f.a, 0}});
}

TEST_CASE("a refused commit keeps the editor open") {
    ListFixture f;
    f.model->refuse = refuseEmpty;
    REQUIRE(f.view->beginEdit(0));
    f.update();
    f.clearText();
    f.key(Key::Enter);
    CHECK(f.view->editing());
    REQUIRE(f.editor());
    CHECK(f.editor()->invalidReason() == "Give it a name");
    CHECK(f.win.tooltipAnchor() == f.editor());
    CHECK(f.errors == 1);
    CHECK(f.ended.empty());
    CHECK(f.editor()->hasFocus());
    // The next change clears it.
    f.type("x");
    CHECK(f.editor()->invalidReason().empty());
    CHECK(f.win.tooltipAnchor() == nullptr);
    f.clearText();
    CHECK_FALSE(f.view->commitEditor());
    CHECK(f.errors == 2);
    // Another edit does not start over a refused one.
    CHECK_FALSE(f.view->beginEdit(1));
    CHECK(f.errors == 3);
    CHECK(f.view->editing());
    // Focus going elsewhere ends it: refused again, so cancelled, with no further error.
    f.click(f.row(1));
    CHECK_FALSE(f.view->editing());
    CHECK_FALSE(f.editor());
    CHECK(f.model->all() == Strings{"one", "two"});
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    CHECK(f.errors == 3);
    CHECK(f.view->current() == ItemKey{1});
}

TEST_CASE("Escape cancels a refused edit at once") {
    ListFixture f;
    f.model->refuse = refuseEmpty;
    REQUIRE(f.view->beginEdit(0));
    f.update();
    f.clearText();
    f.key(Key::Enter);
    REQUIRE(f.view->editing());
    f.key(Key::Escape);
    CHECK_FALSE(f.view->editing());
    CHECK(f.win.tooltipAnchor() == nullptr);
    CHECK(f.view->hasFocus());
}

TEST_CASE("losing focus commits") {
    ListFixture f;
    f.edit(0, "eins");
    f.other.focus();
    CHECK(f.model->commits == 0);  // not from inside the focus change
    f.update();
    CHECK(f.model->all() == Strings{"eins", "two"});
    CHECK(f.ended == std::vector<Ended>{{0, 0, true}});
    CHECK(f.other.hasFocus());
    CHECK_FALSE(f.editor());
    // A focus that comes back before the layout changes nothing.
    f.edit(0, "uno");
    f.other.focus();
    f.editor()->focus();
    f.update();
    CHECK(f.view->editing());
    CHECK(f.model->at(0) == "eins");
    // Hiding the view takes the focus: the text is kept.
    f.view->setVisible(false);
    f.update();
    CHECK(f.model->at(0) == "uno");
    CHECK(f.ended.size() == 2);
    CHECK_FALSE(f.view->editing());
}

TEST_CASE("Tab commits and edits the next row, Shift+Tab the previous") {
    ListFixture f({"a", "b", "c", "d"});
    f.model->can = [](std::size_t r) { return r != 1; };
    f.edit(0, "A");
    f.key(Key::Tab);
    CHECK(f.model->at(0) == "A");
    REQUIRE(f.view->editing());
    CHECK(f.editor()->text() == "c");
    CHECK(f.editor()->hasFocus());
    CHECK(f.view->current() == ItemKey{2});
    f.type("C");
    f.key(Key::Tab, kShift);
    CHECK(f.model->at(2) == "C");
    CHECK(f.editor()->text() == "A");
    f.key(Key::Tab, kShift);  // nothing before: the view has the focus
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
    CHECK(f.ended == std::vector<Ended>{{0, 0, true}, {2, 0, true}, {0, 0, false}});
    // A refusal stays where it is.
    f.model->refuse = refuseEmpty;
    REQUIRE(f.view->beginEdit(2));
    f.update();
    f.clearText();
    f.key(Key::Tab);
    CHECK(f.view->editing());
    CHECK(f.editor()->text().empty());
    CHECK(f.errors == 1);
}

TEST_CASE("the view and its editor are one Tab stop") {
    ListFixture f;
    REQUIRE(f.view->beginEdit(1));
    f.update();
    f.key(Key::Tab);  // past the last row: back in the view
    CHECK(f.view->hasFocus());
    f.key(Key::Tab);
    CHECK(f.other.hasFocus());
    // An editor waiting for its commit is not a stop of its own.
    f.edit(0, "x");
    f.view->focus();
    CHECK(wb::TestAccess::skipsTab(*f.editor()));
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Tab, true, false, {}});
    f.update();
    CHECK(f.other.hasFocus());
    CHECK(f.model->at(0) == "x");
}

TEST_CASE("arrow keys stay in the editor") {
    ListFixture f(numbered(50));
    f.edit(3, "text");
    const float y = f.view->scrollOffset().y;
    f.panel.keys.clear();
    for (const Key k : {Key::Up, Key::Down, Key::PageUp, Key::PageDown, Key::Left, Key::Right, Key::Home, Key::End}) {
        f.key(k);
        CHECK(f.view->editing());
        CHECK(f.editor()->hasFocus());
        CHECK(f.view->current() == ItemKey{3});
        CHECK(f.view->scrollOffset().y == y);
    }
    f.key(Key::Down, {.ctrl = true});
    CHECK(f.editor()->hasFocus());
    CHECK(f.panel.keys.empty());
}

TEST_CASE("the editor covers the row's text") {
    ListFixture f(numbered(3));
    REQUIRE(f.view->beginEdit(1));
    f.update();
    const wb::Rect row = f.view->itemRect(1), box = f.editor()->bounds();
    CHECK(box.y >= row.y);
    CHECK(box.y + box.h <= row.y + row.h + 0.01f);
    CHECK(box.x >= row.x);
    // The text starts where the row draws it.
    const float rowPad = f.view->itemAt(1)->style().padding.left, pad = f.editor()->style().padding.left;
    CHECK(near(box.x + pad, row.x + rowPad));
    CHECK(near(box.x + box.w, row.x + row.w - f.view->itemAt(1)->style().padding.right + pad));
    CHECK(f.editor()->tag() == "item-editor");
    CHECK(f.view->children().back().get() == f.editor());
}

TEST_CASE("an open edit follows its row") {
    ListFixture f(numbered(100));
    f.edit(2, "mine");
    SUBCASE("rows inserted above") {
        f.model->insert(0, "new");
        f.model->insert(3, "also");
        f.update();
        CHECK(near(f.editor()->bounds().y + f.editor()->bounds().h / 2, f.view->itemRect(4).y + 10));
        f.key(Key::Enter);
        CHECK(f.model->at(4) == "mine");
        CHECK(f.model->at(2) == "r1");
        CHECK(f.ended == std::vector<Ended>{{4, 0, true}});
        CHECK(f.view->current() == ItemKey{4});
    }
    SUBCASE("rows removed above") {
        f.model->remove(0, 2);
        f.key(Key::Enter);
        CHECK(f.model->at(0) == "mine");
        CHECK(f.ended == std::vector<Ended>{{0, 0, true}});
    }
    SUBCASE("moved") {
        f.model->move(1, 3, 20);
        f.update();
        CHECK(f.view->editing());
        CHECK(f.editor()->text() == "mine");
        f.key(Key::Enter);
        CHECK(f.model->at(21) == "mine");
        CHECK(f.model->at(20) == "r1");
        CHECK(f.ended == std::vector<Ended>{{21, 0, true}});
    }
    SUBCASE("scrolled away and back") {
        f.view->setScrollOffset({0, 1200});
        f.update();
        f.update();
        CHECK(f.view->editing());
        CHECK(f.editor()->hasFocus());
        CHECK_FALSE(f.editor()->bounds().intersect(f.view->bounds()).h > 0);
        f.view->setScrollOffset({0, 10});
        f.update();
        CHECK(near(f.editor()->bounds().y + f.editor()->bounds().h / 2, f.view->itemRect(2).y + 10));
        CHECK(f.view->children().back().get() == f.editor());  // above the rows made meanwhile
        CHECK(f.win.widgetAt(f.row(2)) == f.editor());
        f.key(Key::Enter);
        CHECK(f.model->at(2) == "mine");
    }
    SUBCASE("changed underneath") {
        f.model->set(2, "theirs");
        f.update();
        CHECK(f.editor()->text() == "mine");
        f.key(Key::Enter);
        CHECK(f.model->at(2) == "mine");
    }
    CHECK(f.model->commits == 1);
    CHECK_FALSE(f.view->editing());
}

TEST_CASE("an open edit cancels when its row goes") {
    ListFixture f(numbered(10));
    f.edit(2, "mine");
    auto old = f.model;
    SUBCASE("removed") { f.model->remove(1, 2); }
    SUBCASE("reset") { f.model->setRows(numbered(10)); }
    SUBCASE("another model") { f.view->setModel(std::make_shared<EditModel>(numbered(10))); }
    SUBCASE("no model") { f.view->setModel(nullptr); }
    SUBCASE("a row delegate") {
        f.view->setDelegate({[](wb::ViewItem& i) -> wb::Widget& { return i.add<wb::Label>(""); }, {}});
    }
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended.size() == 1);
    CHECK(f.ended.at(0) == Ended{2, 0, false});
    CHECK(f.view->hasFocus());
    f.update();
    f.key(Key::Enter);
    CHECK(f.ended.size() == 1);
    CHECK_FALSE(f.editor());
    CHECK(old->commits == 0);
}

TEST_CASE("keys typed in the batch that removes the row write nothing") {
    ListFixture f(numbered(5));
    f.edit(2, "mine");
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Enter, true, false, {}});
    f.model->remove(2);
    f.update();
    CHECK(f.model->all() == Strings{"r0", "r1", "r3", "r4"});
    CHECK(f.model->commits == 0);
    CHECK(f.ended == std::vector<Ended>{{2, 0, false}});
}

TEST_CASE("handlers may destroy the view during an edit") {
    ListFixture f;
    SUBCASE("from editStarted") {
        f.view->editStarted.connect([&](ItemKey, std::size_t, TextField&) { f.destroyView(); });
        CHECK_FALSE(f.view->beginEdit(0));
        CHECK(f.model->commits == 0);
    }
    SUBCASE("from commitEdit") {
        f.edit(0, "x");
        f.model->inCommit = [&] { f.destroyView(); };
        f.key(Key::Enter);
        CHECK(f.model->at(0) == "x");
    }
    SUBCASE("from commitEdit, refusing") {
        f.edit(0, "x");
        f.model->inCommit = [&] { f.destroyView(); };
        f.model->refuse = [](const std::string&) { return std::optional<std::string>("no"); };
        SUBCASE("on Enter") { f.key(Key::Enter); }
        SUBCASE("on Tab") { f.key(Key::Tab); }
        SUBCASE("on blur") { f.other.focus(); }
        SUBCASE("from code") { f.view->commitEditor(); }
    }
    SUBCASE("from editEnded") {
        f.edit(0, "x");
        f.view->editEnded.connect([&](ItemKey, std::size_t, bool) { f.destroyView(); });
        SUBCASE("on Enter") { f.key(Key::Enter); }
        SUBCASE("on Escape") { f.key(Key::Escape); }
        SUBCASE("on Tab") { f.key(Key::Tab); }
        SUBCASE("on blur") { f.other.focus(); }
        SUBCASE("a removed row") { f.model->remove(0); }
        SUBCASE("a reset") { f.model->setRows({"n"}); }
        SUBCASE("another model") { f.view->setModel(std::make_shared<EditModel>(Strings{"n"})); }
        SUBCASE("from code") { f.view->cancelEditor(); }
        SUBCASE("not editable any more") { f.view->setEditable(false); }
        SUBCASE("another edit") { CHECK_FALSE(f.view->beginEdit(1)); }
    }
    SUBCASE("from the model's change signal") {
        f.edit(0, "x");
        const wb::ScopedConnection c = f.model->rowsChanged.connect([&](std::size_t, std::size_t) { f.destroyView(); });
        SUBCASE("on Enter") { f.key(Key::Enter); }
        SUBCASE("on Tab") { f.key(Key::Tab); }
        SUBCASE("on blur") {
            f.other.focus();
            f.update();
        }
    }
    SUBCASE("while the edit is open") {
        f.edit(0, "x");
        f.destroyView();
        CHECK(f.model->commits == 0);
    }
    f.update();
    f.update();
    CHECK(f.view == nullptr);
    CHECK(f.ended.size() <= 1);
}

TEST_CASE("a model that changes its rows inside commitEdit") {
    ListFixture f(numbered(5));
    f.edit(2, "mine");
    SUBCASE("accepts, then resets") {
        const wb::ScopedConnection c =
            f.model->rowsChanged.connect([&](std::size_t, std::size_t) { f.model->setRows({"p", "q"}); });
        f.key(Key::Enter);
        CHECK(f.ended == std::vector<Ended>{{2, 0, true}});
    }
    SUBCASE("removes the row and refuses") {
        f.model->refuse = [&](const std::string&) {
            f.model->remove(2);
            return std::optional<std::string>("gone");
        };
        f.key(Key::Enter);
        CHECK(f.ended == std::vector<Ended>{{2, 0, false}});
        CHECK(f.errors == 0);
    }
    SUBCASE("inserts above and accepts") {
        const wb::ScopedConnection c =
            f.model->rowsChanged.connect([&](std::size_t, std::size_t) { f.model->insert(0, "top"); });
        f.key(Key::Enter);
        CHECK(f.model->at(3) == "mine");
        CHECK(f.ended == std::vector<Ended>{{3, 0, true}});
        CHECK(f.view->current() == ItemKey{3});
    }
    SUBCASE("cancels, commits and edits again from inside") {
        f.model->inCommit = [&] {
            CHECK_FALSE(f.view->commitEditor());
            CHECK_FALSE(f.view->beginEdit(0));
            f.view->cancelEditor();
        };
        f.key(Key::Enter);
        CHECK(f.model->commits == 1);
        CHECK(f.model->at(2) == "mine");
        CHECK(f.ended == std::vector<Ended>{{2, 0, true}});
    }
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
    f.update();
    CHECK_FALSE(f.editor());
}

TEST_CASE("a commit that opens another edit") {
    ListFixture f(numbered(6));
    f.edit(1, "mine");
    int more = 1;
    f.view->editEnded.connect([&](ItemKey, std::size_t, bool) {
        if (more-- > 0) CHECK(f.view->beginEdit(4));
    });
    SUBCASE("from Enter") { f.key(Key::Enter); }
    SUBCASE("from Tab: the handler's edit wins") { f.key(Key::Tab); }
    SUBCASE("from beginEdit: the handler's edit wins") { CHECK_FALSE(f.view->beginEdit(0)); }
    SUBCASE("from a lost focus") {
        f.other.focus();
        f.update();
    }
    f.update();
    CHECK(f.model->at(1) == "mine");
    REQUIRE(f.view->editing());
    CHECK(f.editor()->text() == "r4");
    CHECK(f.editor()->hasFocus());
    CHECK(f.ended.size() == 1);
    CHECK(std::count_if(f.view->children().begin(), f.view->children().end(),
                        [](const auto& c) { return dynamic_cast<TextField*>(c.get()) != nullptr; }) == 1);
}

TEST_CASE("beginEdit commits an open edit and keeps its own row through that") {
    ListFixture f(numbered(6));
    f.edit(1, "mine");
    // The commit inserts a row above the target.
    const wb::ScopedConnection c =
        f.model->rowsChanged.connect([&](std::size_t, std::size_t) { f.model->insert(0, "top"); });
    CHECK(f.view->beginEdit(3));
    f.update();
    CHECK(f.model->at(2) == "mine");
    CHECK(f.editor()->text() == "r3");
    f.type("other");
    f.key(Key::Enter);
    CHECK(f.model->at(5) == "other");  // committed at 4, then pushed down
}

TEST_CASE("beginEdit says no") {
    ListFixture f(numbered(60));
    CHECK_FALSE(f.view->beginEdit(60));
    CHECK_FALSE(f.view->beginEdit(0, 1));
    f.model->can = [](std::size_t r) { return r != 1; };
    CHECK_FALSE(f.view->beginEdit(1));
    f.view->setEnabled(false);
    CHECK_FALSE(f.view->beginEdit(0));  // it could not take the focus
    f.view->setEnabled(true);
    f.update();
    CHECK_FALSE(f.editor());
    CHECK(f.started.empty());
    CHECK(f.ended.empty());
    wb::ListView loose;
    loose.setEditable(true).setModel(f.model);
    CHECK_FALSE(loose.beginEdit(0));
    // An edit it cannot start leaves the open one alone.
    f.edit(0, "x");
    CHECK_FALSE(f.view->beginEdit(1));
    CHECK(f.view->editing());
    CHECK(f.model->commits == 0);
    f.view->cancelEditor();
    // A row out of view is scrolled to at once.
    f.view->setSmoothScrolling(true);
    REQUIRE(f.view->beginEdit(50));
    f.update();
    CHECK(f.view->itemRect(50).y + 20 <= f.view->bounds().y + f.view->bounds().h + 0.01f);
    CHECK(near(f.editor()->bounds().y + f.editor()->bounds().h / 2, f.view->itemRect(50).y + 10));
}

TEST_CASE("the editor of a row that was out of view covers its text in the same update") {
    TreeFixture f;
    ItemKey last = 0;
    for (int i = 0; i < 60; ++i) last = f.store->add(f.b, "child " + std::to_string(i));
    f.view->expand(f.b);
    f.update();
    REQUIRE(f.view->beginEdit(last));
    f.update();
    const wb::ViewItem* row = f.view->itemAt(61);
    REQUIRE(row);
    const float indent = std::max(f.view->indent(), wb::TreeView::kBranchSize);
    CHECK(near(f.editor()->bounds().x + f.editor()->style().padding.left,
               row->bounds().x + row->style().padding.left + 2 * indent));
    CHECK(near(f.editor()->bounds().y + f.editor()->bounds().h / 2, row->bounds().y + 10));
}

TEST_CASE("a grid edits its caption and a tree its item") {
    SUBCASE("grid") {
        Fixture<wb::GridView> f;
        auto model = std::make_shared<EditModel>(numbered(8));
        f.view->setModel(model).setCellSize({80, 100});
        f.update();
        REQUIRE(f.view->beginEdit(1));
        f.update();
        const wb::Rect cell = f.view->itemRect(1), box = f.editor()->bounds();
        CHECK(box.y > cell.y + cell.h * 0.5f);  // below the icon
        CHECK(box.y + box.h <= cell.y + cell.h + 0.01f);
        CHECK(box.x >= cell.x);
        CHECK(box.x + box.w <= cell.x + cell.w + 0.01f);
        f.type("cap");
        f.key(Key::Tab);
        CHECK(model->at(1) == "cap");
        CHECK(f.editor()->text() == "r2");
        model->move(2, 1, 5);
        f.type("moved");
        f.key(Key::Enter);
        CHECK(model->at(5) == "moved");
        CHECK(f.ended == std::vector<Ended>{{1, 0, true}, {5, 0, true}});
    }
    SUBCASE("tree") {
        TreeFixture f;
        f.view->expand(f.a);
        f.update();
        REQUIRE(f.view->beginEdit(f.a1));
        f.update();
        // After the indent and the branch arrow.
        const wb::ViewItem& row = *f.view->itemAt(1);
        const float indent = std::max(f.view->indent(), wb::TreeView::kBranchSize);
        CHECK(near(f.editor()->bounds().x + f.editor()->style().padding.left,
                   row.bounds().x + row.style().padding.left + 2 * indent));
        f.type("renamed");
        CHECK(f.store->move(f.a1, wb::kRootItem, 0));
        f.key(Key::Enter);
        CHECK(f.store->text(f.a1, 0) == "renamed");
        CHECK(f.ended == std::vector<Ended>{{f.a1, 0, true}});
        CHECK(f.view->current() == f.a1);
    }
}

TEST_CASE("a tree edit ends when its item leaves the rows") {
    TreeFixture f;
    f.view->expand(f.a);
    f.update();
    REQUIRE(f.view->beginEdit(f.a1));
    f.type("typed");
    SUBCASE("removed") { f.store->remove(f.a1); }
    SUBCASE("its parent removed") { f.store->remove(f.a); }
    SUBCASE("its parent collapsed") { f.view->collapse(f.a); }
    SUBCASE("moved under a collapsed item") { CHECK(f.store->move(f.a1, f.b, 0)); }
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{f.a1, 0, false}});
    f.update();
    CHECK_FALSE(f.editor());
    CHECK(f.view->hasFocus());
}

TEST_CASE("a tree edit survives rows added and read above it") {
    TreeFixture f;
    REQUIRE(f.view->beginEdit(f.b));
    f.type("B");
    f.view->expand(f.a);
    f.store->add(wb::kRootItem, "top", std::nullopt, 0);
    f.view->expand(f.a, true);
    f.view->collapse(f.a);
    f.update();
    CHECK(f.view->editing());
    f.key(Key::Enter);
    CHECK(f.store->text(f.b, 0) == "B");
}

TEST_CASE("a delegate row is not edited") {
    ListFixture f;
    f.view->setEditOnDoubleClick(true);
    f.view->setDelegate({[](wb::ViewItem& i) -> wb::Widget& { return i.add<wb::Label>("x"); }, {}});
    f.update();
    CHECK_FALSE(f.view->beginEdit(0));
    f.key(Key::Down);
    f.key(Key::F2);
    CHECK_FALSE(f.view->editing());
    f.doubleClick(f.row(1));
    CHECK(f.activations == std::vector<ItemKey>{1});
}

TEST_CASE("composition keys do not end an edit") {
    ListFixture f;
    f.edit(0, "x");
    f.compose("ni");
    f.panel.keys.clear();
    for (const Key k : {Key::Enter, Key::Escape, Key::Tab, Key::Down}) {
        f.key(k);
        CHECK(f.view->editing());
        CHECK(f.editor()->hasFocus());
    }
    CHECK(f.panel.keys.empty());
    CHECK(f.model->commits == 0);
    f.type("Y");  // the commit of the composition
    f.key(Key::Enter);
    CHECK(f.model->at(0) == "xY");
}

TEST_CASE("presses on the editor are the field's") {
    ListFixture f(numbered(20));
    f.view->setSelectionMode(wb::SelectionMode::Multi);
    f.click(f.row(4));
    f.edit(1, "text");
    f.update();
    const wb::Rect b = f.editor()->bounds();
    const wb::Vec2 at{b.x + b.w / 2, b.y + b.h / 2};
    f.click(at);
    CHECK(f.view->editing());
    f.click(at, 1, PointerType::Touch);
    CHECK(f.view->editing());
    CHECK(f.editor()->hasFocus());
    f.pointer(PointerAction::Down, at, 2);
    f.pointer(PointerAction::Up, at, 2);
    CHECK(f.view->editing());
    CHECK(f.view->isSelected(4));
    CHECK_FALSE(f.view->isSelected(1));
    CHECK_FALSE(f.view->tooltipAt(at));
}

TEST_CASE("a double tap edits") {
    ListFixture f;
    f.view->setEditOnDoubleClick(true);
    f.click(f.row(1), 1, PointerType::Touch);
    f.click(f.row(1), 2, PointerType::Touch);
    CHECK(f.view->editing());
    CHECK(f.editor()->hasFocus());
    CHECK(f.activations.empty());
}

TEST_CASE("editStarted may set the field up") {
    ListFixture f({"photo.png"});
    f.view->editStarted.connect([](ItemKey, std::size_t, TextField& t) {
        t.setSelection(0, 5);
        t.setMaxLength(9);
    });
    REQUIRE(f.view->beginEdit(0));
    f.type("image");
    f.key(Key::Enter);
    CHECK(f.model->at(0) == "image.png");
    // Ending it there is allowed; so is destroying the field.
    f.view->editStarted.connect([&](ItemKey, std::size_t, TextField&) { f.view->cancelEditor(); });
    CHECK_FALSE(f.view->beginEdit(0));
    CHECK(f.ended.size() == 2);
    f.update();
    CHECK_FALSE(f.editor());
}

TEST_CASE("a field the app removes ends the edit") {
    ListFixture f;
    f.edit(0, "x");
    f.editor()->remove(wb::Transition::Immediate);
    f.update();
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    CHECK(f.model->commits == 0);
}

TEST_CASE("an exception from commitEdit leaves the editor open") {
    ListFixture f;
    f.edit(0, "x");
    f.model->inCommit = [] { throw std::runtime_error("disk"); };
    CHECK_THROWS_AS(f.view->commitEditor(), std::runtime_error);
    CHECK(f.view->editing());
    f.model->inCommit = nullptr;
    CHECK(f.view->commitEditor());
    CHECK(f.model->at(0) == "x");
}

namespace {

// Rows sorted by the app: keys are model rows, shown in another order (as a sorted table's).
class SortedView : public wb::ItemView {
public:
    Strings texts;                   // by model row
    std::vector<std::size_t> order;  // view index -> model row
    std::vector<std::pair<ItemKey, std::string>> written;

    SortedView() : ItemView("ListRow") {}
    void load(Strings t) {
        texts = std::move(t);
        sortOrder();
        itemsReset(order.size());
    }
    void insertRow(std::size_t row, std::string t) {
        texts.insert(texts.begin() + static_cast<std::ptrdiff_t>(row), std::move(t));
        shiftKeys(row, 1);
        sortOrder();
        itemsReordered(order.size());
    }
    void removeRow(std::size_t row) {
        texts.erase(texts.begin() + static_cast<std::ptrdiff_t>(row));
        shiftKeys(row, -1);
        sortOrder();
        itemsReordered(order.size());
    }
    void moveRow(std::size_t from, std::size_t to) {
        std::string t = texts[from];
        texts.erase(texts.begin() + static_cast<std::ptrdiff_t>(from));
        texts.insert(texts.begin() + static_cast<std::ptrdiff_t>(to), std::move(t));
        moveKeys(from, 1, to);
        sortOrder();
        itemsReordered(order.size());
    }
    void reverse() {
        std::reverse(order.begin(), order.end());
        itemsReordered(order.size());
    }

protected:
    ItemKey keyAt(std::size_t i) const override { return i < order.size() ? order[i] : 0; }
    std::optional<std::size_t> indexOfKey(ItemKey k) const override {
        const auto it = std::find(order.begin(), order.end(), k);
        if (it == order.end()) return std::nullopt;
        return static_cast<std::size_t>(it - order.begin());
    }
    void bindItem(wb::ViewItem& item, std::size_t i) override { item.setText(texts[order[i]]); }
    bool canEditItem(ItemKey, std::size_t) const override { return true; }
    std::string editText(ItemKey k, std::size_t) const override { return texts[k]; }
    std::optional<std::string> commitItemEdit(ItemKey k, std::size_t, std::string t) override {
        written.emplace_back(k, t);
        texts[k] = std::move(t);
        sortOrder();
        itemsReordered(order.size());
        return std::nullopt;
    }

private:
    void sortOrder() {
        order.resize(texts.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return texts[a] < texts[b]; });
    }
};

}  // namespace

TEST_CASE("an open edit stays on its data in a view whose keys are not its rows") {
    Fixture<SortedView> f;
    f.view->load({"d", "b", "a", "c"});  // shown: a(2) b(1) c(3) d(0)
    f.update();
    REQUIRE(f.view->beginEdit(1));
    f.type("z");
    SUBCASE("sort, insert, remove, move") {
        f.view->reverse();
        f.view->insertRow(0, "e");   // b is row 2
        f.view->moveRow(2, 4);       // row 4
        f.view->removeRow(1);        // row 3
        f.update();
        f.key(Key::Enter);
        CHECK(f.view->written == std::vector<std::pair<ItemKey, std::string>>{{3, "z"}});
        CHECK(f.ended == std::vector<Ended>{{3, 0, true}});
        CHECK(f.view->currentIndex() == std::size_t{3});  // sorted last, still current
    }
    SUBCASE("its row removed") {
        f.view->removeRow(1);
        CHECK(f.view->written.empty());
        CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
    }
    SUBCASE("Tab goes to the row that was next before the commit sorted") {
        f.key(Key::Tab);
        CHECK(f.view->written == std::vector<std::pair<ItemKey, std::string>>{{1, "z"}});
        REQUIRE(f.view->editing());
        CHECK(f.editor()->text() == "c");
    }
}

TEST_CASE("random changes never send an edit to another row") {
    std::uint32_t seed = 12345;
    const auto rnd = [&](std::size_t n) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::size_t>(seed >> 8) % n;
    };
    ListFixture f(numbered(12));
    int next = 100;
    for (int round = 0; round < 200; ++round) {
        const std::size_t n = f.model->rowCount();
        const std::size_t row = rnd(n);
        const std::string before = f.model->at(row);
        REQUIRE(f.view->beginEdit(row));
        const std::string typed = "t" + std::to_string(round);
        f.type(typed);
        Strings expect = f.model->all();
        f.ended.clear();
        for (int step = 0; step < 4; ++step) {
            const std::size_t count = f.model->rowCount();
            switch (rnd(4)) {
            case 0: f.model->insert(rnd(count + 1), "n" + std::to_string(next++)); break;
            case 1:
                if (count > 4) f.model->remove(rnd(count), 1 + rnd(2));
                break;
            case 2: f.model->move(rnd(count), 1 + rnd(3), rnd(count)); break;
            default: f.view->setScrollOffset({0, static_cast<float>(rnd(100))}); f.update(); break;
            }
        }
        expect = f.model->all();
        const auto it = std::find(expect.begin(), expect.end(), before);
        CHECK(f.view->editing() == (it != expect.end()));
        if (it != expect.end()) *it = typed;
        f.key(Key::Enter);
        CHECK(f.model->all() == expect);
        CHECK(f.ended.size() == 1);
        CHECK(f.view->hasFocus());
    }
}

TEST_CASE("the open editor is in the accessibility tree under its row") {
    wb::test::RecordingAccessBridge bridge;  // outlives the context
    ListFixture f;
    f.ctx.setAccessibilityBridge(&bridge);
    f.ctx.setScreenReaderActive(true);
    f.edit(1, "typed");
    f.update();
    const auto field = [&]() -> const wb::AccessNode* {
        wb::AccessTree* tree = f.ctx.accessibilityTree();
        const std::optional<wb::AccessNodeId> id = tree ? tree->focus() : std::nullopt;
        const wb::AccessNode* n = id ? tree->node(*id) : nullptr;
        return n && n->info.role == wb::AccessRole::TextField ? n : nullptr;
    };
    REQUIRE(field());
    CHECK(field()->info.value == "typed");
    // Under the edited row's part, not the view itself.
    const wb::AccessNode* row = f.ctx.accessibilityTree()->node(field()->parent);
    REQUIRE(row);
    CHECK(row->id.widget == f.view->serial());
    CHECK(row->id.part == 2);
    CHECK(row->info.role == wb::AccessRole::ListItem);
    f.key(Key::Escape);
    f.update();
    CHECK_FALSE(field());
}

TEST_CASE_TEMPLATE("the editor is named after its row's text", View, wb::ListView, wb::GridView) {
    Fixture<View> f;
    auto model = std::make_shared<EditModel>(Strings{"one", "two", "", "  "});
    f.view->setModel(model);
    f.update();
    REQUIRE(f.view->beginEdit(0));
    CHECK(nameOf(f.editor()) == "one");
    f.type("typed");
    CHECK(nameOf(f.editor()) == "one");  // the typed text is the value
    model->insert(0, "new");
    model->set(1, "renamed");
    f.update();
    CHECK(nameOf(f.editor()) == "one");
    // The next edits: Tab's, and one from code.
    f.key(Key::Tab);
    CHECK(nameOf(f.editor()) == "two");
    REQUIRE(f.view->beginEdit(1));
    CHECK(nameOf(f.editor()) == "typed");
    // A row without text: the view's name, else a word of the library's.
    REQUIRE(f.view->beginEdit(3));
    CHECK(nameOf(f.editor()) == "Text");
    f.view->setLabel("Labelled");
    REQUIRE(f.view->beginEdit(4));
    CHECK(nameOf(f.editor()) == "Labelled");
    f.view->setAccessibleName("Files");
    REQUIRE(f.view->beginEdit(3));
    CHECK(nameOf(f.editor()) == "Files");
}

TEST_CASE("a tree's editor is named after its item and the item keeps its name") {
    wb::test::RecordingAccessBridge bridge;  // outlives the context
    TreeFixture f;
    f.ctx.setAccessibilityBridge(&bridge);
    f.ctx.setScreenReaderActive(true);
    REQUIRE(f.view->beginEdit(f.b));
    f.type("typed");
    f.update();
    CHECK(nameOf(f.editor()) == "b");
    wb::AccessTree* tree = f.ctx.accessibilityTree();
    REQUIRE(tree);
    REQUIRE(tree->focus());
    const wb::AccessNode* field = tree->node(*tree->focus());
    REQUIRE(field);
    CHECK(field->info.name == "b");
    CHECK(field->info.value == "typed");
    const wb::AccessNode* item = tree->node(field->parent);
    REQUIRE(item);
    CHECK(item->info.role == wb::AccessRole::TreeItem);
    CHECK(item->info.name == "b");
}

TEST_CASE("a name the app gives the editor wins, for that edit only") {
    ListFixture f;
    bool byLabel = false;
    SUBCASE("setAccessibleName") {}
    SUBCASE("setLabel") { byLabel = true; }
    f.view->editStarted.connect([&](ItemKey k, std::size_t, TextField& field) {
        if (k != 0) return;
        if (byLabel) field.setLabel("Mine");
        else field.setAccessibleName("Mine");
    });
    f.edit(0, "typed");
    f.model->set(1, "TWO");
    f.model->insert(0, "new");
    f.update();
    CHECK(nameOf(f.editor()) == "Mine");
    f.key(Key::Tab);
    CHECK(nameOf(f.editor()) == "TWO");
}

TEST_CASE("the models accept and refuse edits") {
    wb::StringListModel list({"a"});
    CHECK(list.canEdit(0, 0));
    CHECK_FALSE(list.canEdit(0, 1));
    CHECK_FALSE(list.canEdit(1, 0));
    int changes = 0;
    const wb::ScopedConnection c = list.rowsChanged.connect([&](std::size_t, std::size_t) { ++changes; });
    CHECK_FALSE(list.commitEdit(0, 0, "b"));
    CHECK(list.at(0) == "b");
    CHECK(changes == 1);
    CHECK(list.commitEdit(5, 0, "b") == "This item cannot be edited.");
    CHECK(list.commitEdit(0, 1, "b") == "This item cannot be edited.");

    wb::TreeStore tree;
    const ItemKey k = tree.add(wb::kRootItem, "a");
    CHECK(tree.canEdit(k, 0));
    CHECK_FALSE(tree.canEdit(k, 1));
    CHECK_FALSE(tree.canEdit(wb::kRootItem, 0));
    CHECK_FALSE(tree.commitEdit(k, 0, "b"));
    CHECK(tree.text(k, 0) == "b");
    CHECK(tree.commitEdit(k + 1, 0, "b") == "This item cannot be edited.");

    struct Plain : wb::ListModel {
        std::size_t rowCount() const override { return 1; }
    } plain;
    CHECK_FALSE(plain.canEdit(0, 0));
    CHECK(plain.commitEdit(0, 0, "x") == "This item cannot be edited.");
}

namespace {

// A view whose model has an app handler connected before the view's own: `early` runs while the
// view does not know the change yet.
template <class View>
struct BehindFixture : Fixture<View> {
    std::shared_ptr<EditModel> model = std::make_shared<EditModel>(Strings{"a", "b", "c", "d"});
    std::function<void()> early;
    std::vector<wb::ScopedConnection> connections;

    BehindFixture() {
        const auto run = [this] {
            if (early) early();
        };
        connections.emplace_back(model->rowsInserted.connect([run](std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->rowsRemoved.connect([run](std::size_t, std::size_t) { run(); }));
        connections.emplace_back(
            model->rowsMoved.connect([run](std::size_t, std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->reset.connect(run));
        this->view->setModel(model);
        this->update();
        this->view->focus();
        this->update();
    }
    void edit(ItemKey k) {
        REQUIRE(this->view->beginEdit(k));
        this->type("MINE");
    }
};

}  // namespace

TEST_CASE_TEMPLATE("a commit from a model signal the view has not seen yet waits for it", View, wb::ListView,
                   wb::GridView) {
    BehindFixture<View> f;
    f.edit(1);
    int asked = 0;
    f.early = [&] {
        ++asked;
        CHECK_FALSE(f.view->commitEditor());
        CHECK(f.view->editing());
        CHECK(f.model->commits == 0);
    };
    Strings expect;
    std::vector<Ended> ended;
    SUBCASE("rows inserted above") {
        f.model->insert(0, "new");
        expect = {"new", "a", "MINE", "c", "d"};
        ended = {{2, 0, true}};
    }
    SUBCASE("a row removed above") {
        f.model->remove(0);
        expect = {"MINE", "c", "d"};
        ended = {{0, 0, true}};
    }
    SUBCASE("rows moved") {
        f.model->move(0, 1, 3);
        expect = {"MINE", "c", "d", "a"};
        ended = {{0, 0, true}};
    }
    SUBCASE("the edited row removed") {
        f.model->remove(1);
        expect = {"a", "c", "d"};
        ended = {{1, 0, false}};
    }
    SUBCASE("a reset to as many rows") {
        f.model->setRows({"p", "q", "r", "s"});
        expect = {"p", "q", "r", "s"};
        ended = {{1, 0, false}};
    }
    f.update();
    CHECK(asked == 1);
    CHECK(f.model->all() == expect);
    CHECK(f.ended == ended);
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
}

TEST_CASE_TEMPLATE("beginEdit from a model signal the view has not seen yet does nothing", View, wb::ListView,
                   wb::GridView) {
    const std::vector<std::function<void(EditModel&)>> changes{
        [](EditModel& m) { m.insert(0, "new"); },
        [](EditModel& m) { m.remove(0); },
        [](EditModel& m) { m.move(0, 1, 3); },
        [](EditModel& m) { m.setRows({"p", "q", "r", "s"}); },
    };
    for (std::size_t change = 0; change < changes.size(); ++change) {
        for (const bool open : {false, true}) {
            CAPTURE(change);
            CAPTURE(open);
            BehindFixture<View> f;
            if (open) f.edit(1);
            f.started.clear();
            int asked = 0;
            f.early = [&] {
                ++asked;
                CHECK_FALSE(f.view->beginEdit(0));
                CHECK(f.view->editing() == open);
                CHECK(f.model->commits == 0);
            };
            changes[change](*f.model);
            const Strings expect = f.model->all();
            f.update();
            CHECK(asked == 1);
            CHECK(f.started.empty());
            CHECK(f.view->editing() == (open && change != 3));
            CHECK(f.model->all() == expect);
            f.early = nullptr;
            CHECK(f.view->beginEdit(0));  // caught up
        }
    }
}

TEST_CASE("a second view on the model commits and edits only once it has caught up") {
    ListFixture f({"a", "b", "c"});
    auto model = std::make_shared<EditModel>(Strings{"a", "b", "c"});
    wb::ListView& first = f.column.add<wb::ListView>();
    first.setModel(model);
    f.view->setModel(model);
    f.update();
    first.setCurrent(1);
    f.view->focus();
    f.edit(1, "MINE");
    bool answer = true;
    SUBCASE("commit") {
        first.currentChanged.connect([&](std::optional<ItemKey>) { answer = f.view->commitEditor(); });
        model->insert(0, "new");
        CHECK_FALSE(answer);
        f.update();
        CHECK(model->all() == Strings{"new", "a", "MINE", "c"});
        CHECK(f.ended == std::vector<Ended>{{2, 0, true}});
    }
    SUBCASE("beginEdit") {
        first.currentChanged.connect([&](std::optional<ItemKey> k) { answer = f.view->beginEdit(*k); });
        model->insert(0, "new");
        CHECK_FALSE(answer);
        f.update();
        CHECK(f.view->editing());
        CHECK(f.editor()->text() == "MINE");
        CHECK(model->all() == Strings{"new", "a", "b", "c"});
    }
}

TEST_CASE("a handler that runs once the view has caught up commits and edits at once") {
    BehindFixture<wb::ListView> f;
    f.view->setCurrent(2);
    f.edit(1);
    int runs = 0;
    f.view->currentChanged.connect([&](std::optional<ItemKey>) {
        if (runs++ > 0) return;
        CHECK(f.view->commitEditor());
        CHECK(f.view->beginEdit(3));
    });
    f.model->insert(0, "new");  // inside this emission
    CHECK(runs > 0);
    CHECK(f.model->all() == Strings{"new", "a", "MINE", "c", "d"});
    CHECK(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{2, 0, true}});
    f.update();
    CHECK(f.editor()->text() == "c");
}

TEST_CASE("a change made inside another change's signal leaves the edit on its row") {
    // The view sees the inner change first, then the outer one.
    BehindFixture<wb::ListView> f;
    f.edit(1);  // "b"
    int depth = 0;
    std::function<void()> inner;
    f.early = [&] {
        if (depth++ == 0) inner();
        f.view->commitEditor();
    };
    Strings expect;
    SUBCASE("two inserts whose order matters") {
        inner = [&] { f.model->insert(2, "in"); };
        f.model->insert(0, "out");
        expect = {"out", "a", "in", "MINE", "c", "d"};
    }
    SUBCASE("the inserted row removed again") {
        inner = [&] { f.model->remove(0); };
        f.model->insert(0, "out");
        expect = {"a", "MINE", "c", "d"};
    }
    SUBCASE("an insert past the rows the view knows") {
        inner = [&] { f.model->insert(5, "in"); };
        f.model->insert(0, "out");
        expect = {"out", "a", "MINE", "c", "d", "in"};
    }
    SUBCASE("a move inside a removal") {
        inner = [&] { f.model->move(0, 1, 2); };
        f.model->remove(0);
        expect = {"c", "d", "MINE"};
    }
    SUBCASE("the row removed inside an insert") {
        inner = [&] { f.model->remove(2); };
        f.model->insert(0, "out");
        expect = {"out", "a", "c", "d"};
    }
    SUBCASE("a reset inside an insert") {
        inner = [&] { f.model->setRows({"p", "q", "r"}); };
        f.model->insert(0, "out");
        expect = {"p", "q", "r"};
    }
    f.update();
    f.update();
    CHECK(depth == 2);
    CHECK(f.model->all() == expect);
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended.size() == 1);
}

TEST_CASE("a view given its model during an emission knows the rows as they are") {
    ListFixture f;
    auto model = std::make_shared<EditModel>(Strings{"a", "b"});
    bool began = false;
    const wb::ScopedConnection c = model->rowsInserted.connect([&](std::size_t, std::size_t) {
        f.view->setModel(model);
        began = f.view->beginEdit(1);
    });
    model->insert(0, "new");
    CHECK(began);
    f.type("MINE");
    f.key(Key::Enter);
    CHECK(model->all() == Strings{"new", "MINE", "b"});
}

TEST_CASE("a view behind one model is not behind the next") {
    BehindFixture<wb::ListView> f;
    auto next = std::make_shared<EditModel>(Strings{"p", "q"});
    f.early = [&] {
        CHECK_FALSE(f.view->beginEdit(0));
        f.view->setModel(next);
        CHECK(f.view->beginEdit(0));
    };
    f.model->insert(0, "new");
    f.type("MINE");
    CHECK(f.view->commitEditor());
    CHECK(next->all() == Strings{"MINE", "q"});
    CHECK(f.model->all() == Strings{"new", "a", "b", "c", "d"});
}

TEST_CASE("a change the view never heard of cancels the edit") {
    BehindFixture<wb::ListView> f;
    f.edit(1);
    f.early = [] { throw std::runtime_error("app"); };
    CHECK_THROWS_AS(f.model->insert(0, "new"), std::runtime_error);
    f.view->commitEditor();
    f.update();
    CHECK(f.model->all() == Strings{"new", "a", "b", "c", "d"});
    CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
}

TEST_CASE("a tree edits nothing through a reset it has not seen yet") {
    TreeFixture f;
    f.view->setModel(nullptr);
    bool answer = true;
    const wb::ScopedConnection c = f.store->reset.connect([&] { answer = f.view->commitEditor(); });
    f.view->setModel(f.store);
    f.update();
    REQUIRE(f.view->beginEdit(f.b));
    f.type("MINE");
    f.store->reset.emit();
    CHECK_FALSE(answer);
    f.update();
    CHECK(f.store->text(f.b, 0) == "b");
    CHECK(f.ended == std::vector<Ended>{{f.b, 0, false}});
}

namespace {

// A list in an open popup, with an edit open and typed text.
struct PopupFixture : Fixture<wb::ListView> {
    std::shared_ptr<EditModel> model = std::make_shared<EditModel>(Strings{"a", "b"});
    wb::Popup& popup = win.overlay().add<wb::Popup>();
    PopupFixture() {
        view->moveTo(popup);
        view->setModel(model);
        update();
        popup.open(other);
        update();
        REQUIRE(view->beginEdit(0));
        type("typed");
    }
};

}  // namespace

TEST_CASE("Escape and Back in a popup cancel the edit first, then close the popup") {
    PopupFixture f;
    Key key = Key::Escape;
    SUBCASE("Escape") {}
    SUBCASE("Back") { key = Key::Back; }
    int backs = 0;
    f.win.backRequested.connect([&] { ++backs; });
    f.key(key);
    CHECK(f.popup.isOpen());
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    f.key(key);
    CHECK_FALSE(f.popup.isOpen());
    CHECK(f.model->all() == Strings{"a", "b"});
    CHECK(f.model->commits == 0);
    CHECK(backs == 0);
}

TEST_CASE("gamepad B in a popup cancels the edit first") {
    PopupFixture f;
    wb::GamepadEvent b{};
    b.button = wb::GamepadButton::B;
    b.down = true;
    f.ctx.queueEvent(f.win.id(), b);
    f.update();
    CHECK(f.popup.isOpen());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    CHECK(f.model->commits == 0);
}

TEST_CASE("a composition in a popup's editor keeps Escape") {
    PopupFixture f;
    f.compose("ni");
    f.key(Key::Escape);
    CHECK(f.popup.isOpen());
    CHECK(f.view->editing());
}

TEST_CASE("a menu opened over an editor in a popup takes Escape first") {
    PopupFixture f;
    wb::Menu& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Item", [] {});
    f.view->setContextMenu(&menu);
    f.editor()->setEditMenu(false);  // else its own menu opens
    f.key(Key::Menu);
    REQUIRE(menu.isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(menu.isOpen());
    CHECK(f.popup.isOpen());
    CHECK(f.view->editing());
    CHECK(f.editor()->hasFocus());
    f.key(Key::Escape);
    CHECK(f.popup.isOpen());
    CHECK_FALSE(f.view->editing());
    f.key(Key::Escape);
    CHECK_FALSE(f.popup.isOpen());
    CHECK(f.model->commits == 0);
}

TEST_CASE("a popup without the editor closes on Escape and leaves the edit") {
    ListFixture f;
    f.edit(0, "typed");
    wb::Popup& popup = f.win.overlay().add<wb::Popup>();
    popup.add<wb::Label>("hint");
    popup.open(f.other);
    f.update();
    REQUIRE(f.editor()->hasFocus());
    f.key(Key::Escape);
    CHECK_FALSE(popup.isOpen());
    CHECK(f.view->editing());
}

namespace {

struct MenuFixture : ListFixture {
    wb::Menu& menu = win.overlay().add<wb::Menu>();
    std::function<void()> action;
    MenuFixture() : ListFixture({"a", "b", "c"}) {
        // The menus here are the view's and the app's, not the editor's own edit menu.
        view->editStarted.connect([](ItemKey, std::size_t, TextField& t) { t.setEditMenu(false); });
        menu.addAction("Item", [this] {
            if (action) action();
        });
    }
    void openMenu(bool keyboard) {
        if (keyboard) {
            key(Key::Menu);
        } else {
            const wb::Vec2 at = editor()->bounds().center();
            pointer(PointerAction::Down, at, 2);
            pointer(PointerAction::Up, at, 2);
        }
        update();
        update();
    }
    void runItem() {
        key(Key::Down);
        if (menu.isOpen()) key(Key::Enter);
        update();
    }
};

}  // namespace

TEST_CASE("a context menu over the editor keeps the edit open") {
    MenuFixture f;
    bool keyboard = false, onField = false;
    SUBCASE("the view's, by a right click") {}
    SUBCASE("the view's, by the Menu key") { keyboard = true; }
    SUBCASE("the field's, by a right click") { onField = true; }
    SUBCASE("the field's, by the Menu key") { keyboard = onField = true; }
    if (onField)
        f.view->editStarted.connect([&](ItemKey, std::size_t, TextField& t) { t.setContextMenu(&f.menu); });
    else
        f.view->setContextMenu(&f.menu);
    f.edit(1, "typed");
    f.openMenu(keyboard);
    CHECK(f.menu.isOpen());
    CHECK(f.view->editing());
    CHECK(f.model->commits == 0);
    f.key(Key::Escape);
    CHECK_FALSE(f.menu.isOpen());
    REQUIRE(f.view->editing());
    CHECK(f.editor()->hasFocus());
    CHECK(f.editor()->text() == "typed");
    f.key(Key::Enter);
    CHECK(f.model->all() == Strings{"a", "typed", "c"});
    CHECK(f.view->hasFocus());
    CHECK(f.ended.size() == 1);
}

TEST_CASE("a menu that closes with the focus elsewhere commits the edit") {
    MenuFixture f;
    f.view->setContextMenu(&f.menu);
    f.edit(1, "typed");
    f.openMenu(false);
    REQUIRE(f.menu.isOpen());
    f.action = [&] { f.other.focus(); };
    f.runItem();
    CHECK_FALSE(f.menu.isOpen());
    CHECK(f.other.hasFocus());
    CHECK_FALSE(f.view->editing());
    CHECK(f.model->all() == Strings{"a", "typed", "c"});
}

TEST_CASE("a menu over the editor that takes its row away leaves the focus on the view") {
    MenuFixture f;
    f.view->setContextMenu(&f.menu);
    f.edit(1, "typed");
    f.openMenu(false);
    REQUIRE(f.menu.isOpen());
    SUBCASE("its action") {
        f.action = [&] { f.model->remove(1); };
        f.runItem();
    }
    SUBCASE("while it is open") {
        f.model->remove(1);
        f.update();
    }
    f.update();
    CHECK_FALSE(f.menu.isOpen());
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
    CHECK(f.model->all() == Strings{"a", "c"});
    CHECK(f.model->commits == 0);
    CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
}

TEST_CASE("an exception from the commit of a lost focus ends the edit") {
    ListFixture f;
    f.edit(0, "x");
    f.model->inCommit = [] { throw std::runtime_error("disk"); };
    f.other.focus();
    CHECK_THROWS_AS(f.update(), std::runtime_error);
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    f.update();
    CHECK_FALSE(f.editor());
    CHECK(f.other.hasFocus());
    CHECK(f.model->at(0) == "one");
}

TEST_CASE("an exception from a commit that waited for the model ends an edit without the focus") {
    BehindFixture<wb::ListView> f;
    f.edit(1);
    f.model->inCommit = [] { throw std::runtime_error("disk"); };
    f.early = [&] {
        CHECK_FALSE(f.view->commitEditor());
        f.other.focus();
    };
    f.model->insert(0, "new");
    CHECK_THROWS_AS(f.update(), std::runtime_error);
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended == std::vector<Ended>{{2, 0, false}});
    f.update();
    CHECK(f.model->all() == Strings{"new", "a", "b", "c", "d"});
}

TEST_CASE("a menu over the editor that is removed instead of closed lets the edit commit") {
    MenuFixture f;
    f.view->setContextMenu(&f.menu);
    f.edit(1, "typed");
    f.openMenu(false);
    REQUIRE(f.menu.isOpen());
    f.menu.remove(wb::Transition::Immediate);
    f.update();
    f.update();
    CHECK_FALSE(f.view->editing());
    CHECK(f.model->all() == Strings{"a", "typed", "c"});
    CHECK(f.ended.size() == 1);
}

// ---- The text an edit starts from ----

namespace {

// Shows "name  (kind)" and edits the name alone.
struct Kinds : wb::ListModel {
    std::vector<std::string> names{"Play", "Quit", "Back"};
    std::size_t rowCount() const override { return names.size(); }
    std::string text(std::size_t row, std::size_t) const override { return names.at(row) + "  (Button)"; }
    bool canEdit(std::size_t, std::size_t) const override { return true; }
    std::optional<std::string> editText(std::size_t row, std::size_t) const override { return names.at(row); }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
        names.at(row) = std::move(text);
        rowsChanged.emit(row, 1);
        return std::nullopt;
    }
};
// As Kinds, as a tree with stable ids 1, 2, 3 (with `flip`, shown backwards); every edit resets it.
struct KindTree : wb::TreeModel {
    std::vector<std::string> names{"Play", "Quit", "Back"};
    std::vector<ItemKey> order{1, 2, 3};
    std::function<void()> inCommit;
    std::size_t childCount(ItemKey parent) const override { return parent == wb::kRootItem ? order.size() : 0; }
    ItemKey child(ItemKey, std::size_t i) const override { return order.at(i); }
    std::string text(ItemKey item, std::size_t) const override { return names.at(item - 1) + "  (Button)"; }
    bool canEdit(ItemKey, std::size_t) const override { return true; }
    std::optional<std::string> editText(ItemKey item, std::size_t) const override { return names.at(item - 1); }
    std::optional<std::string> commitEdit(ItemKey item, std::size_t, std::string text) override {
        names.at(item - 1) = std::move(text);
        if (inCommit) inCommit();
        reset.emit();
        return std::nullopt;
    }
};

template <class View>
void editsTheName(const std::shared_ptr<Kinds>& model) {
    Fixture<View> f;
    f.view->setModel(model);
    f.update();
    REQUIRE(f.view->beginEdit(1));
    CHECK(f.editor()->text() == "Quit");
    CHECK(f.editor()->selectedText() == "Quit");
    CHECK(f.editor()->label() == "Quit  (Button)");  // named as the row reads
    f.key(Key::Enter);  // left as it was
    CHECK(f.ended == std::vector<Ended>{{1, 0, false}});
    REQUIRE(f.view->beginEdit(1));
    f.type("Exit");
    f.key(Key::Enter);
    CHECK(model->names == Strings{"Play", "Exit", "Back"});
}

}  // namespace

TEST_CASE("an edit starts from the model's editText") {
    SUBCASE("a list") { editsTheName<wb::ListView>(std::make_shared<Kinds>()); }
    SUBCASE("a grid") { editsTheName<wb::GridView>(std::make_shared<Kinds>()); }
    SUBCASE("a tree") {
        Fixture<wb::TreeView> f;
        auto model = std::make_shared<KindTree>();
        f.view->setModel(model);
        f.update();
        REQUIRE(f.view->beginEdit(2));
        CHECK(f.editor()->text() == "Quit");
        CHECK(f.editor()->label() == "Quit  (Button)");
        f.type("Exit");
        f.key(Key::Enter);
        CHECK(model->names == Strings{"Play", "Exit", "Back"});
    }
}

TEST_CASE("Tab goes on to the next item of a tree that commitEdit resets") {
    Fixture<wb::TreeView> f;
    auto model = std::make_shared<KindTree>();
    f.view->setModel(model);
    f.update();
    REQUIRE(f.view->beginEdit(1));
    f.type("Start");
    SUBCASE("the item that was next") {
        SUBCASE("in its place") {}
        SUBCASE("elsewhere by now") {
            model->inCommit = [&] { model->order = {3, 2, 1}; };
        }
        f.key(Key::Tab);
        CHECK(f.ended == std::vector<Ended>{{1, 0, true}});
        REQUIRE(f.view->editing());
        CHECK(f.editor()->text() == "Quit");
        CHECK(f.editor()->hasFocus());
        CHECK(f.view->current() == ItemKey{2});
        f.type("Exit");
        f.key(Key::Tab, kShift);  // back to where it came from, or on in the new order
        CHECK(model->names == Strings{"Start", "Exit", "Back"});
        REQUIRE(f.view->editing());
        CHECK(f.editor()->text() == (model->order.front() == 1 ? "Start" : "Back"));
    }
    SUBCASE("gone") {
        model->inCommit = [&] { model->order = {1, 3}; };
        f.key(Key::Tab);
        CHECK_FALSE(f.view->editing());
        CHECK(f.view->hasFocus());
    }
    SUBCASE("another model's item of the same id is not it") {
        auto other = std::make_shared<KindTree>();
        model->inCommit = [&] { f.view->setModel(other); };
        f.key(Key::Tab);
        CHECK_FALSE(f.view->editing());
        CHECK(f.view->hasFocus());
        CHECK(other->names == Strings{"Play", "Quit", "Back"});
    }
}

TEST_CASE("Tab ends the edit when commitEdit resets a list, whose rows may all be others") {
    ListFixture f({"a", "b"});
    f.model->inCommit = [&] { f.model->reset.emit(); };
    f.edit(0, "A");
    f.key(Key::Tab);
    CHECK(f.model->at(0) == "A");
    CHECK_FALSE(f.view->editing());
    CHECK(f.view->hasFocus());
}

TEST_CASE("an edit whose row went ends though a selectionChanged handler threw") {
    ListFixture f({"one", "two", "three"});
    REQUIRE(f.view->setCurrent(1));
    wb::ItemSelection s;
    s.add(1, 1);
    f.view->setSelection(s);
    f.edit(1, "typed");
    bool boom = true;
    f.view->selectionChanged.connect([&] {
        if (std::exchange(boom, false)) throw std::runtime_error("app");
    });
    CHECK_THROWS_AS(f.model->remove(1), std::runtime_error);
    f.update();
    CHECK_FALSE(f.view->editing());
    CHECK(f.ended.size() == 1);
    CHECK(f.model->commits == 0);
}

TEST_CASE("the repeats of the Escape that cancelled an edit go nowhere until it is released") {
    const auto press = [](auto& f, Key k, bool down, bool repeat) {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{k, down, repeat, {}});
        f.ctx.update(0);
    };
    SUBCASE("they reach no ancestor") {
        ListFixture f;
        f.edit(1, "changed");
        f.panel.keys.clear();
        press(f, Key::Escape, true, false);
        REQUIRE_FALSE(f.view->editing());
        for (int i = 0; i < 3; ++i) press(f, Key::Escape, true, true);
        CHECK(f.panel.keys.empty());
        // Another key meanwhile is its own.
        f.key(Key::F5);
        CHECK(f.panel.keys == std::vector<Key>{Key::F5});
        press(f, Key::Escape, true, true);
        CHECK(f.panel.keys == std::vector<Key>{Key::F5});
        press(f, Key::Escape, false, false);
        press(f, Key::Escape, true, false);
        press(f, Key::Escape, true, true);  // of a press that cancelled nothing
        CHECK(f.panel.keys == std::vector<Key>{Key::F5, Key::Escape, Key::Escape});
    }
    SUBCASE("a new press counts though the release was lost") {
        ListFixture f;
        f.edit(1, "changed");
        f.panel.keys.clear();
        press(f, Key::Escape, true, false);
        press(f, Key::Escape, true, false);
        press(f, Key::Escape, true, true);
        CHECK(f.panel.keys == std::vector<Key>{Key::Escape, Key::Escape});
    }
    SUBCASE("they do not close the popup the view is in") {
        Key key = Key::Escape;
        SUBCASE("Escape") {}
        SUBCASE("Back") { key = Key::Back; }
        PopupFixture f;
        press(f, key, true, false);
        REQUIRE_FALSE(f.view->editing());
        for (int i = 0; i < 3; ++i) press(f, key, true, true);
        CHECK(f.popup.isOpen());
        press(f, key, false, false);
        f.key(key);
        CHECK_FALSE(f.popup.isOpen());
    }
    SUBCASE("an Escape that ended only a composition swallows nothing") {
        ListFixture f;
        f.edit(1, "changed");
        f.compose("ni");
        press(f, Key::Escape, true, false);
        REQUIRE(f.view->editing());
        f.compose("");
        press(f, Key::Escape, true, true);
        CHECK_FALSE(f.view->editing());
    }
    SUBCASE("the edit's end removes the view") {
        ListFixture f;
        f.edit(1, "changed");
        f.panel.keys.clear();
        f.view->editEnded.connect([&](ItemKey, std::size_t, bool) { f.view->remove(wb::Transition::Immediate); });
        press(f, Key::Escape, true, false);
        CHECK(f.view == nullptr);
        f.panel.setFocusable(true);
        f.panel.focus();
        press(f, Key::Escape, true, true);
        CHECK(f.panel.keys.empty());
        press(f, Key::Escape, false, false);
        press(f, Key::Escape, true, false);
        CHECK(f.panel.keys == std::vector<Key>{Key::Escape});
    }
}

// ---- A screen reader's Edit ----

namespace {

using wb::AccessAction;
using wb::AccessNodeId;

// A fixture read by a screen reader. The row under test is its view's row 1.
template <class F>
struct Read {
    wb::test::RecordingAccessBridge bridge;  // outlives the context
    F f;

    Read() {
        f.ctx.setAccessibilityBridge(&bridge);
        f.ctx.setScreenReaderActive(true);
        f.update();
        f.update();
    }
    const wb::AccessNode& node(AccessNodeId id) {
        const wb::AccessNode* n = f.ctx.accessibilityTree()->node(id);
        REQUIRE(n);
        return *n;
    }
    // The part Edit is asked of, for row `row`.
    AccessNodeId id(std::size_t row) const { return f.editId(row); }
    bool offers(std::size_t row, AccessAction a = AccessAction::Edit) { return node(id(row)).info.actions.has(a); }
    // A request as a bridge makes it: the node is read first. The next update runs it.
    bool ask(std::size_t row, AccessAction a = AccessAction::Edit) {
        node(id(row));
        return f.ctx.requestAccessibilityAction(id(row), a);
    }
};

struct ReadList : ListFixture {
    static constexpr std::size_t kColumn = 0;
    bool can = true;
    ReadList() : ListFixture({"one", "two", "three"}) {
        model->can = [this](std::size_t) { return can; };
    }
    wb::Widget& parts() { return *view; }
    AccessNodeId editId(std::size_t row) const { return {view->serial(), static_cast<std::uint32_t>(row + 1)}; }
    void insertAbove() { model->insert(0, "new"); }
    void removeRow() { model->remove(1); }
    std::string openText() const { return "two"; }
};

struct ReadGrid : Fixture<wb::GridView> {
    static constexpr std::size_t kColumn = 0;
    std::shared_ptr<EditModel> model = std::make_shared<EditModel>(Strings{"one", "two", "three"});
    bool can = true;
    ReadGrid() {
        model->can = [this](std::size_t) { return can; };
        view->setModel(model);
    }
    wb::Widget& parts() { return *view; }
    AccessNodeId editId(std::size_t row) const { return {view->serial(), static_cast<std::uint32_t>(row + 1)}; }
    void insertAbove() { model->insert(0, "new"); }
    void removeRow() { model->remove(1); }
    std::string openText() const { return "two"; }
};

struct ReadTree : Fixture<wb::TreeView> {
    static constexpr std::size_t kColumn = 0;
    struct Store : wb::TreeStore {
        bool can = true;
        bool canEdit(ItemKey item, std::size_t col) const override { return can && TreeStore::canEdit(item, col); }
    };
    std::shared_ptr<Store> model = std::make_shared<Store>();
    bool& can = model->can;
    ItemKey one = model->add(wb::kRootItem, "one"), two = model->add(wb::kRootItem, "two");
    ReadTree() { view->setModel(model); }
    wb::Widget& parts() { return *view; }
    AccessNodeId editId(std::size_t row) const { return {view->serial(), static_cast<std::uint32_t>(row + 1)}; }
    void insertAbove() { model->add(wb::kRootItem, "new", std::nullopt, 0); }
    void removeRow() { model->remove(two); }
    std::string openText() const { return "two"; }
};

// A table of two columns: Edit is asked of the second one's cell.
struct ReadTable {
    static constexpr std::size_t kColumn = 1;
    struct Cells : wb::ListModel {
        std::vector<std::string> names{"one", "two", "three"};
        std::vector<std::string> notes{"one!", "two!", "three!"};
        bool can = true;
        std::size_t rowCount() const override { return names.size(); }
        std::string text(std::size_t row, std::size_t column) const override {
            return column == 1 ? notes.at(row) : names.at(row);
        }
        bool canEdit(std::size_t, std::size_t column) const override { return can && column == 1; }
        std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
            notes.at(row) = std::move(text);
            rowsChanged.emit(row, 1);
            return std::nullopt;
        }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::TableView* view = &win.root().add<wb::TableView>();
    std::shared_ptr<Cells> model = std::make_shared<Cells>();
    bool& can = model->can;
    std::vector<std::pair<ItemKey, std::size_t>> started;
    std::vector<Ended> ended;
    ReadTable() {
        view->setColumns({{.title = "A", .width = 80}, {.title = "B", .width = 80}});
        view->setModel(model);
        view->setEditable(true);
        view->editStarted.connect([this](ItemKey k, std::size_t c, TextField&) { started.emplace_back(k, c); });
        view->editEnded.connect([this](ItemKey k, std::size_t c, bool ok) { ended.emplace_back(k, c, ok); });
    }
    void update() { ctx.update(0); }
    wb::Widget& parts() { return view->body(); }
    // Three parts a row: the row, then its cells.
    AccessNodeId editId(std::size_t row) const {
        return {view->body().serial(), static_cast<std::uint32_t>(row * 3 + 2 + kColumn)};
    }
    void insertAbove() {
        model->names.insert(model->names.begin(), "new");
        model->notes.insert(model->notes.begin(), "new!");
        model->rowsInserted.emit(0, 1);
    }
    void removeRow() {
        model->names.erase(model->names.begin() + 1);
        model->notes.erase(model->notes.begin() + 1);
        model->rowsRemoved.emit(1, 1);
    }
    std::string openText() const { return "two!"; }
    TextField* editor() const {
        for (const auto& c : view->body().children())
            if (auto* t = dynamic_cast<TextField*>(c.get())) return t;
        return nullptr;
    }
};

}  // namespace

TEST_CASE_TEMPLATE("Edit is offered where SetText is", F, ReadList, ReadGrid, ReadTree, ReadTable) {
    Read<F> r;
    F& f = r.f;
    const auto offered = [&] {
        f.parts().notifyAccessibilityChanged();
        f.update();
        CHECK(r.offers(1) == r.offers(1, AccessAction::SetText));
        return r.offers(1);
    };
    CHECK(offered());
    f.can = false;
    CHECK_FALSE(offered());
    CHECK_FALSE(r.ask(1));
    f.can = true;
    CHECK(offered());
    f.view->setEditable(false);
    CHECK_FALSE(offered());
    f.view->setEditable(true);
    CHECK(offered());
    f.view->setEnabled(false);
    CHECK_FALSE(offered());
}

TEST_CASE("Edit is offered on a table's cells, not on its rows or a cell that cannot be edited") {
    Read<ReadTable> r;
    const std::uint64_t body = r.f.view->body().serial();
    CHECK_FALSE(r.node({body, 4}).info.actions.has(AccessAction::Edit));  // row 1
    CHECK_FALSE(r.node({body, 5}).info.actions.has(AccessAction::Edit));  // its first cell
    CHECK(r.node({body, 6}).info.actions.has(AccessAction::Edit));
}

TEST_CASE("Edit opens the table cell it was asked of when columns were moved and hidden") {
    Read<ReadTable> r;
    ReadTable& f = r.f;
    // Shown: C, then B, with D hidden between them. Only B can be edited.
    f.view->setColumns({{.title = "A", .width = 60},
                        {.title = "B", .width = 60, .modelColumn = 1},
                        {.title = "C", .width = 60, .modelColumn = 0},
                        {.title = "D", .width = 60, .modelColumn = 0}});
    f.view->moveColumn(1, 3);
    f.view->setColumnVisible(0, false);
    f.view->setColumnVisible(2, false);
    f.update();
    f.update();
    const AccessNodeId cell{f.view->body().serial(), 1 * 3 + 2 + 1};  // row 1, its second shown cell
    REQUIRE(r.node(cell).info.name == "two!");
    REQUIRE(f.ctx.requestAccessibilityAction(cell, AccessAction::Edit));
    f.update();
    REQUIRE(f.editor());
    CHECK(f.editor()->text() == "two!");
    CHECK(f.started == std::vector<std::pair<ItemKey, std::size_t>>{{1, 3}});
    CHECK(r.node({f.editor()->serial(), 0}).parent == cell);
}

TEST_CASE("Edit follows its table column until the update") {
    Read<ReadTable> r;
    ReadTable& f = r.f;
    REQUIRE(r.ask(1));
    bool opens = true;
    std::size_t column = 1;  // where the asked column stands at the update
    AccessNodeId cell = r.id(1);
    SUBCASE("the columns moved") {
        f.view->moveColumn(1, 0);
        column = 0;
        cell.part -= 1;  // the row's first cell now
    }
    SUBCASE("another column hidden") {
        f.view->setColumnVisible(0, false);
        cell = {cell.widget, 1 * 2 + 2};  // two parts a row now
    }
    SUBCASE("its own column hidden") {
        f.view->setColumnVisible(1, false);
        opens = false;
    }
    SUBCASE("the columns replaced") {
        f.view->setColumns({{.title = "A", .width = 80}, {.title = "B", .width = 80}});
        opens = false;
    }
    f.update();
    f.update();
    CHECK(f.view->editing() == opens);
    CHECK(f.ended.empty());
    if (!opens) {
        CHECK(f.editor() == nullptr);
        CHECK(f.started.empty());
        return;
    }
    REQUIRE(f.editor());
    CHECK(f.editor()->text() == "two!");
    CHECK(f.started == std::vector<std::pair<ItemKey, std::size_t>>{{1, column}});
    CHECK(r.node({f.editor()->serial(), 0}).parent == cell);
}

TEST_CASE_TEMPLATE("Edit commits the open edit first", F, ReadList, ReadGrid, ReadTree, ReadTable) {
    Read<F> r;
    F& f = r.f;
    std::size_t open = 0;
    SUBCASE("of another row") { open = 0; }
    SUBCASE("of the same one, which opens again") { open = 1; }
    REQUIRE(r.ask(open));
    f.update();
    REQUIRE(f.editor());
    const ItemKey first = f.started.at(0).first;
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"new"});
    f.update();
    REQUIRE(f.editor()->text() == "new");
    REQUIRE(f.ended.empty());

    REQUIRE(r.ask(1));
    f.update();
    f.update();
    CHECK(f.ended == std::vector<Ended>{{first, F::kColumn, true}});
    REQUIRE(f.started.size() == 2);
    CHECK((f.started[1].first == first) == (open == 1));
    CHECK(f.started[1].second == F::kColumn);
    REQUIRE(f.view->editing());
    REQUIRE(f.editor());
    CHECK(f.editor()->hasFocus());
    CHECK(f.editor()->text() == (open == 1 ? "new" : f.openText()));
    CHECK(r.node(r.id(open)).info.name == "new");
}

TEST_CASE_TEMPLATE("Edit survives a handler of editStarted that removes the view", F, ReadList, ReadGrid, ReadTree,
                   ReadTable) {
    Read<F> r;
    F& f = r.f;
    const AccessNodeId id = r.id(1);
    bool gone = false;
    const wb::ScopedConnection watch = f.view->destroyed.connect([&] { gone = true; });
    f.view->editStarted.connect([&](ItemKey, std::size_t, TextField&) { f.view->remove(wb::Transition::Immediate); });
    REQUIRE(r.ask(1));
    f.update();
    f.update();
    CHECK(gone);
    CHECK(f.started.size() == 1);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(id, AccessAction::Edit));
}

TEST_CASE("Edit is offered on a row whose edited text is not the shown one") {
    Read<ReadList> r;
    r.f.view->setModel(std::make_shared<Kinds>());
    r.f.update();
    r.f.update();
    CHECK(r.node(r.id(1)).info.editText == "Quit");
    REQUIRE(r.offers(1));
    // A client that can read only the shown text is not offered SetText there, but Edit.
    const wb::AccessActions shown = wb::detail::shownTextActions(r.node(r.id(1)).info);
    CHECK_FALSE(shown.has(AccessAction::SetText));
    CHECK(shown.has(AccessAction::Edit));
    REQUIRE(r.ask(1));
    r.f.update();
    REQUIRE(r.f.editor());
    CHECK(r.f.editor()->text() == "Quit");
}

TEST_CASE_TEMPLATE("Edit opens the editor", F, ReadList, ReadGrid, ReadTree, ReadTable) {
    Read<F> r;
    F& f = r.f;
    REQUIRE(r.ask(1));
    CHECK_FALSE(f.view->editing());  // the next update runs it
    f.update();
    REQUIRE(f.view->editing());
    REQUIRE(f.editor());
    CHECK(f.editor()->hasFocus());
    CHECK(f.editor()->text() == f.openText());
    REQUIRE(f.started.size() == 1);
    CHECK(f.started[0].second == F::kColumn);
    // The reader follows the focus into the editor, under the row or cell.
    const std::optional<AccessNodeId> focus = f.ctx.accessibilityTree()->focus();
    REQUIRE(focus);
    CHECK(*focus == AccessNodeId{f.editor()->serial(), 0});
    CHECK(r.node(*focus).parent == r.id(1));
    f.update();
    CHECK(f.view->editing());
    CHECK(f.started.size() == 1);
    CHECK(f.ended.empty());
}

TEST_CASE_TEMPLATE("Edit is refused for a row that changed", F, ReadList, ReadGrid, ReadTree, ReadTable) {
    Read<F> r;
    F& f = r.f;
    SUBCASE("read before an insert above it") {
        const std::uint64_t before = r.node(r.id(1)).partsChange;
        f.insertAbove();
        f.update();
        f.update();
        r.node(r.id(1));
        CHECK_FALSE(f.ctx.requestAccessibilityAction(r.id(1), AccessAction::Edit, {}, before));
        f.update();
        CHECK_FALSE(f.view->editing());
        CHECK(f.started.empty());
    }
    SUBCASE("removed before the update") {
        REQUIRE(r.ask(1));
        f.removeRow();
        f.update();
        f.update();
        CHECK_FALSE(f.view->editing());
        CHECK(f.started.empty());
    }
    SUBCASE("moved down before the update: the asked row opens") {
        REQUIRE(r.ask(1));
        f.insertAbove();
        f.update();
        f.update();
        REQUIRE(f.view->editing());
        REQUIRE(f.editor());
        CHECK(f.editor()->text() == f.openText());
        CHECK(f.started.size() == 1);
        CHECK(r.node({f.editor()->serial(), 0}).parent == r.id(2));
    }
}

TEST_CASE("Edit leaves Activate alone") {
    Read<ReadList> r;
    REQUIRE(r.ask(1, AccessAction::Activate));
    r.f.update();
    CHECK(r.f.activations == std::vector<ItemKey>{1});
    CHECK_FALSE(r.f.view->editing());
    REQUIRE(r.ask(1));
    r.f.update();
    CHECK(r.f.view->editing());
    CHECK(r.f.activations.size() == 1);

    // Activating these edits already.
    wb::TextField text;
    wb::ComboBox combo;
    wb::NumberField number;
    for (const wb::Widget* w : std::initializer_list<const wb::Widget*>{&text, &combo, &number}) {
        wb::AccessInfo info;
        w->describeAccessibilityInto(info);
        CHECK(info.actions.has(AccessAction::SetText));
        CHECK_FALSE(info.actions.has(AccessAction::Edit));
    }
}

// ---- Disabled rows ----

TEST_CASE("a disabled row cannot be edited, and Tab passes over it") {
    ListFixture f({"one", "two", "three"});
    f.model->setEnabled(1, false);
    f.update();
    CHECK_FALSE(f.view->beginEdit(1));
    f.view->setCurrent(1);
    f.key(Key::F2);
    CHECK_FALSE(f.view->editing());
    f.doubleClick(f.row(1));
    CHECK_FALSE(f.view->editing());
    CHECK(f.activations.empty());
    REQUIRE(f.view->beginEdit(0));
    f.key(Key::Tab);
    REQUIRE(f.view->editing());
    CHECK(f.started.back() == std::pair<ItemKey, std::size_t>{2, 0});
}

TEST_CASE("an edit in a row that is disabled is cancelled") {
    ListFixture f;
    f.edit(0, "zwei");
    f.model->setEnabled(1, false);  // another row
    f.update();
    CHECK(f.view->editing());
    f.model->setEnabled(0, false);
    SUBCASE("by the next update") {}
    SUBCASE("before a commit in between") { f.view->commitEditor(); }
    f.update();
    CHECK_FALSE(f.view->editing());
    CHECK_FALSE(f.editor());
    CHECK(f.ended == std::vector<Ended>{{0, 0, false}});
    CHECK(f.model->at(0) == "one");
    CHECK(f.model->commits == 0);
    CHECK(f.view->hasFocus());
}

TEST_CASE("a commit that disables its own row still takes the text") {
    ListFixture f;
    f.edit(0, "zwei");
    f.model->inCommit = [&] { f.model->setEnabled(0, false); };
    f.key(Key::Enter);
    f.update();
    CHECK(f.model->at(0) == "zwei");
    CHECK(f.ended == std::vector<Ended>{{0, 0, true}});
    CHECK_FALSE(f.view->editing());
}

TEST_CASE("a tree's edit ends when its item is disabled") {
    TreeFixture f;
    REQUIRE(f.view->beginEdit(f.a));
    f.type("new");
    f.store->setEnabled(f.a, false);
    f.update();
    CHECK_FALSE(f.view->editing());
    CHECK(f.store->text(f.a, 0) == "a");
    CHECK_FALSE(f.view->beginEdit(f.a));
}
