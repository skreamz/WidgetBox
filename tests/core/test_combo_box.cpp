// ComboBox: an editable TextField with a filtered list that never takes focus.
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ComboBox;
using wb::ComboFilter;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;

const std::vector<std::string> kItems{"Default", "Enemy", "Player", "UI", "Water"};

// A container that records the keys bubbling to it and consumes none.
struct KeySink : wb::Column {
    std::vector<Key> keys;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return false;
    }
};

std::vector<wb::Popup*> popups(wb::Window& w) {
    std::vector<wb::Popup*> out;
    for (auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get())) out.push_back(p);
    return out;
}

bool anyPopupOpen(wb::Window& w) {
    for (wb::Popup* p : popups(w))
        if (p->isOpen()) return true;
    return false;
}

// The list inside the window's (single) ComboBox popup, or null.
wb::ListView* listOf(wb::Window& w) {
    for (wb::Popup* p : popups(w))
        for (auto& c : p->children())
            if (auto* l = dynamic_cast<wb::ListView*>(c.get())) return l;
    return nullptr;
}

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

// A ComboBox above a Button, in a key-recording Column at the window's top-left.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    KeySink& col;
    ComboBox& cb;
    wb::Button& other;
    std::vector<std::string> log;  // "chosen:<i>" and "commit:<text>", in order
    int blurs = 0;

    explicit Fixture(std::vector<std::string> items = kItems, wb::Size size = {300, 400})
        : win(ctx.createWindow({.size = size})),
          col(win.root().add<KeySink>()),
          cb(col.add<ComboBox>(std::move(items))),
          other(col.add<wb::Button>("other")) {
        ctx.setPlatform(&platform);
        cb.layout().crossAlign = wb::Align::Start;
        other.layout().crossAlign = wb::Align::Start;
        cb.onItemChosen([this](std::size_t i) { log.push_back("chosen:" + std::to_string(i)); })
            .onCommit([this](const std::string& s) { log.push_back("commit:" + s); });
        cb.blurred.connect([this] { ++blurs; });
        ctx.update(0);
    }
    void focusField() {
        cb.focus();
        ctx.update(0);
        REQUIRE(cb.hasFocus());
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p);
        ptr(PointerAction::Up, p);
        ctx.update(1);  // past the double-click interval
    }
    // The middle of the arrow, inside the field's right padding and reserved inset.
    wb::Vec2 arrowPoint() const {
        const wb::Rect b = cb.bounds();
        return {b.x + b.w - cb.style().padding.right - ComboBox::kArrowWidth * 0.5f, b.center().y};
    }
    wb::Vec2 rowPoint(std::size_t row) {
        wb::ListView* l = listOf(win);
        REQUIRE(l);
        const wb::Rect r = l->itemRect(row);
        return {r.x + 10, r.y + r.h * 0.5f};
    }
};

}  // namespace

TEST_CASE("a ComboBox is a TextField with Role::Dropdown, an arrow part and TextField's look") {
    Fixture f;
    CHECK(f.cb.typeName() == "ComboBox");
    CHECK(f.cb.role() == wb::Role::Dropdown);
    CHECK(f.cb.items() == kItems);
    CHECK(f.cb.filter() == ComboFilter::Contains);
    CHECK(f.cb.customTextAllowed());
    CHECK(f.cb.currentIndex() == std::nullopt);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.shownItems().empty());
    CHECK_FALSE(f.cb.highlighted());
    CHECK(popups(f.win).empty());  // the list is created on the first open
    const wb::Theme& th = f.ctx.theme();
    CHECK(f.cb.style().background == th.resolve("TextField", "", {}).background);
    CHECK(f.cb.style().padding == th.resolve("TextField", "", {}).padding);
    CHECK(th.resolve("ComboBox", "", {}, "arrow").foreground == th.tokens().palette.textMuted);
    CHECK(th.resolve("ComboBox", "", wb::WidgetState::Focused).border == th.resolve("TextField", "", wb::WidgetState::Focused).border);
    CHECK(th.resolve("ComboList", "", {}).background == wb::Color{0, 0, 0, 0});
    // The arrow's room: 24 more than a TextField.
    auto& plain = f.col.add<wb::TextField>();
    plain.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    CHECK(f.cb.bounds().w == doctest::Approx(plain.bounds().w + 24));
}

