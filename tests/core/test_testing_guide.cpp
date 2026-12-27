// The code of docs/guides/testing.md, so that what the guide shows compiles and passes. The last case
// checks that every C++ block of the guide is here word for word: the first one is the text between
// the two markers, the others lie in the cases below it.
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

// guide: begin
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
// guide: end

namespace {

struct Fixture {
    wb::Context context;
    wb::Window& window = context.createWindow({.size = {400, 300}});
    wb::Column& page = window.root().add<wb::Column>();
    wb::TestDriver ui{window};
};

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(s, '\r');
    return s;
}

// The text with `spaces` more in front of each line that is not empty.
std::string indented(const std::string& text, std::size_t spaces) {
    std::string out;
    bool start = true;
    for (const char c : text) {
        if (start && c != '\n') out.append(spaces, ' ');
        out += c;
        start = c == '\n';
    }
    return out;
}

std::string errorOf(const auto& call) {
    try {
        call();
    } catch (const wb::TestDriverError& e) {
        return e.what();
    }
    return "";
}

}  // namespace

TEST_CASE("the testing guide finds things") {
    Fixture f;
    wb::TestDriver& ui = f.ui;
    auto& bar = f.page.add<wb::Row>();
    int deletes = 0, saves = 0;
    bar.add<wb::Button>("Delete").onClick([&] { ++deletes; });
    auto& save = bar.add<wb::Button>("Save");
    save.setTag("primary");
    save.onClick([&] { ++saves; });
    auto& files = f.page.add<wb::ListView>();
    files.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"notes.txt", "Delete"}));
    files.layout().preferred.h = 100;
    std::vector<wb::ItemKey> opened;
    files.onActivated([&](wb::ItemKey k) { opened.push_back(k); });
    ui.wait(0);

    ui.doubleClick(ui.find("notes.txt"));                  // a row of a list
    ui.click(ui.find("Delete", wb::AccessRole::Button));   // the button, not the row of that name
    ui.click(ui.findByTag("primary"));                     // the widget with setTag("primary")
    CHECK_FALSE(ui.exists("Really delete?"));

    CHECK(opened.size() == 1);
    CHECK(deletes == 1);
    CHECK(saves == 1);
    ui.click(save);
    CHECK(saves == 2);
    CHECK(errorOf([&] { ui.click(ui.find("Delete")); }).starts_with("2 things are called \"Delete\": "));
}

TEST_CASE("the testing guide uses the mouse and the keyboard") {
    Fixture f;
    wb::TestDriver& ui = f.ui;
    f.page.add<wb::Slider>(0.f, 1.f, 0.f).setAccessibleName("Volume");
    auto& field = f.page.add<wb::TextField>("old");
    field.setAccessibleName("Title");
    ui.wait(0);

    ui.click(ui.find("Title"));
    ui.shortcut("Primary+A");  // Cmd+A with Apple's keys, else Ctrl+A
    ui.type("New title");
    ui.key(wb::Key::Enter);

    CHECK(field.text() == "New title");
}

TEST_CASE("the testing guide lets time pass") {
    Fixture f;
    wb::TestDriver& ui = f.ui;
    auto& status = f.page.add<wb::Label>("");
    auto& save = f.page.add<wb::Button>("Save");
    save.onClick([&] { f.context.addTimer(2, [&] { status.setText("Saved"); }); });
    f.page.add<wb::Button>("Open").setTooltip("Opens another file");

    ui.click(ui.find("Save"));
    ui.waitUntil([&] { return ui.exists("Saved"); }, 5, "the file to be saved");

    ui.hover(ui.find("Open"));
    ui.wait(1);  // the tooltip shows
    CHECK(ui.exists("Opens another file"));

    CHECK(errorOf([&] { ui.waitUntil([] { return false; }, 5, "the file to be saved"); }) ==
          "gave up waiting for the file to be saved after 5 s");
}

