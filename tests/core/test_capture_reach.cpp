// An input capture with an owner ends once the owner can't be reached (Context::captureNextInput):
// BindingButton and KeyBindingButton hidden, disabled, under a modal, on another screen or tab.
#include <doctest/doctest.h>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/input_binding.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/screen_stack.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GamepadButton;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using Said = std::vector<std::string>;

enum class Input { Key, Mouse, Wheel, Pad };
constexpr Input kInputs[] = {Input::Key, Input::Mouse, Input::Wheel, Input::Pad};
const char* name(Input i) {
    switch (i) {
    case Input::Key: return "key";
    case Input::Mouse: return "mouse";
    case Input::Wheel: return "wheel";
    case Input::Pad: return "pad";
    }
    return "?";
}

// A capturing button of type B on a page of a tab view on a screen of a stack, beside a second button
// "Other" on the page. It takes every kind of input.
template <class B>
struct Rig {
    wb::test::FakePlatform platform;
    wb::test::RecordingAccessBridge bridge;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::Window& second = ctx.createWindow({.size{300, 200}});
    wb::ScreenStack& stack = win.root().template add<wb::ScreenStack>();
    wb::Column& screen = stack.push<wb::Column>();
    wb::TabView& tabs = screen.template add<wb::TabView>();
    wb::Column& page = tabs.template addPage<wb::Column>(wb::TabInfo{.text = "Keys"});
    wb::Column& other = tabs.template addPage<wb::Column>(wb::TabInfo{.text = "Video"});
    wb::Column& row = page.template add<wb::Column>();
    B& b = row.template add<B>(std::nullopt);
    wb::Button& beside = page.template add<wb::Button>("Other");
    wb::Dialog& dialog = win.overlay().template add<wb::Dialog>("Controller lost");
    wb::TestDriver ui{win};
    int besideClicks = 0;
    int accepted = 0;
    int cancels = 0;
    int taken = 0;
    std::function<void()> onEnd;  // in `captured`, after the counts

    Rig() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
        b.setCaptureOptions({.sticks = true, .keys = true, .mouse = true, .wheel = true, .modifierKeys = true});
        b.captured.connect([this](const auto& r) {
            bool none = false;
            if constexpr (std::is_same_v<B, wb::KeyBindingButton>) none = !r.has_value();
            else none = r.cancelled();
            ++(none ? cancels : taken);
            if (onEnd) onEnd();
        });
        beside.onClick([this] { ++besideClicks; });
        dialog.addButton("OK", 1, true);
        dialog.finished.connect([this](int) { ++accepted; });
        ui.wait(1);
    }
    ~Rig() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    void start() {
        b.focus();
        ui.key(Key::Enter);
        REQUIRE(b.capturing());
        bridge.clear();
    }
    // Queues a press of it, without an update.
    void queue(Input i, wb::Vec2 at = {5, 390}) {
        switch (i) {
        case Input::Key: ctx.queueEvent(win.id(), wb::KeyEvent{Key::S, true, false, {}, Key::S}); break;
        case Input::Mouse:
            ctx.queueEvent(win.id(),
                           wb::PointerEvent{.action = PointerAction::Down, .type = PointerType::Mouse, .pos = at});
            break;
        case Input::Wheel: ctx.queueEvent(win.id(), wb::ScrollEvent{at, {0, 1}}); break;
        case Input::Pad: ctx.queueEvent(win.id(), wb::GamepadEvent{GamepadButton::X, true, 1}); break;
        }
    }
    Said said() const {
        Said out;
        for (const auto& e : bridge.events)
            if (e.kind == wb::AccessEvent::Kind::Announcement) out.push_back(e.text);
        return out;
    }
};

template <class B>
struct Way {
    const char* what;
    std::function<void(Rig<B>&)> go;
};

// Everything that puts the button out of reach.
template <class B>
std::vector<Way<B>> waysOut() {
    using R = Rig<B>;
    return {
        {"hidden", [](R& r) { r.b.setVisible(false); }},
        {"its parent hidden", [](R& r) { r.page.setVisible(false); }},
        {"disabled", [](R& r) { r.b.setEnabled(false); }},
        {"its parent disabled", [](R& r) { r.row.setEnabled(false); }},
        {"a modal over it", [](R& r) { r.dialog.open(); }},
        {"a pushed screen", [](R& r) { r.stack.template push<wb::Column>(); }},
        {"another tab", [](R& r) { r.tabs.setCurrent(1); }},
        {"moved to a hidden page", [](R& r) { r.b.moveTo(r.other); }},
        {"moved to another window under a modal",
         [](R& r) {
             auto& d = r.second.overlay().template add<wb::Dialog>("There");
             d.open();
             r.b.moveTo(r.second.root());
         }},
    };
}