TEST_CASE("typing filters the list by substring and Down highlights the first match") {
    Fixture f;
    f.focusField();
    f.type("e");
    REQUIRE(f.cb.isOpen());
    CHECK_FALSE(f.cb.highlighted());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 4});  // ASCII case-insensitive: "Enemy"
    wb::ListView* l = listOf(f.win);
    REQUIRE(l);
    CHECK(l->typeName() == "ComboList");
    CHECK(l->count() == 4);
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == 0u);
    CHECK(f.cb.hasFocus());
    REQUIRE(l->itemAt(0));
    CHECK(l->itemAt(0)->typeName() == "ListRow");
    CHECK(checked(*l->itemAt(0)));
    CHECK(l->itemAt(0)->tag().empty());  // never the inactive look
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == 1u);
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == 4u);  // the fourth row is Water
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == 4u);  // clamped
    f.key(Key::Up);
    CHECK(f.cb.highlighted() == 2u);
    // Typing again refilters and highlights nothing.
    f.type("m");
    CHECK(f.cb.text() == "em");
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{1});
    CHECK_FALSE(f.cb.highlighted());
    // No match closes the list.
    f.type("q");
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.log.empty());
}

TEST_CASE("Prefix filters by the start of each item") {
    Fixture f;
    f.cb.setFilter(ComboFilter::Prefix);
    CHECK(f.cb.filter() == ComboFilter::Prefix);
    f.focusField();
    f.type("e");
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{1});
    f.key(Key::Backspace);
    f.type("u");
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{3});
    f.type("x");
    CHECK_FALSE(f.cb.isOpen());
    // ShowAll shows every item whatever the text.
    f.cb.setFilter(ComboFilter::ShowAll);
    f.type("y");
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 3, 4});
}

TEST_CASE("Enter chooses the highlighted item") {
    Fixture f;
    f.focusField();
    f.type("en");
    REQUIRE(f.cb.isOpen());
    f.key(Key::Down);
    REQUIRE(f.cb.highlighted() == 1u);
    f.key(Key::Enter);
    CHECK(f.cb.text() == "Enemy");
    CHECK(f.log == std::vector<std::string>{"chosen:1", "commit:Enemy"});
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.hasFocus());
    CHECK(f.cb.currentIndex() == 1u);
    // Blur commits nothing more: Enemy is the last commit.
    f.key(Key::Tab);
    CHECK_FALSE(f.cb.hasFocus());
    CHECK(f.log.size() == 2);
}

TEST_CASE("Enter with no highlight commits the typed text and closes the list") {
    Fixture f;
    std::vector<std::string> submits;
    f.cb.onSubmit([&](const std::string& s) { submits.push_back(s); });
    f.focusField();
    f.type("a");
    REQUIRE(f.cb.isOpen());
    f.key(Key::Enter);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.log == std::vector<std::string>{"commit:a"});
    CHECK(submits == std::vector<std::string>{"a"});
    f.key(Key::Enter);  // unchanged: no second commit
    CHECK(f.log.size() == 1);
}

TEST_CASE("a click on a row chooses it and focus stays in the field") {
    Fixture f;
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    f.ptr(PointerAction::Down, f.rowPoint(2));
    CHECK(f.cb.hasFocus());
    f.ptr(PointerAction::Up, f.rowPoint(2));
    CHECK(f.cb.hasFocus());
    CHECK(f.cb.text() == "Player");
    CHECK(f.log == std::vector<std::string>{"chosen:2", "commit:Player"});
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.blurs == 0);
    // A touch tap chooses too.
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    f.ptr(PointerAction::Down, f.rowPoint(4), PointerType::Touch, 3);
    f.ptr(PointerAction::Up, f.rowPoint(4), PointerType::Touch, 3);
    CHECK(f.cb.text() == "Water");
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.cb.hasFocus());
    CHECK(f.blurs == 0);
}

TEST_CASE("a press in the field with the list open keeps the list open") {
    Fixture f;
    f.focusField();
    f.type("e");
    REQUIRE(f.cb.isOpen());
    f.click({f.cb.bounds().x + 12, f.cb.bounds().center().y});
    CHECK(f.cb.isOpen());
    CHECK(f.cb.caret() == 0);  // the press reached the field
}

TEST_CASE("Escape closes the list first and then bubbles") {
    Fixture f;
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.col.keys.empty());
    CHECK(f.cb.hasFocus());
    f.key(Key::Escape);
    CHECK(f.col.keys == std::vector<Key>{Key::Escape});
}

TEST_CASE("typed text commits on blur once and only when it changed") {
    Fixture f;
    f.focusField();
    f.type("Foo");
    f.key(Key::Tab);
    CHECK_FALSE(f.cb.hasFocus());
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.log == std::vector<std::string>{"commit:Foo"});
    f.focusField();
    f.key(Key::Tab);
    CHECK(f.log.size() == 1);
    // Back to the committed text: nothing to commit.
    f.focusField();
    f.key(Key::End);  // focus after Tab is visible and selects all
    f.type("x");
    f.key(Key::Backspace);
    f.other.focus();
    f.ctx.update(0);
    CHECK(f.log.size() == 1);
}

