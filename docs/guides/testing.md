# Testing your UI

`wb::TestDriver` works your UI in a test the way a user does. It clicks, types, drags, taps and presses gamepad buttons, and your test then checks what happened. It needs no window on the screen and no GPU, and it works with any test framework.

It is in `widgetbox::core`. Include `<widgetbox/test_driver.hpp>`; `<widgetbox/widgetbox.hpp>` does not include it.

## 1. A first test

This is a whole test file. It uses [doctest](https://github.com/doctest/doctest), but any framework will do. The form is in the file to keep the example short; in your project it is in the app's own code.

```cpp
#include <doctest/doctest.h>

#include <widgetbox/test_driver.hpp>
#include <widgetbox/widgetbox.hpp>

class SignInForm : public wb::Column {
public:
    SignInForm() {
        setSpacing(8);
        auto& label = add<wb::Label>("Name");
        auto& name = add<wb::TextField>();
        name.setLabeledBy(&label);
        auto& button = add<wb::Button>("Sign in");
        auto& message = add<wb::Label>("");
        button.onClick([&name, &message] {
            message.setText(name.text().empty() ? "Please type your name" : "Welcome, " + name.text());
        });
    }
};

TEST_CASE("signing in welcomes the user") {
    wb::Context context;
    wb::Window& window = context.createWindow({.size = {400, 300}});
    window.root().add<SignInForm>();
    wb::TestDriver ui(window);

    ui.click(ui.find("Sign in"));
    CHECK(ui.exists("Please type your name"));

    ui.click(ui.find("Name"));
    ui.type("Ada");
    ui.click(ui.find("Sign in"));
    CHECK(ui.exists("Welcome, Ada"));
}
```

The CMake lines for it, in a project that already has WidgetBox (`find_package` or `add_subdirectory`):

```cmake
enable_testing()

include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)  # doctest 2.4.12 asks for a version that CMake 4 refuses
FetchContent_MakeAvailable(doctest)

add_executable(app_tests sign_in_test.cpp)
target_link_libraries(app_tests PRIVATE widgetbox::core doctest::doctest_with_main)
add_test(NAME app_tests COMMAND app_tests)
```

What happens in the test:

- The `Context` and the `Window` are made without `wb::App`, so nothing opens. Add your UI to `window.root()` as the app does.
- `find("Name")` finds the text field, because its label gives it that name (`setLabeledBy`).
- `click` moves the mouse there and presses, so the field takes the focus. `type` then types into it.
- Each call has done its work when it returns. The next line can check the result.

If a step cannot be done, the call throws `wb::TestDriverError`. The test then stops at that step.

Two things may differ from your app:

- **The font.** A `Context` starts with a simple built-in font, so texts have other sizes than in your app. To use the app's font, link `widgetbox::text` and call `wb::text::install(context)`.
- **The theme.** Call `context.setTheme` if your app has its own.

## 2. Finding things

`find` takes the name a screen reader would say, spelled exactly: a button's text, a control's label, or the text of a row, a cell or a tab.

```cpp
ui.doubleClick(ui.find("notes.txt"));                  // a row of a list
ui.click(ui.find("Delete", wb::AccessRole::Button));   // the button, not the row of that name
ui.click(ui.findByTag("primary"));                     // the widget with setTag("primary")
CHECK_FALSE(ui.exists("Really delete?"));
```

- **Two things with one name.** A control wins over the label that names it, and a button wins over the dialog around it. When the name is still not clear, `find` throws and lists what it found. Give the role too, as above.
- **Tags.** `findByTag` finds a widget by its `setTag`, also when it is hidden.
- **Asking.** `exists` only asks and does not throw when nothing, or more than one thing, has the name.
- **Your own references.** Every call that acts also takes a widget (`ui.click(saveButton)`), a point (`wb::Vec2`) or an area (`wb::Rect`, which means its centre). Points and areas are in the window's layout units.

`find` sees what a screen reader sees. It does not find what is hidden or behind a modal dialog, nor a row far out of view, which the list has not made yet. Scroll to such a row first (`scrollToIndex`), then call `ui.wait(0)`. Do the same after you add a list: its rows are made in the next update.

If `find` cannot find a control because it has no name, a screen reader user cannot tell what it is either. [Give it a name](accessibility.md#naming-your-widgets).

Before it acts on a widget, a call scrolls it into view and waits, for 2 seconds at most, until it stops moving. It throws when the widget is hidden, disabled or covered, because a user could not use it either. `hover` and `wheel` accept a disabled widget, and so does `swipe` in a `ScrollArea`, which scrolls from there too. A row found by its name is not scrolled to: some of it must show.

## 3. Mouse and keyboard

```cpp
ui.click(ui.find("Title"));
ui.shortcut("Primary+A");  // Cmd+A with Apple's keys, else Ctrl+A
ui.type("New title");
ui.key(wb::Key::Enter);
```

| Call | What it does |
|---|---|
| `click`, `doubleClick`, `rightClick` | A click there. `click` also takes a button, modifiers and a count. |
| `hover` | Moves the mouse there. |
| `drag(from, to)` | Presses at `from`, moves to `to` and lets go. |
| `press`, `moveTo`, `release` | The same in steps, to check something half way. |
| `wheel(at, {0, -1})` | Turns the wheel one notch; a negative `y` scrolls down. It also takes modifiers. |
| `type(text)` | Types into the focused widget. |
| `key(key, modifiers)` | Presses one key. It types no text. The key is where a US keyboard has it; a third argument gives another place, so `key(wb::Key::Z, {}, wb::Key::W)` is the Z of a French keyboard. |
| `shortcut("Primary+S")` | Presses a shortcut. `Primary` is Cmd with Apple's keys, else Ctrl. |
| `send(event)` | Queues any other event, such as a key that is held down. |

Two calls of `click` are two single clicks. For a double click, use `doubleClick`. The one exception is a widget with a `DoubleTapRecognizer` that accepts the mouse: it counts by its own time, so put a `wait` of `GestureSettings::doubleTapSeconds` or longer between two single clicks on it (section 4).

## 4. Time

Clicks and keys take no time. Time passes when you say so, and it is the `Context`'s own time, so the test does not sleep.

```cpp
ui.click(ui.find("Save"));
ui.waitUntil([&] { return ui.exists("Saved"); }, 5, "the file to be saved");

ui.hover(ui.find("Open"));
ui.wait(1);  // the tooltip shows
CHECK(ui.exists("Opens another file"));
```

- `wait(seconds)` runs frames of 1/60 s. Use it for something that takes a known time, such as a tooltip or an animation.
- `waitUntil(condition, timeout, what)` runs frames until the condition holds. The timeout is 5 seconds unless you give one. When it runs out, the call throws, and the error says `what` you waited for.
- `wait(0)` runs one update in which no time passes.

A click, a key or the wheel ends a tooltip. It shows again only after the mouse has left the widget, or the spot in it that the tooltip belongs to (such as one tab of a `TabBar`), and come back, so `hover` something else first. A disabled widget shows its tooltip too.

A few other calls let time pass when they need it: those that wait for a moving widget, and the touch calls in the next section.

The frames run as fast as the computer can. So 5 seconds of `waitUntil` may be over in a moment, before a thread or a server of yours has answered. In a test, give the UI its data directly instead.

## 5. Touch and gamepad

```cpp
ui.tap(ui.find("Play"));
ui.swipe(ui.find("Song 5"), ui.find("Song 1"));  // scrolls the list
```

- `tap(at)` taps with a finger. Two calls are two taps, never a double tap.
- `longPress(at)` holds a finger there as long as the `Context`'s gesture settings ask. It opens a context menu.
- `swipe(from, to, seconds)` moves a finger. A list may go on scrolling after a quick swipe: `wait` for the end of that.
- `pinch(at, scale)` moves two fingers apart for a scale above 1, and together below 1.

And the gamepad:

```cpp
ui.connectPad(wb::GamepadType::Xbox);
ui.pad(wb::GamepadButton::DPadDown);  // from Play to Stop
ui.pad(wb::GamepadButton::A);
```

- `pad(button)` presses a button and lets go. It works without `connectPad`, but then the type of the pad is not known.
- `padAxis(axis, value)` moves a stick or a trigger. It stays there until you set it to 0.

## 6. Reading a failure

The error says what was in the way. When the name is not there, it lists the names that are:

```text
nothing is called "Save"; what is here: Button "Load"
```

This one means that the button is there but cannot be used now:

```text
Load is disabled
```

And here a dialog is open that the test did not close:

```text
Load is behind Discard changes?, which is modal
```

`ui.tree()` gives the whole window as text: each thing with its role, its name, its value and its states. With doctest, put this line after you make the driver, and a failed check, or a step that throws, prints the tree as it is at that moment:

```cpp
INFO(ui.tree());
```

Common causes:

- **"nothing is called ..."**: the name is spelled in another way, or the thing appears only after some time. Use `waitUntil`.
- **"... is covered by ..."**: a menu, a popup or a panel lies over it. Close it first, as a user would.
- **"nothing has the keyboard focus ..."**: click the field before you `type`.

## 7. Games

A game often runs its own step before the UI's. Give the driver your frame with `setFrame`, and every frame it runs goes through it:

```cpp
ui.setFrame([&](double seconds) {
    game.step(seconds);
    context.update(seconds);
});
```

Your function must call `context.update` itself. It also runs for each click or key, with 0 seconds, so your step must accept 0. `setFrame({})` goes back to the plain update.

## 8. What the driver does not do

- **Images.** It does not take or compare screenshots. A test can check what is there and what it says, not how it looks.
- **Other processes.** It runs inside your test and works on your widgets directly. It cannot drive an app that is already running, nor the system's own windows, such as a native file dialog.
- **Several windows.** One driver works one window, with the menus, popups and dialogs shown inside it. For a second window, make a second driver.
- **Calls from a handler.** Inside an update, for example in an `onClick`, a call that acts or lets time pass throws.

See also: [accessibility](accessibility.md), for the names, and [gestures](gestures.md).