template <class B>
void endsOutOfReach() {
    for (const auto& way : waysOut<B>()) {
        CAPTURE(way.what);
        {  // by the update alone
            Rig<B> r;
            r.start();
            way.go(r);
            r.ctx.update(0);
            CHECK_FALSE(r.b.capturing());
            CHECK_FALSE(r.ctx.capturingInput());
            CHECK(r.cancels == 1);
            r.ui.wait(1);
            CHECK(r.cancels == 1);
            CHECK(r.taken == 0);
            CHECK(r.said() == Said{});
            CHECK(r.b.prompt().visible());
        }
        for (const Input in : kInputs) {  // the event that comes next is not taken
            CAPTURE(name(in));
            Rig<B> r;
            r.start();
            way.go(r);
            r.queue(in);
            r.ctx.update(0);
            CHECK_FALSE(r.ctx.capturingInput());
            CHECK(r.cancels == 1);
            CHECK(r.taken == 0);
        }
    }
}

template <class B>
void reachesWhatIsThere() {
    // A, Enter and a click each press the one button of the dialog, the new screen or the other tab.
    for (int place = 0; place < 3; ++place) {
        for (int how = 0; how < 3; ++how) {
            CAPTURE(place);
            CAPTURE(how);
            Rig<B> r;
            int clicks = 0;
            r.start();
            wb::Button* ok = nullptr;
            if (place == 0) {
                r.dialog.open();
            } else if (place == 1) {
                ok = &r.stack.template push<wb::Column>().template add<wb::Button>("OK");
            } else {
                ok = &r.other.template add<wb::Button>("OK");
                r.tabs.setCurrent(1);
            }
            if (ok) ok->onClick([&] { ++clicks; });
            if (how == 2) r.ui.wait(1);  // it is laid out where the click goes
            if (ok) ok->focus();
            if (how == 0) r.ui.pad(GamepadButton::A);
            if (how == 1) r.ui.key(Key::Enter);
            if (how == 2) r.ui.click(ok ? static_cast<wb::Widget&>(*ok) : r.ui.find("OK", wb::AccessRole::Button));
            CHECK((place == 0 ? r.accepted : clicks) == 1);
            CHECK(r.cancels == 1);
            CHECK(r.taken == 0);
        }
    }
}

template <class B>
void goesOnWithinReach() {
    using R = Rig<B>;
    const std::vector<Way<B>> ways = {
        {"nothing", [](R&) {}},
        {"moved to another window", [](R& r) { r.b.moveTo(r.second.root()); }},
        {"see-through", [](R& r) { r.b.setOpacity(0); }},
        {"a modal in another window",
         [](R& r) { r.second.overlay().template add<wb::Dialog>("There").open(); }},
        {"a modal that came and went between two updates",
         [](R& r) {
             r.dialog.open();
             r.dialog.close(0);
             r.accepted = 0;
         }},
        {"hidden and shown between two updates",
         [](R& r) {
             r.b.setVisible(false, wb::Transition::Immediate);
             r.b.setVisible(true, wb::Transition::Immediate);
         }},
        {"without the focus", [](R& r) { r.beside.focus(); }},
    };
    for (const auto& way : ways) {
        CAPTURE(way.what);
        R r;
        r.start();
        way.go(r);
        r.ctx.update(0);
        CHECK(r.b.capturing());
        r.queue(Input::Key);
        r.ctx.update(0);
        CHECK(r.taken == 1);
        CHECK(r.cancels == 0);
    }
}