TEST_CASE("with custom text refused a non-item commit reverts") {
    Fixture f;
    f.cb.setCustomTextAllowed(false);
    CHECK_FALSE(f.cb.customTextAllowed());
    f.focusField();
    f.type("ui");
    f.key(Key::Down);
    f.key(Key::Enter);
    REQUIRE(f.cb.text() == "UI");
    f.log.clear();
    f.cb.selectAll();
    f.type("Foo");
    REQUIRE(f.cb.text() == "Foo");
    f.key(Key::Tab);
    CHECK(f.cb.text() == "UI");
    CHECK(f.log.empty());
    // An item typed exactly commits.
    f.focusField();
    f.cb.selectAll();
    f.type("Water");
    f.key(Key::Escape);  // closes the list
    f.key(Key::Enter);
    CHECK(f.log == std::vector<std::string>{"commit:Water"});
    // Case matters.
    f.cb.selectAll();
    f.type("water");
    f.key(Key::Escape);
    f.key(Key::Enter);
    CHECK(f.cb.text() == "Water");
    CHECK(f.log.size() == 1);
}

TEST_CASE("Alt+Down and a click on the arrow open the unfiltered list") {
    Fixture f;
    f.focusField();
    f.type("pl");
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{2});
    f.key(Key::Escape);
    REQUIRE_FALSE(f.cb.isOpen());
    f.key(Key::Down, {.alt = true});
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(f.cb.highlighted() == 0u);
    CHECK(f.cb.text() == "pl");
    f.key(Key::Escape);
    f.key(Key::F4);
    CHECK(f.cb.isOpen());
    CHECK(f.cb.shownItems().size() == 5);
    f.key(Key::Escape);
    REQUIRE_FALSE(f.cb.isOpen());
    f.click(f.arrowPoint());
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(f.cb.hasFocus());
    CHECK(f.cb.text() == "pl");
    f.click(f.arrowPoint());  // again: closes
    CHECK_FALSE(f.cb.isOpen());
    // A click on the arrow of an unfocused field focuses it and opens.
    f.other.focus();
    f.ctx.update(0);
    f.click(f.arrowPoint());
    CHECK(f.cb.isOpen());
    CHECK(f.cb.hasFocus());
    // open() and close().
    f.cb.close();
    CHECK_FALSE(f.cb.isOpen());
    f.cb.open();
    CHECK(f.cb.isOpen());
    CHECK(f.cb.shownItems().size() == 5);
}

TEST_CASE("the list scrolls past ten rows and keeps the highlight visible") {
    std::vector<std::string> many;
    for (int i = 0; i < 30; ++i) many.push_back("item " + std::to_string(i));
    Fixture f(many, {300, 700});
    f.focusField();
    for (int i = 0; i < 15; ++i) f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.highlighted() == 14u);
    wb::ListView* l = listOf(f.win);
    REQUIRE(l);
    const float rh = l->rowHeight();
    CHECK(l->bounds().h == doctest::Approx(10 * rh));
    const wb::Rect row = l->itemRect(14);
    const wb::Rect view = l->bounds();
    CHECK(row.y >= view.y - 0.01f);
    CHECK(row.y + row.h <= view.y + view.h + 0.01f);
    CHECK(l->scrollOffset().y > 0);
    // The popup matches the field's width.
    CHECK(popups(f.win).at(0)->bounds().w == doctest::Approx(f.cb.bounds().w));
}

TEST_CASE("currentIndex follows the text") {
    Fixture f;
    f.cb.setText("Player");
    CHECK(f.cb.currentIndex() == 2u);
    f.cb.setText("player");
    CHECK(f.cb.currentIndex() == std::nullopt);
    f.cb.setCurrentIndex(3);
    CHECK(f.cb.text() == "UI");
    CHECK(f.cb.currentIndex() == 3u);
    f.cb.setCurrentIndex(std::nullopt);
    CHECK(f.cb.text().empty());
    f.cb.setCurrentIndex(99);
    CHECK(f.cb.text().empty());
    CHECK(f.cb.currentIndex() == std::nullopt);
    f.cb.setCurrentIndex(2);
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    CHECK(f.cb.highlighted() == 2u);
    CHECK(f.log.empty());
}

