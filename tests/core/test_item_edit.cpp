// Editing in place in ListView, TreeView and GridView (ItemView::setEditable).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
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
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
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
    KeyPanel& panel = win.root().add<KeyPanel>();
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