template <class B>
void handlerMay() {
    {  // start again, for the same button: that one ends at the next look, and never in a loop
        Rig<B> r;
        int again = 0;
        r.start();
        r.onEnd = [&] {
            if (++again < 3) r.ctx.captureNextInput(r.b, {.keys = true}, [&](const wb::CapturedInput& c) {
                CHECK(c.cancelled());
                r.onEnd();
            });
        };
        r.dialog.open();
        r.ui.wait(1);
        r.ui.wait(1);
        CHECK(again == 3);
        CHECK_FALSE(r.ctx.capturingInput());
    }
    {  // start one of another button's, which goes on and gets the event
        Rig<B> r;
        B& next = r.page.template add<B>(std::nullopt);
        next.setCaptureOptions(r.b.captureOptions());
        int got = 0;
        next.captured.connect([&](const auto&) { ++got; });
        r.ctx.update(0);
        r.start();
        r.onEnd = [&] { CHECK(r.ctx.requestAccessibilityAction({next.serial(), 0}, wb::AccessAction::Activate)); };
        r.b.setVisible(false);
        r.ctx.update(0);
        r.ctx.update(0);
        CHECK(next.capturing());
        r.queue(Input::Key);
        r.ctx.update(0);
        CHECK(got == 1);
    }
    {  // close the dialog: the event that showed it goes to what is there then
        Rig<B> r;
        r.start();
        r.dialog.open();
        r.onEnd = [&] { r.dialog.close(0); };
        r.queue(Input::Key);
        r.ctx.update(0);
        CHECK(r.cancels == 1);
        CHECK(r.taken == 0);
        CHECK_FALSE(r.dialog.isOpen());
        r.onEnd = nullptr;
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::S, false});
        r.ctx.update(0);
        r.start();  // the button is there again
        r.ui.key(Key::S);
        CHECK(r.taken == 1);
    }
    {  // remove the button, its page, its window
        Rig<B> r;
        r.start();
        r.b.setVisible(false);
        r.onEnd = [&] { r.b.remove(); };
        r.queue(Input::Mouse);
        r.ctx.update(0);
        CHECK(r.cancels == 1);
        CHECK(r.row.children().empty());
        CHECK(r.said() == Said{});
    }
    {
        Rig<B> r;
        r.start();
        r.b.moveTo(r.second.root());
        r.b.setEnabled(false);
        r.onEnd = [&] { r.ctx.destroyWindow(r.second); };
        r.queue(Input::Key);
        r.ctx.update(0);
        CHECK(r.cancels == 1);
        CHECK(r.ctx.windows().size() == 1);
    }
    {  // throw: the event behind it is not lost
        Rig<B> r;
        int keys = 0;
        const wb::KeyBinding bound = r.ctx.commands().bindKey({Key::S}, wb::ShortcutScope::application(), [&] {
            ++keys;
            return true;
        });
        r.start();
        r.b.setVisible(false);
        r.onEnd = [] { throw std::runtime_error("handler"); };
        r.queue(Input::Key);
        CHECK_THROWS_AS(r.ctx.update(0), std::runtime_error);
        r.onEnd = nullptr;
        r.ctx.update(0);
        CHECK(keys == 1);
        CHECK(r.cancels == 1);
    }
}

// The modal comes from the capture's own handler, which captures again at once, from the host between
// two queued events, or from an event that the capture doesn't take.
template <class B>
void modalFromWithin() {
    {
        Rig<B> r;
        int second = 0;
        r.start();
        r.onEnd = [&] {
            r.dialog.open();
            r.ctx.captureNextInput(r.b, {.keys = true, .mouse = true}, [&](const wb::CapturedInput& c) {
                CHECK(c.cancelled());
                ++second;
            });
        };
        r.ui.key(Key::S);
        CHECK(r.taken == 1);
        r.ui.key(Key::Enter);
        CHECK(r.accepted == 1);
        CHECK(second == 1);
    }
    {
        Rig<B> r;
        r.start();
        r.ctx.queueEvent(r.win.id(), wb::PointerEvent{.action = PointerAction::Move, .pos = {5, 390}});
        r.dialog.open();
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Enter, true});
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Enter, false});
        r.ctx.update(0);
        CHECK(r.accepted == 1);
        CHECK(r.cancels == 1);
        CHECK(r.taken == 0);
    }
    for (const bool enter : {true, false}) {  // a finger's tap opens it, all in one update
        CAPTURE(enter);
        Rig<B> r;
        r.beside.onClick([&] { r.dialog.open(); });
        r.start();
        const wb::Vec2 at = r.beside.bounds().center();
        for (const PointerAction a : {PointerAction::Down, PointerAction::Up})
            r.ctx.queueEvent(r.win.id(), wb::PointerEvent{.action = a, .type = PointerType::Touch, .pos = at});
        if (enter) {
            r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Enter, true});
            r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Enter, false});
        } else {
            r.ctx.queueEvent(r.win.id(), wb::GamepadEvent{GamepadButton::A, true, 1});
            r.ctx.queueEvent(r.win.id(), wb::GamepadEvent{GamepadButton::A, false, 1});
        }
        r.ctx.update(0);
        CHECK(r.besideClicks == 1);
        CHECK(r.accepted == 1);
        CHECK(r.cancels == 1);
        CHECK(r.taken == 0);
    }
}

// The screen comes back: the button captures again, and took nothing meanwhile.
template <class B>
void comesBack() {
    Rig<B> r;
    r.start();
    r.stack.template push<wb::Column>();
    r.ui.wait(1);
    r.stack.pop();
    r.ui.wait(1);
    CHECK_FALSE(r.b.capturing());
    CHECK(r.cancels == 1);
    r.start();
    r.ui.key(Key::S);
    CHECK(r.taken == 1);
    CHECK(r.said().size() == 1);  // a capture that ends within reach still says what is bound
}