TEST_CASE("text set from code is the commit baseline") {
    Fixture f;
    f.focusField();
    f.cb.setText("UI");
    f.key(Key::Tab);
    CHECK(f.log.empty());
    f.focusField();
    f.cb.setCurrentIndex(1);
    f.key(Key::Tab);
    CHECK(f.log.empty());
    // A typed change after it commits.
    f.focusField();
    f.key(Key::End);  // focus after Tab is visible and selects all
    f.type("!");
    f.key(Key::Tab);
    CHECK(f.log == std::vector<std::string>{"commit:Enemy!"});
}

TEST_CASE("setItems refilters an open list") {
    Fixture f;
    f.focusField();
    f.type("e");
    REQUIRE(f.cb.isOpen());
    f.cb.setItems({"one", "two", "three"});
    CHECK(f.cb.items().size() == 3);
    CHECK(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 2});
    f.cb.setItems({"x"});
    CHECK_FALSE(f.cb.isOpen());
}

TEST_CASE("removing the ComboBox from itemChosen with its list open is safe") {
    Fixture f;
    f.cb.onItemChosen([&](std::size_t) { f.cb.remove(); });
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    SUBCASE("keyboard") {
        f.key(Key::Down);
        f.key(Key::Enter);
    }
    SUBCASE("click") { f.click(f.rowPoint(2)); }
    CHECK(f.col.children().size() == 1);  // only the Button is left
    CHECK_FALSE(anyPopupOpen(f.win));
    CHECK(popups(f.win).empty());
    f.ctx.update(1);
    f.key(Key::Escape);
    f.ctx.update(1);
}

TEST_CASE("destroying an open ComboBox removes its list") {
    Fixture f;
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    f.cb.remove();
    CHECK(popups(f.win).empty());
    f.key(Key::Escape);
    f.ctx.update(1);
}

TEST_CASE("the list moves with the ComboBox to another window") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {300, 300}});
    auto& w2 = ctx.createWindow({.size = {300, 300}});
    auto& col1 = w1.root().add<wb::Column>();
    auto& col2 = w2.root().add<wb::Column>();
    auto& cb = col1.add<ComboBox>(kItems);
    ctx.update(0);
    cb.open();
    ctx.update(0);
    REQUIRE(cb.isOpen());
    REQUIRE(popups(w1).size() == 1);
    wb::Popup* const list = popups(w1)[0];
    CHECK(cb.moveTo(col2));
    CHECK_FALSE(cb.isOpen());
    CHECK(popups(w1).empty());
    ctx.update(0);
    cb.open();
    ctx.update(0);
    auto ps = popups(w2);
    REQUIRE(ps.size() == 1);
    CHECK(ps[0] == list);  // the same list, moved
    CHECK(ps[0]->isOpen());
    CHECK(ps[0]->anchor() == &cb);
    CHECK(cb.isOpen());
}

TEST_CASE("keys that belong to an IME composition are left to it") {
    Fixture f;
    f.focusField();
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka"});
    f.ctx.update(0);
    f.key(Key::Down);
    CHECK_FALSE(f.cb.isOpen());
    f.key(Key::F4);
    CHECK_FALSE(f.cb.isOpen());
    f.key(Key::Down, {.alt = true});
    CHECK_FALSE(f.cb.isOpen());
    // The commit is typing: it filters.
    f.type("e");
    CHECK(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 4});
}

TEST_CASE("the cursor is an arrow over the arrow part and an I-beam over the text") {
    Fixture f;
    f.ptr(PointerAction::Move, {f.cb.bounds().x + 12, f.cb.bounds().center().y});
    CHECK(f.platform.cursor == wb::PlatformBackend::Cursor::IBeam);
    f.ptr(PointerAction::Move, f.arrowPoint());
    CHECK(f.platform.cursor == wb::PlatformBackend::Cursor::Arrow);
    CHECK(f.cb.cursor() == wb::PlatformBackend::Cursor::Arrow);
    f.ptr(PointerAction::Move, {f.cb.bounds().x + 12, f.cb.bounds().center().y});
    CHECK(f.platform.cursor == wb::PlatformBackend::Cursor::IBeam);
    f.ptr(PointerAction::Move, f.arrowPoint());
    f.ptr(PointerAction::Move, {f.cb.bounds().center().x, f.other.bounds().center().y});  // Leave
    CHECK(f.cb.cursor() == wb::PlatformBackend::Cursor::IBeam);
}