TEST_CASE("the testing guide uses touch and a gamepad") {
    Fixture f;
    wb::TestDriver& ui = f.ui;
    std::vector<std::string> names;
    for (int i = 1; i <= 50; ++i) names.push_back("Song " + std::to_string(i));
    int plays = 0, stops = 0;
    auto& play = f.page.add<wb::Button>("Play");
    play.onClick([&] { ++plays; });
    f.page.add<wb::Button>("Stop").onClick([&] { ++stops; });
    auto& songs = f.page.add<wb::ListView>();
    songs.setModel(std::make_shared<wb::StringListModel>(names));
    songs.setAccessibleName("Songs");
    songs.layout().preferred.h = 200;
    ui.wait(0);

    ui.tap(ui.find("Play"));
    ui.swipe(ui.find("Song 5"), ui.find("Song 1"));  // scrolls the list

    CHECK(plays == 1);
    CHECK(songs.scrollOffset().y > 0);

    play.focus();
    ui.connectPad(wb::GamepadType::Xbox);
    ui.pad(wb::GamepadButton::DPadDown);  // from Play to Stop
    ui.pad(wb::GamepadButton::A);

    CHECK(stops == 1);
}

TEST_CASE("the testing guide reads a failure") {
    Fixture f;
    wb::TestDriver& ui = f.ui;
    auto& load = f.page.add<wb::Button>("Load");
    ui.wait(0);
    const std::string guide = readText(std::string(WB_EXAMPLES_DIR) + "/../docs/guides/testing.md");
    const auto shown = [&](const std::string& error) {
        INFO(error);
        CHECK(guide.find("\n" + error + "\n") != std::string::npos);
    };
    shown(errorOf([&] { ui.click(ui.find("Save")); }));
    load.setEnabled(false);
    shown(errorOf([&] { ui.click(load); }));
    load.setEnabled(true);
    auto& dialog = f.window.overlay().add<wb::Dialog>("Discard changes?");
    dialog.addButton("Discard", wb::Dialog::Accepted);
    dialog.open();
    shown(errorOf([&] { ui.click(load); }));

    INFO(ui.tree());
}

TEST_CASE("the testing guide runs a game's own step") {
    struct Game {
        double played = 0;
        void step(double seconds) { played += seconds; }
    } game;
    Fixture f;
    wb::Context& context = f.context;
    wb::TestDriver& ui = f.ui;

    ui.setFrame([&](double seconds) {
        game.step(seconds);
        context.update(seconds);
    });
    ui.wait(2);

    CHECK(game.played == doctest::Approx(2));
    CHECK(context.time() == doctest::Approx(2));
    ui.setFrame({});
    ui.wait(1);
    CHECK(game.played == doctest::Approx(2));
    CHECK(context.time() == doctest::Approx(3));
}

TEST_CASE("the testing guide's code is the code compiled here") {
    const std::string root = std::string(WB_EXAMPLES_DIR) + "/..";
    const std::string code = readText(root + "/tests/core/test_testing_guide.cpp");
    const std::string guide = readText(root + "/docs/guides/testing.md");
    const std::string begin = "\n// guide: begin\n", end = "// guide: end\n", fence = "\n```cpp\n";
    const std::size_t from = code.find(begin), to = code.find(end);
    REQUIRE(from != std::string::npos);
    REQUIRE(to != std::string::npos);
    std::size_t blocks = 0;
    for (std::size_t at = guide.find(fence); at != std::string::npos; at = guide.find(fence, at)) {
        const std::size_t start = at + fence.size(), close = guide.find("\n```\n", start);
        REQUIRE(close != std::string::npos);
        const std::string block = guide.substr(start, close + 1 - start);
        INFO(block);
        if (blocks++ == 0)
            CHECK(block == code.substr(from + begin.size(), to - from - begin.size()));
        else
            CHECK(code.find("\n" + indented(block, 4)) != std::string::npos);
        at = close;
    }
    CHECK(blocks == 8);
}