template <class B>
void insideTheModal() {
    Rig<B> r;
    B& in = r.dialog.template add<B>(std::nullopt);
    in.setCaptureOptions(r.b.captureOptions());
    int got = 0;
    in.captured.connect([&](const auto&) { ++got; });
    r.dialog.open();
    r.ui.wait(1);
    in.focus();
    r.ui.key(Key::Enter);
    REQUIRE(in.capturing());
    r.ui.wait(1);
    CHECK(in.capturing());
    auto& above = r.win.overlay().template add<wb::Dialog>("Above");
    SUBCASE("the topmost") {
        r.ui.key(Key::S);
        CHECK(got == 1);
    }
    SUBCASE("another above it") {
        above.open();
        r.ctx.update(0);
        CHECK_FALSE(in.capturing());
        CHECK(got == 1);
        above.close(0);
        r.ui.wait(1);
        in.focus();
        r.ui.key(Key::Enter);
        CHECK(in.capturing());
    }
    CHECK(r.dialog.isOpen());
}

}  // namespace

TEST_CASE("a rebinding button's capture ends once the button can't be reached") {
    SUBCASE("KeyBindingButton") { endsOutOfReach<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { endsOutOfReach<wb::BindingButton>(); }
}

TEST_CASE("what comes after a capture that ended out of reach goes to what is there") {
    SUBCASE("KeyBindingButton") { reachesWhatIsThere<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { reachesWhatIsThere<wb::BindingButton>(); }
}

TEST_CASE("a rebinding button's capture goes on while the button can be reached") {
    SUBCASE("KeyBindingButton") { goesOnWithinReach<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { goesOnWithinReach<wb::BindingButton>(); }
}

TEST_CASE("the handler of a capture that ended out of reach may do anything") {
    SUBCASE("KeyBindingButton") { handlerMay<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { handlerMay<wb::BindingButton>(); }
}

TEST_CASE("a modal that the capture's own handler or the host opens") {
    SUBCASE("KeyBindingButton") { modalFromWithin<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { modalFromWithin<wb::BindingButton>(); }
}

TEST_CASE("a screen that comes back captures again") {
    SUBCASE("KeyBindingButton") { comesBack<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { comesBack<wb::BindingButton>(); }
}

TEST_CASE("a rebinding button inside the topmost modal captures") {
    SUBCASE("KeyBindingButton") { insideTheModal<wb::KeyBindingButton>(); }
    SUBCASE("BindingButton") { insideTheModal<wb::BindingButton>(); }
}

TEST_CASE("a capturing button scrolled out of view goes on, and one in a minimised window") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 100}});
    wb::ScrollArea& area = win.root().add<wb::ScrollArea>();
    wb::KeyBindingButton& b = area.add<wb::KeyBindingButton>();
    area.add<wb::Panel>().layout().minSize = {10, 2000};
    int got = 0;
    b.captured.connect([&](const std::optional<wb::InputBinding>& r) { got += r ? 1 : 100; });
    wb::TestDriver ui(win);
    ui.wait(0);
    b.focus();
    ui.key(Key::Enter);
    REQUIRE(b.capturing());
    SUBCASE("scrolled out") {
        area.setScrollOffset({0, 1000});
        ui.wait(1);
        REQUIRE(b.bounds().y + b.bounds().h < 0);
    }
    SUBCASE("minimised") {
        win.applyState(wb::WindowState::Minimized);
        ui.wait(1);
    }
    CHECK(b.capturing());
    ui.key(Key::S);
    CHECK(got == 1);
}

TEST_CASE("a removed owner's capture ends silently while its exit plays, and one without an owner goes on") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 100}});
    wb::Button& owner = win.root().add<wb::Button>("x");
    wb::Dialog& d = win.overlay().add<wb::Dialog>("D");
    d.addButton("OK", 1, true);
    ctx.update(0);
    int calls = 0;
    const auto done = [&](const wb::CapturedInput&) { ++calls; };
    SUBCASE("no owner") {
        ctx.captureNextInput({.keys = true}, done);
        d.open();
        owner.setVisible(false);
        ctx.update(1);
        CHECK(ctx.capturingInput());
        ctx.queueEvent(win.id(), wb::KeyEvent{Key::Enter, true});
        ctx.update(0);
        CHECK(calls == 1);
        CHECK(d.isOpen());
    }
    SUBCASE("an exit") {
        auto fade = std::make_shared<wb::Animation>();
        fade->name = "exit";
        fade->tracks.push_back({.property = wb::AnimProperty::Opacity,
                                .duration = 5,
                                .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}});
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        wb::StylePatch patch;
        patch.onDisappear = fade;
        theme->rule({"Button"}, patch);
        ctx.setTheme(theme);
        ctx.update(0);
        ctx.captureNextInput(owner, {.keys = true}, done);
        owner.remove();
        ctx.update(0.01);
        REQUIRE(win.root().children().size() == 1);  // its ghost
        CHECK_FALSE(ctx.capturingInput());
        CHECK(calls == 0);
    }
}