TEST_CASE("Shift+Up and Shift+Down are left to the field and bubble") {
    // TextField consumes neither (it has no line to move to), so they reach the parent; the list
    // neither opens nor moves.
    Fixture f;
    f.focusField();
    f.cb.setText("Enemy");
    bool open = false;
    SUBCASE("list closed") {}
    SUBCASE("list open") {
        f.cb.open();
        REQUIRE(f.cb.isOpen());
        open = true;
    }
    const auto before = f.cb.highlighted();
    f.key(Key::Up, {.shift = true});
    f.key(Key::Down, {.shift = true});
    CHECK(f.cb.isOpen() == open);
    CHECK(f.cb.highlighted() == before);
    CHECK(f.col.keys == std::vector<Key>{Key::Up, Key::Down});
    CHECK(f.cb.text() == "Enemy");
}

TEST_CASE("committed reports the chosen text even when an itemChosen handler changes it") {
    Fixture f;
    f.cb.onItemChosen([&](std::size_t) { f.cb.setText("changed"); });
    f.focusField();
    f.key(Key::Down);
    f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(f.log == std::vector<std::string>{"chosen:1", "commit:Enemy"});
    CHECK(f.cb.text() == "changed");
}

TEST_CASE("destroying the window with the list open is safe") {
    auto ctx = std::make_unique<wb::Context>();
    auto& w = ctx->createWindow({.size = {300, 300}});
    auto& cb = w.root().add<wb::Column>().add<ComboBox>(kItems);
    int commits = 0;
    cb.onCommit([&](const std::string&) { ++commits; });
    ctx->update(0);
    cb.focus();
    cb.open();
    ctx->update(0);
    REQUIRE(cb.isOpen());
    bool listGone = false;
    popups(w).at(0)->destroyed.connect([&] { listGone = true; });
    SUBCASE("destroyWindow") {
        ctx->destroyWindow(w);
        CHECK(listGone);
        ctx->update(1);
    }
    SUBCASE("~Context") {
        ctx.reset();
        CHECK(listGone);
    }
    CHECK(commits == 0);
}

TEST_CASE("a committed handler may remove the ComboBox") {
    Fixture f;
    f.cb.onCommit([&](const std::string&) { f.cb.remove(); });
    f.focusField();
    f.type("e");
    REQUIRE(f.cb.isOpen());
    SUBCASE("Enter") { f.key(Key::Enter); }
    SUBCASE("Enter sent by a direct call") { f.cb.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); }
    SUBCASE("blur") { f.key(Key::Tab); }
    SUBCASE("choice") {
        f.key(Key::Down);
        f.key(Key::Enter);
    }
    CHECK(f.col.children().size() == 1);
    CHECK(popups(f.win).empty());
    f.ctx.update(1);
    f.key(Key::Escape);
}

TEST_CASE("a changed handler may remove the ComboBox during typing that a host sends itself") {
    Fixture f;
    f.focusField();
    bool gone = false;
    f.cb.destroyed.connect([&gone] { gone = true; });
    f.cb.changed.connect([&f](const std::string&) { f.cb.remove(); });
    SUBCASE("a text") { f.cb.handleEvent(wb::TextInputEvent{"e"}); }
    SUBCASE("a key") {
        f.cb.setText("ab");
        f.cb.selectAll();
        f.cb.handleEvent(wb::KeyEvent{Key::Backspace, true, false, {}});
    }
    CHECK(gone);
    CHECK(popups(f.win).empty());
}

TEST_CASE("an itemChosen handler may replace the items and re-open the list") {
    Fixture f;
    f.cb.onItemChosen([&](std::size_t) {
        f.cb.setItems({"x", "y"});
        f.cb.open();
    });
    f.focusField();
    f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(f.cb.text() == "Default");
    CHECK(f.cb.isOpen());
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1});
    CHECK(f.log == std::vector<std::string>{"chosen:0", "commit:Default"});
    f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(f.cb.text() == "y");
}

TEST_CASE("a double click on a ComboBox's text follows the click count") {
    Fixture f;
    f.cb.setText("hello");
    f.ctx.update(0);
    const auto press = [&](int clicks) {
        const wb::Vec2 p{f.cb.bounds().x + f.cb.style().padding.left + 10, f.cb.bounds().center().y};
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, clicks});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
        f.ctx.update(0);
    };
    press(1);
    press(1);
    CHECK(f.cb.hasFocus());
    CHECK(f.cb.selectedText().empty());
    press(2);
    CHECK(f.cb.selectedText() == "hello");
}

TEST_CASE("a ComboBox commits once") {
    Fixture f;
    // Through the base class: there is one signal.
    static_cast<wb::TextField&>(f.cb).onCommit([&](const std::string& s) { f.log.push_back("base:" + s); });
    f.cb.onSubmit([&](const std::string& s) { f.log.push_back("submit:" + s); });
    f.focusField();
    SUBCASE("Enter, then blur") {
        f.type("Foo");
        f.key(Key::Enter);
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"commit:Foo", "base:Foo", "submit:Foo"});
    }
    SUBCASE("blur") {
        f.type("Foo");
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"commit:Foo", "base:Foo"});
    }
    SUBCASE("a chosen item, then Enter and blur") {
        f.type("wat");
        f.key(Key::Down);
        f.key(Key::Enter);
        f.key(Key::Enter);
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"chosen:4", "commit:Water", "base:Water", "submit:Water"});
    }
    SUBCASE("refused custom text") {
        f.cb.setCustomTextAllowed(false);
        f.type("Foo");
        f.key(Key::Enter);
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"submit:"});
        CHECK(f.cb.text().empty());
    }
    CHECK_FALSE(f.cb.isOpen());
}

TEST_CASE("text set on a ComboBox through a TextField is the commit baseline too") {
    Fixture f;
    f.focusField();
    f.type("x");
    static_cast<wb::TextField&>(f.cb).setText("UI");
    f.key(Key::Tab);
    CHECK(f.log.empty());
}

TEST_CASE("a ComboBox removed by its committed handler emits no submitted") {
    Fixture f;
    int submits = 0;
    f.cb.onSubmit([&](const std::string&) { ++submits; }).onCommit([&](const std::string&) { f.cb.remove(); });
    f.focusField();
    f.type("x");
    SUBCASE("through the window") { f.key(Key::Enter); }
    SUBCASE("through a direct call") { f.cb.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); }
    CHECK(f.log == std::vector<std::string>{"commit:x"});
    CHECK(submits == 0);
    CHECK(f.col.children().size() == 1);
}

TEST_CASE("text a handler of Enter sets does not open a ComboBox's list") {
    Fixture f;
    SUBCASE("committed") {
        f.cb.onCommit([&](const std::string&) { f.cb.setText(""); });
    }
    SUBCASE("submitted") {
        f.cb.onSubmit([&](const std::string&) { f.cb.setText(""); });
    }
    f.focusField();
    f.type("x");
    f.key(Key::Enter);
    CHECK(f.cb.text().empty());
    CHECK_FALSE(f.cb.isOpen());
}

TEST_CASE("setText inside changed is part of a ComboBox's edit") {
    Fixture f;
    SUBCASE("setText") {
        f.cb.onChange([&](const std::string& s) { f.cb.setText(s + "!"); });
        f.focusField();
        f.type("x");
        f.key(Key::Enter);
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"commit:x!"});
    }
    SUBCASE("setCurrentIndex") {
        f.cb.onChange([&](const std::string&) { f.cb.setCurrentIndex(3); });
        f.focusField();
        f.type("u");
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"commit:UI"});
    }
    SUBCASE("refused custom text goes back to the last commit") {
        f.cb.setText("Water");
        f.cb.setCustomTextAllowed(false);
        f.cb.onChange([&](const std::string& s) { f.cb.setText(s + "!"); });
        f.focusField();
        f.type("x");
        f.key(Key::Tab);
        CHECK(f.cb.text() == "Water");
        CHECK(f.log.empty());
    }
    SUBCASE("an item chosen by the handler is committed once") {
        bool once = false;
        f.cb.onChange([&](const std::string&) {
            if (std::exchange(once, true)) return;
            f.cb.open();
            f.cb.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});
        });
        f.focusField();
        f.type("x");
        f.key(Key::Tab);
        CHECK(f.log == std::vector<std::string>{"chosen:0", "commit:Default"});
    }
}

TEST_CASE("setText inside a ComboBox's rejected keeps an edit that is not committed") {
    Fixture f;
    f.cb.setMaxLength(2);
    f.cb.rejected.connect([&] { f.cb.setText("UI"); });
    f.focusField();
    std::vector<std::string> want;
    SUBCASE("refused after typing") {
        f.type("a");
        f.type("b");
        f.type("c");
        want = {"commit:UI"};
    }
    SUBCASE("refused on an untouched field") {
        f.cb.setText("ab");
        f.type("c");
    }
    REQUIRE(f.cb.text() == "UI");
    f.key(Key::Tab);
    CHECK(f.log == want);
}

// ---- Disabled entries ----

TEST_CASE("setItemEnabled and itemEnabled on a ComboBox") {
    Fixture f;
    CHECK(f.cb.itemEnabled(4));
    CHECK_FALSE(f.cb.itemEnabled(5));
    f.cb.setItemEnabled(5, false).setItemEnabled(1, false);
    CHECK_FALSE(f.cb.itemEnabled(1));
    CHECK(f.cb.itemEnabled(0));
    f.cb.setCurrentIndex(1);  // app code may
    CHECK(f.cb.text() == "Enemy");
    CHECK(f.cb.currentIndex() == std::size_t{1});
    f.cb.setItems(kItems);
    CHECK(f.cb.itemEnabled(1));
    CHECK(f.log.empty());
}

TEST_CASE("a ComboBox's filter shows a disabled match, which Up and Down pass over and a click does not choose") {
    Fixture f;
    f.cb.setItemEnabled(1, false).setItemEnabled(2, false);  // Enemy, Player
    f.focusField();
    f.type("e");
    CHECK(f.cb.shownItems() == std::vector<std::size_t>{0, 1, 2, 4});
    wb::ListView* l = listOf(f.win);
    REQUIRE(l);
    REQUIRE(l->itemAt(1));
    CHECK(l->itemAt(1)->state().has(wb::WidgetState::Disabled));
    CHECK(l->itemAt(2)->state().has(wb::WidgetState::Disabled));
    CHECK_FALSE(l->itemAt(3)->state().has(wb::WidgetState::Disabled));
    f.click(f.rowPoint(1));
    CHECK(f.cb.isOpen());
    CHECK(f.cb.hasFocus());
    CHECK_FALSE(f.cb.highlighted());
    f.ptr(PointerAction::Down, f.rowPoint(1), PointerType::Touch, 7);
    f.ptr(PointerAction::Up, f.rowPoint(1), PointerType::Touch, 7);
    CHECK(f.cb.isOpen());
    CHECK(f.log.empty());
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == std::size_t{0});
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == std::size_t{4});
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == std::size_t{4});
    f.key(Key::Up);
    CHECK(f.cb.highlighted() == std::size_t{0});
    f.key(Key::Enter);
    CHECK(f.log == std::vector<std::string>{"chosen:0", "commit:Default"});
}

TEST_CASE("Up without a highlight takes a ComboBox's last enabled row") {
    Fixture f;
    f.cb.setItemEnabled(4, false);
    f.focusField();
    f.type("e");
    f.key(Key::Up);
    CHECK(f.cb.highlighted() == std::size_t{2});
}

TEST_CASE("a ComboBox opens with the nearest enabled row highlighted") {
    struct Case { int text; std::vector<std::size_t> off; std::size_t want; };
    for (const Case& c : {Case{1, {}, 1}, Case{1, {1}, 2}, Case{4, {4}, 3}, Case{-1, {0}, 1}}) {
        Fixture f;
        if (c.text >= 0) f.cb.setCurrentIndex(static_cast<std::size_t>(c.text));
        for (const std::size_t i : c.off) f.cb.setItemEnabled(i, false);
        f.focusField();
        f.key(Key::Down);
        CHECK(f.cb.highlighted() == c.want);
    }
}

TEST_CASE("typing a disabled entry's text is a custom text") {
    for (const bool custom : {true, false}) {
        CAPTURE(custom);
        Fixture f;
        f.cb.setText("UI");
        f.cb.setCustomTextAllowed(custom).setItemEnabled(1, false);
        f.focusField();
        f.cb.selectAll();
        f.type("Enemy");
        f.key(Key::Enter);
        CHECK(f.cb.text() == (custom ? "Enemy" : "UI"));
        CHECK(f.log == (custom ? std::vector<std::string>{"commit:Enemy"} : std::vector<std::string>{}));
    }
    // An enabled entry with the same text is known.
    Fixture f({"One", "One", "Two"});
    f.cb.setCustomTextAllowed(false).setItemEnabled(0, false);
    f.focusField();
    f.type("One");
    f.key(Key::Enter);
    CHECK(f.log == std::vector<std::string>{"commit:One"});
}

TEST_CASE("all entries disabled in a ComboBox") {
    Fixture f({"One", "Two"});
    f.cb.setItemEnabled(0, false).setItemEnabled(1, false);
    f.focusField();
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    CHECK_FALSE(f.cb.highlighted());
    f.key(Key::Down);
    f.key(Key::Up);
    CHECK_FALSE(f.cb.highlighted());
    f.key(Key::Enter);  // nothing highlighted: commits the text, which has not changed
    CHECK_FALSE(f.cb.isOpen());
    CHECK(f.log.empty());
    f.key(Key::Down);
    REQUIRE(f.cb.isOpen());
    f.key(Key::Escape);
    CHECK_FALSE(f.cb.isOpen());
}

TEST_CASE("an open ComboBox list follows setItemEnabled") {
    Fixture f;
    f.focusField();
    f.key(Key::Down);
    f.key(Key::Down);
    REQUIRE(f.cb.highlighted() == std::size_t{1});
    f.cb.setItemEnabled(1, false);
    CHECK(f.cb.highlighted() == std::size_t{2});  // as a Dropdown's focus
    wb::ListView* l = listOf(f.win);
    REQUIRE(l->itemAt(1));
    CHECK(l->itemAt(1)->state().has(wb::WidgetState::Disabled));
    for (const std::size_t i : {std::size_t{3}, std::size_t{4}, std::size_t{2}}) f.cb.setItemEnabled(i, false);
    CHECK(f.cb.highlighted() == std::size_t{0});
    f.cb.setItemEnabled(0, false);
    CHECK_FALSE(f.cb.highlighted());
    CHECK(f.cb.isOpen());
    f.cb.setItemEnabled(1, true);
    CHECK_FALSE(l->itemAt(1)->state().has(wb::WidgetState::Disabled));
    f.key(Key::Down);
    CHECK(f.cb.highlighted() == std::size_t{1});
    // New items are enabled, in the open list too.
    f.cb.setItems({"a", "b"});
    f.ctx.update(0);
    CHECK_FALSE(l->itemAt(0)->state().has(wb::WidgetState::Disabled));
}

TEST_CASE("a row disabled while it is pressed is not chosen") {
    Fixture f;
    f.focusField();
    f.key(Key::Down);
    f.ptr(PointerAction::Down, f.rowPoint(2));
    f.cb.setItemEnabled(2, false);
    f.ptr(PointerAction::Up, f.rowPoint(2));
    CHECK(f.log.empty());
    CHECK(f.cb.isOpen());
}

TEST_CASE("disabled rows of a ComboBox keep their place while it scrolls, and the wheel works over one") {
    std::vector<std::string> many;
    for (int i = 0; i < 60; ++i) many.push_back("item " + std::to_string(i));
    Fixture f(many);
    for (std::size_t i = 0; i < 60; i += 2) f.cb.setItemEnabled(i, false);
    f.focusField();
    f.key(Key::Down);
    wb::ListView* l = listOf(f.win);
    for (int step = 0; step < 12; ++step) {
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{l->bounds().center(), {0, -1}});
        f.ctx.update(0);
        f.ctx.update(0);
        for (std::size_t i = 0; i < 60; ++i)
            if (const wb::ViewItem* it = l->itemAt(i)) CHECK(it->state().has(wb::WidgetState::Disabled) == (i % 2 == 0));
    }
    CHECK(l->scrollOffset().y > 100);
}

TEST_CASE("the tooltip of a disabled ComboBox row still shows") {
    Fixture f({"a very long entry that cannot fit in the list of this field at all, whatever", "b"});
    f.cb.layout().maxSize.w = 120;
    f.cb.setItemEnabled(0, false);
    f.focusField();
    f.key(Key::Down);
    f.ctx.update(0);
    f.ptr(PointerAction::Move, f.rowPoint(0));
    f.ctx.update(1);
    f.ctx.update(0);
    bool shown = false;
    for (wb::Popup* p : popups(f.win)) shown = shown || (p->typeName() == "Tooltip" && p->isOpen());
    CHECK(shown);
}

TEST_CASE("Down and Up at a ComboBox's ends show the highlighted row again") {
    std::vector<std::string> many;
    for (int i = 0; i < 30; ++i) many.push_back("item " + std::to_string(i));
    for (const bool last : {true, false}) {
        CAPTURE(last);
        Fixture f(many);
        const std::size_t row = last ? 29 : 0;
        f.cb.setCurrentIndex(row);
        f.focusField();
        f.key(Key::Down);
        f.ctx.update(0);
        wb::ListView* l = listOf(f.win);
        REQUIRE(l);
        const auto inView = [&] {
            const wb::Rect r = l->itemRect(row), b = l->bounds();
            return r.y >= b.y - 0.01f && r.y + r.h <= b.y + b.h + 0.01f;
        };
        REQUIRE(f.cb.highlighted() == row);
        REQUIRE(inView());
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{l->bounds().center(), {0, last ? 5.f : -5.f}});
        f.ctx.update(0);
        REQUIRE_FALSE(inView());
        f.key(last ? Key::Down : Key::Up);
        f.ctx.update(0);
        CHECK(f.cb.highlighted() == row);
        CHECK(inView());
    }
}
