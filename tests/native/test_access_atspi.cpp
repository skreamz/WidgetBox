// The Linux AT-SPI bridge (access_atspi.cpp): a Platform's own accessibility source answering a
// client connection's AT-SPI calls on the bus, and the signals it emits. Linux only, suite `dbus`:
// the cases run only under the private session bus ctest's widgetbox_native_dbus gives them
// (dbus-run-session with tests/native/dbus-test-session.conf), and skip otherwise (test_main.cpp
// unsets DBUS_SESSION_BUS_ADDRESS, so nothing reaches the developer's real session bus). A case
// that wants an accessibility bus sets AT_SPI_BUS_ADDRESS to that private session's address for
// its own duration (AtspiBusGuard), so the session bus is the a11y bus; no registry runs there, so
// Socket.Embed fails and is ignored.
#if defined(__linux__) && !defined(__ANDROID__)

#include <doctest/doctest.h>

#include <poll.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/input_binding.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#if defined(WB_HAVE_ATSPI_CONSTANTS)
#include <atspi/atspi-constants.h>
#endif

#include "access_atspi.hpp"
#include "access_atspi_text.hpp"
#include "access_map_desktop.hpp"
#include "dbus_loader.hpp"
#include "marked_strings.hpp"
#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;
namespace dbus = wb::native::detail::dbus;

#if defined(WB_HAVE_ATSPI_CONSTANTS)
// The values access_atspi.cpp writes out.
static_assert(ATSPI_ROLE_APPLICATION == 75);
static_assert(ATSPI_LAYER_WIDGET == 3);
static_assert(ATSPI_RELATION_LABELLED_BY == 2);
static_assert(ATSPI_LOCALE_TYPE_MESSAGES == 0 && ATSPI_LOCALE_TYPE_NUMERIC == 4);
static_assert(ATSPI_COORD_TYPE_WINDOW == 1 && ATSPI_COORD_TYPE_PARENT == 2);
#endif

namespace {

constexpr const char* kAppPath = "/org/a11y/atspi/accessible/root";
constexpr const char* kAccessible = "org.a11y.atspi.Accessible";
constexpr const char* kText = "org.a11y.atspi.Text";
constexpr const char* kEditableText = "org.a11y.atspi.EditableText";
// "a", e-acute (2 bytes), U+1F600 (4 bytes), "b wide": 9 code points in 13 bytes.
constexpr const char* kWide = "a\xC3\xA9\xF0\x9F\x98\x80"
                              "b wide";
// The counted bound of every wait: 600 turns of a 50 ms poll() (30 s), never a deadline.
constexpr int kTurns = 600;
constexpr int kTurnMs = 50;

bool haveBus() {
    if (!dbus::api()) {
        MESSAGE("libdbus-1.so.3 is not installed: skipped");
        return false;
    }
    if (!dbus::sessionAddress().empty()) return true;
    MESSAGE("no private session bus (ctest runs it as widgetbox_native_dbus under dbus-run-session): skipped");
    return false;
}

std::string_view sv(const char* s) { return s ? std::string_view(s) : std::string_view(); }

// Sets AT_SPI_BUS_ADDRESS (the private session's address) for the case, and puts back what was
// there (test_main.cpp unsets it) at the end, so no case leaks it into the next.
struct AtspiBusGuard {
    std::optional<std::string> saved;
    // An empty address unsets it.
    explicit AtspiBusGuard(const std::string& address) {
        if (const char* old = std::getenv("AT_SPI_BUS_ADDRESS")) saved = old;
        if (address.empty())
            ::unsetenv("AT_SPI_BUS_ADDRESS");
        else
            ::setenv("AT_SPI_BUS_ADDRESS", address.c_str(), 1);
    }
    AtspiBusGuard(const AtspiBusGuard&) = delete;
    AtspiBusGuard& operator=(const AtspiBusGuard&) = delete;
    ~AtspiBusGuard() {
        if (saved)
            ::setenv("AT_SPI_BUS_ADDRESS", saved->c_str(), 1);
        else
            ::unsetenv("AT_SPI_BUS_ADDRESS");
    }
};

// One turn's wait: a 50 ms poll() on nothing, or on the client's socket.
void waitTurn(int fd = -1) {
    pollfd p{fd, POLLIN, 0};
    ::poll(&p, fd >= 0 ? 1 : 0, kTurnMs);
}

template <class T>
T& at(T& w, float left, float top) {
    w.layout().offsets = {left, top, 0, 0};
    return w;
}

// A Platform (with its own AT-SPI source) attached to a Context window.
struct Rig {
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    Canvas& canvas = win.root().add<Canvas>();
    std::unique_ptr<Platform> platform = std::make_unique<Platform>(ctx);

    Rig() {
        REQUIRE(platform->accessibility() != nullptr);
        ctx.setAccessibilityBridge(platform->accessibility());
        platform->attach(win, NativeWindow{HandleKind::X11, nullptr, nullptr});
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    ~Rig() { destroy(); }
    void destroy() {
        if (!platform) return;
        platform->detach(win);
        ctx.setAccessibilityBridge(nullptr);
        platform.reset();
    }
    void frame() {
        platform->poll();
        ctx.update(0);
        ctx.render();
    }
    // The bridge's name on the a11y bus, once it registered (empty if it never does).
    std::string busName() {
        for (int i = 0; i < kTurns; ++i) {
            std::string name = nd::atspiBusNameForTesting(*platform);
            if (!name.empty()) return name;
            waitTurn();
        }
        return {};
    }
    // The path of the window's root node, or of the node named `name` ("" when there is none).
    std::string rootPath() {
        AccessTree* tree = ctx.accessibilityTree();
        const AccessNode* root = tree ? tree->root(win.id()) : nullptr;
        return root ? nd::atspiPathForTesting(*platform, win.id(), root->id) : std::string();
    }
    std::string pathOf(std::string_view name) {
        return pathWhere([name](const AccessInfo& info) { return info.name == name; });
    }
    // The path of the first node (depth first) whose description `want` accepts ("" when none).
    std::string pathWhere(const std::function<bool(const AccessInfo&)>& want) {
        AccessTree* tree = ctx.accessibilityTree();
        const AccessNode* root = tree ? tree->root(win.id()) : nullptr;
        std::vector<const AccessNode*> pending;
        if (root) pending.push_back(root);
        while (!pending.empty()) {
            const AccessNode* n = pending.back();
            pending.pop_back();
            if (want(n->info)) return nd::atspiPathForTesting(*platform, win.id(), n->id);
            for (const AccessNodeId& c : n->children)
                if (const AccessNode* child = tree->node(c)) pending.push_back(child);
        }
        return {};
    }
};

// A client of the bridge on the bus.
struct Client {
    std::unique_ptr<dbus::Connection> conn = dbus::Connection::open(dbus::sessionAddress());
    std::string dest;
    std::string lastError;

    // A method call's reply (null on an error, whose name is in lastError). The 5 s timeout bounds
    // a failure only. It asserts nothing (a worker thread calls it: a failed REQUIRE would throw
    // there and std::terminate the binary); a call that cannot be built is null, "no message".
    dbus::Message call(std::string_view path, const char* iface, const char* member,
                       const std::function<void(dbus::Writer&)>& args = {}) {
        const std::string p(path);
        dbus::Message m(dbus::api()->message_new_method_call(dest.c_str(), p.c_str(), iface, member));
        if (!m) {
            lastError = "no message";
            return {};
        }
        if (args) {
            dbus::Writer w(m.get());
            args(w);
        }
        lastError.clear();
        return conn->call(m.get(), 5000, &lastError);
    }
    // The (so) references of an a(so) reply.
    std::vector<std::pair<std::string, std::string>> refs(std::string_view path, const char* member) {
        std::vector<std::pair<std::string, std::string>> out;
        dbus::Message reply = call(path, kAccessible, member);
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        while (!r.atEnd()) {
            std::string_view name, p;
            REQUIRE(r.enterStruct());
            REQUIRE(r.readString(name));
            REQUIRE(r.readObjectPath(p));
            r.leave();
            out.emplace_back(std::string(name), std::string(p));
        }
        return out;
    }
    std::uint32_t u32(std::string_view path, const char* iface, const char* member) {
        dbus::Message reply = call(path, iface, member);
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::uint32_t v = 0;
        REQUIRE(r.readU32(v));
        return v;
    }
    std::string str(std::string_view path, const char* iface, const char* member) {
        dbus::Message reply = call(path, iface, member);
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view v;
        REQUIRE(r.readString(v));
        return std::string(v);
    }
    // A property through org.freedesktop.DBus.Properties.Get, as a string.
    std::string strProperty(std::string_view path, const char* iface, const char* name) {
        dbus::Message reply = call(path, "org.freedesktop.DBus.Properties", "Get",
                                   [&](dbus::Writer& w) { w.str(iface).str(name); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view v;
        REQUIRE(r.enterVariant());
        REQUIRE(r.readString(v));
        return std::string(v);
    }
    // An int32 property through org.freedesktop.DBus.Properties.Get.
    std::int32_t i32Property(std::string_view path, const char* iface, const char* name) {
        dbus::Message reply = call(path, "org.freedesktop.DBus.Properties", "Get",
                                   [&](dbus::Writer& w) { w.str(iface).str(name); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t v = 0;
        REQUIRE(r.enterVariant());
        REQUIRE(r.readI32(v));
        return v;
    }
    // A call whose reply is one boolean (false on an error).
    bool boolean(std::string_view path, const char* iface, const char* member,
                 const std::function<void(dbus::Writer&)>& args) {
        dbus::Message reply = call(path, iface, member, args);
        if (!reply) return false;
        dbus::Reader r(reply.get());
        bool v = false;
        return r.readBool(v) && v;
    }
};

// A signal the client received: its member and the (detail, detail1) of the AT-SPI event.
struct AtspiEvent {
    std::string member, path, detail, text;
    std::int32_t detail1 = 0, detail2 = 0;
    std::uint32_t number = 0;  // a uint32 value
};

// The client's next AT-SPI event signal that `want` accepts, running the rig's frames between
// polls (the flush is what sends them); nullopt after kTurns turns.
std::optional<AtspiEvent> waitSignal(Rig& rig, Client& c, const std::function<bool(const AtspiEvent&)>& want) {
    const dbus::Api* a = dbus::api();
    for (int i = 0; i < kTurns; ++i) {
        rig.frame();
        while (dbus::Message m = c.conn->pop()) {
            if (a->message_get_type(m.get()) != dbus::kMessageSignal) continue;
            if (!sv(a->message_get_interface(m.get())).starts_with("org.a11y.atspi.Event.")) continue;
            AtspiEvent s{std::string(sv(a->message_get_member(m.get()))), std::string(sv(a->message_get_path(m.get()))),
                     {}, {}, 0, 0, 0};
            dbus::Reader r(m.get());
            std::string_view detail;
            if (r.readString(detail)) s.detail = detail;
            r.readI32(s.detail1);
            r.readI32(s.detail2);
            if (r.enterVariant()) {
                std::string_view text;
                if (r.readString(text)) s.text = text;
                r.readU32(s.number);
                r.leave();
            }
            if (want(s)) return s;
        }
        waitTurn(c.conn->fd());
    }
    return std::nullopt;
}

}  // namespace

// Pure: every node atspiInterfaces can give Text is one the bridge tracks (isTextRole), and an
// editable one has it even empty and unnamed.
TEST_CASE("AT-SPI text: the tracked roles cover every Text interface") {
    for (int i = 0; i <= static_cast<int>(AccessRole::Link); ++i) {
        AccessInfo info;
        info.role = static_cast<AccessRole>(i);
        info.name = "n";
        info.value = "v";
        const std::vector<std::string_view> all = nd::atspiInterfaces(info);
        const bool text = std::find(all.begin(), all.end(), std::string_view(kText)) != all.end();
        CHECK(text == nd::atspi_text::isTextRole(info.role));
    }
    AccessInfo empty;
    empty.role = AccessRole::TextField;
    CHECK(nd::atspi_text::isTextRole(empty.role));
    const std::vector<std::string_view> emptyAll = nd::atspiInterfaces(empty);
    CHECK(std::find(emptyAll.begin(), emptyAll.end(), std::string_view(kText)) != emptyAll.end());
}

// Pure: the span a TextChanged carries.
TEST_CASE("AT-SPI text: a change is the span between the common prefix and suffix") {
    using nd::atspi_text::textChange;
    const auto c = textChange("abc", "abXc");
    CHECK(c.offset == 2);
    CHECK(c.removed.empty());
    CHECK(c.inserted == "X");
    CHECK(c.insertedLength == 1);
    // e-acute (C3 A9) to e-grave (C3 A8): the shared lead byte is no code point of its own.
    const auto accent = textChange("x\xC3\xA9y", "x\xC3\xA8y");
    CHECK(accent.offset == 1);
    CHECK(accent.removed == "\xC3\xA9");
    CHECK(accent.inserted == "\xC3\xA8");
    CHECK(accent.removedLength == 1);
    CHECK(accent.insertedLength == 1);
    // U+1F600 to U+1F601 at the end: the shared tail bytes stay in the span too.
    const auto emoji = textChange("\xF0\x9F\x98\x80\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80\xF0\x9F\x98\x81");
    CHECK(emoji.offset == 1);
    CHECK(emoji.removedLength == 1);
    CHECK(emoji.inserted == "\xF0\x9F\x98\x81");
    // A repeated letter: the prefix takes what it can, the suffix only the rest.
    const auto repeat = textChange("aa", "aaa");
    CHECK(repeat.offset == 2);
    CHECK(repeat.inserted == "a");
    const auto gone = textChange("abc", "");
    CHECK(gone.offset == 0);
    CHECK(gone.removed == "abc");
    CHECK(gone.removedLength == 3);
    CHECK(gone.inserted.empty());
}

TEST_SUITE("dbus") {

TEST_CASE("AT-SPI: localized names and the locale are in the app's language") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    constexpr const char* kAction = "org.a11y.atspi.Action";
    constexpr const char* kApplication = "org.a11y.atspi.Application";
    Rig rig;
    rig.canvas.add<Button>("OK");
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const std::string okPath = rig.pathOf("OK"), root = rig.rootPath();
    REQUIRE_FALSE(okPath.empty());
    // A string answered to a call with one int32 or uint32.
    const auto first = [&](std::string_view path, const char* iface, const char* member, bool isSigned, int n) {
        dbus::Message reply = c.call(path, iface, member, [&](dbus::Writer& w) {
            if (isSigned) w.i32(n);
            else w.u32(static_cast<std::uint32_t>(n));
        });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view v;
        REQUIRE(r.readString(v));
        return std::string(v);
    };

    // Nothing set: AT-SPI's own names and no locale.
    CHECK(c.str(okPath, kAccessible, "GetLocalizedRoleName") == "push button");
    CHECK(c.str(kAppPath, kAccessible, "GetLocalizedRoleName") == "application");
    CHECK(first(okPath, kAction, "GetLocalizedName", true, 0) == "click");
    CHECK(c.strProperty(okPath, kAccessible, "Locale").empty());
    CHECK(c.strProperty(kAppPath, kAccessible, "Locale").empty());
    CHECK(first(kAppPath, kApplication, "GetLocale", false, 0).empty());

    // The bridge has emitted for this window before: from here on it knows the root.
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object',member='ChildrenChanged'"));
    c.conn->flush();
    rig.canvas.add<Button>("More");
    REQUIRE(waitSignal(rig, c, [](const AtspiEvent& e) { return e.member == "ChildrenChanged"; }));

    // A new language while the client is there: it is told, though no node reads differently.
    Strings s = markedStrings();
    s.setLanguage("pt-BR");
    rig.ctx.setStrings(std::move(s));
    const auto told = waitSignal(rig, c, [&](const AtspiEvent& e) {
        return e.member == "ChildrenChanged" && e.path == root;
    });
    REQUIRE(told);
    CHECK(rig.pathOf("OK") == okPath);
    CHECK(c.str(okPath, kAccessible, "GetLocalizedRoleName") == "<push button>");
    CHECK(c.str(root, kAccessible, "GetLocalizedRoleName") == "<frame>");
    CHECK(c.str(kAppPath, kAccessible, "GetLocalizedRoleName") == "<application>");
    CHECK(first(okPath, kAction, "GetLocalizedName", true, 0) == "<click>");
    CHECK(first(okPath, kAction, "GetLocalizedName", true, 99).empty());
    CHECK(c.strProperty(okPath, kAccessible, "Locale") == "pt_BR");
    CHECK(c.strProperty(kAppPath, kAccessible, "Locale") == "pt_BR");
    CHECK(first(kAppPath, kApplication, "GetLocale", false, 0) == "pt_BR");
    CHECK(first(kAppPath, kApplication, "GetLocale", false, 4).empty());  // how numbers are written
    // What clients compare stays.
    CHECK(c.str(okPath, kAccessible, "GetRoleName") == "push button");
    CHECK(c.str(kAppPath, kAccessible, "GetRoleName") == "application");
    CHECK(first(okPath, kAction, "GetName", true, 0) == "click");
}

TEST_CASE("AT-SPI: a field's description ends with its max length, in the app's language") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& field = rig.canvas.add<TextField>();
    field.setLabel("Nickname");
    field.setMaxLength(12);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const std::string path = rig.pathOf("Nickname");
    REQUIRE_FALSE(path.empty());
    const auto description = [&] { return c.strProperty(path, kAccessible, "Description"); };
    CHECK(description() == "At most 12 characters");
    field.setMaxLength(20);  // the limit alone
    rig.frame();
    CHECK(description() == "At most 20 characters");
    field.setMaxLength(12);
    rig.frame();
    CHECK(c.strProperty(kAppPath, kAccessible, "Description").empty());
    field.setInvalidReason("Already taken");
    rig.frame();
    CHECK(description() == "Already taken, At most 12 characters");
    field.setAccessibleDescription("Shown to others");
    field.setMaxLength(1);
    rig.frame();
    CHECK(description() == "Shown to others, At most 1 character");
    field.setMaxLength(12);
    rig.ctx.setStrings(markedStrings());
    rig.frame();
    CHECK(description() == "<Shown to others, <At most 12 characters>>");
    field.setReadOnly(true);
    rig.frame();
    CHECK(description() == "Shown to others");
}

TEST_CASE("AT-SPI: a client walks the dialog") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& ok = rig.canvas.add<Button>("OK");
    int clicks = 0;
    ok.onClick([&] { ++clicks; });
    at(rig.canvas.add<Checkbox>("Loud"), 0, 40).setInvalidReason("Too loud");
    at(rig.canvas.add<Switch>("Wi-Fi"), 0, 120);
    auto& slider = at(rig.canvas.add<Slider>(0.0f, 10.0f, 5.0f), 0, 80);
    slider.setStep(1.0f);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    REQUIRE(rig.ctx.accessibilityTree() != nullptr);

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    CHECK(c.u32(kAppPath, kAccessible, "GetRole") == 75u);  // ATSPI_ROLE_APPLICATION
    CHECK(c.strProperty(kAppPath, "org.a11y.atspi.Application", "ToolkitName") == "WidgetBox");
    CHECK(c.strProperty(kAppPath, kAccessible, "Name") == "Main");
    const auto windows = c.refs(kAppPath, "GetChildren");
    REQUIRE(windows.size() == 1);
    CHECK(windows[0].first == c.dest);
    CHECK(windows[0].second == rig.rootPath());
    CHECK(c.u32(windows[0].second, kAccessible, "GetRole") == nd::atspiRole(AccessRole::Window));

    // The window's descendants down to "OK".
    std::string okPath;
    std::vector<std::string> pending{windows[0].second};
    while (!pending.empty() && okPath.empty()) {
        const std::string p = pending.back();
        pending.pop_back();
        for (const auto& [name, child] : c.refs(p, "GetChildren")) {
            CHECK(name == c.dest);
            if (c.strProperty(child, kAccessible, "Name") == "OK") okPath = child;
            pending.push_back(child);
        }
    }
    REQUIRE_FALSE(okPath.empty());
    CHECK(okPath == rig.pathOf("OK"));
    AccessInfo button;
    button.role = AccessRole::Button;
    CHECK(c.u32(okPath, kAccessible, "GetRole") == nd::atspiRole(button));
    CHECK(c.str(okPath, kAccessible, "GetRoleName") == "push button");
    // The Switch reports a toggle button and its name.
    {
        const std::string switchPath = rig.pathOf("Wi-Fi");
        REQUIRE_FALSE(switchPath.empty());
        CHECK(c.u32(switchPath, kAccessible, "GetRole") == 62u);  // ATSPI_ROLE_TOGGLE_BUTTON
        CHECK(c.str(switchPath, kAccessible, "GetRoleName") == "toggle button");
    }
    {
        dbus::Message reply = c.call(okPath, kAccessible, "GetState");
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        std::uint32_t low = 0;
        REQUIRE(r.readU32(low));
        CHECK((low & (1u << nd::atspi_state::kEnabled)) != 0u);
        CHECK((low & (1u << nd::atspi_state::kShowing)) != 0u);
        std::uint32_t high = 0;
        REQUIRE(r.readU32(high));
        CHECK((high & (1u << (nd::atspi_state::kInvalidEntry - 32))) == 0u);
    }
    // The checkbox with an invalid reason: INVALID_ENTRY, and the reason as its description.
    {
        const std::string loudPath = rig.pathOf("Loud");
        REQUIRE_FALSE(loudPath.empty());
        dbus::Message reply = c.call(loudPath, kAccessible, "GetState");
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        std::uint32_t low = 0, high = 0;
        REQUIRE(r.readU32(low));
        REQUIRE(r.readU32(high));
        CHECK((high & (1u << (nd::atspi_state::kInvalidEntry - 32))) != 0u);
        CHECK(c.strProperty(loudPath, kAccessible, "Description") == "Too loud");
    }
    {
        dbus::Message reply = c.call(okPath, "org.a11y.atspi.Action", "GetName", [](dbus::Writer& w) { w.i32(0); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view name;
        CHECK((r.readString(name) && name == "click"));
    }
    {
        dbus::Message reply = c.call(okPath, "org.a11y.atspi.Action", "DoAction", [](dbus::Writer& w) { w.i32(0); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        bool done = false;
        CHECK((r.readBool(done) && done));
    }
    for (int i = 0; i < kTurns && clicks == 0; ++i) {
        rig.frame();
        if (clicks == 0) waitTurn();
    }
    CHECK(clicks == 1);

    // The slider's Value: setting CurrentValue steps once toward it.
    std::string sliderPath;
    for (const auto& [name, child] : c.refs(windows[0].second, "GetChildren"))
        if (c.u32(child, kAccessible, "GetRole") == nd::atspiRole(AccessRole::Slider)) sliderPath = child;
    if (sliderPath.empty())
        for (const auto& [name, group] : c.refs(windows[0].second, "GetChildren"))
            for (const auto& [childName, child] : c.refs(group, "GetChildren"))
                if (c.u32(child, kAccessible, "GetRole") == nd::atspiRole(AccessRole::Slider)) sliderPath = child;
    REQUIRE_FALSE(sliderPath.empty());
    {
        dbus::Message reply = c.call(sliderPath, "org.freedesktop.DBus.Properties", "Get",
                                     [](dbus::Writer& w) { w.str("org.a11y.atspi.Value").str("CurrentValue"); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        double v = 0;
        REQUIRE(r.enterVariant());
        CHECK((r.readDouble(v) && v == doctest::Approx(5.0)));
    }
    CHECK(c.call(sliderPath, "org.freedesktop.DBus.Properties", "Set", [](dbus::Writer& w) {
        w.str("org.a11y.atspi.Value").str("CurrentValue").beginVariant("d").dbl(9.0).end();
    }));
    for (int i = 0; i < kTurns && slider.value() < 5.5f; ++i) {
        rig.frame();
        if (slider.value() < 5.5f) waitTurn();
    }
    CHECK(slider.value() == doctest::Approx(6.0f));

    // An unknown method and the Peer interface.
    CHECK_FALSE(c.call(okPath, kAccessible, "NoSuchMethod"));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownMethod");
    CHECK(c.call(okPath, "org.freedesktop.DBus.Peer", "Ping"));
    if (dbus::Message id = c.call(okPath, "org.freedesktop.DBus.Peer", "GetMachineId")) {
        dbus::Reader r(id.get());
        std::string_view text;
        CHECK((r.readString(text) && text == dbus::localMachineId()));
    } else {
        CHECK(dbus::localMachineId().empty());
    }
    CHECK_FALSE(c.call(okPath, "org.freedesktop.DBus.Peer", "Nope"));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownMethod");
}

TEST_CASE("AT-SPI: a heading has its level and its text, a link its role") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    rig.canvas.add<Label>("Sound").setAccessibleHeading(2);
    at(rig.canvas.add<Button>("Read more"), 0, 40).setAccessibleRole(AccessRole::Link);
    at(rig.canvas.add<Label>("Plain"), 0, 80);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const auto attribute = [&](const std::string& path, std::string_view key) {
        dbus::Message reply = c.call(path, kAccessible, "GetAttributes");
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        std::string found;
        while (!r.atEnd()) {
            REQUIRE(r.enterStruct());
            std::string_view k, v;
            REQUIRE((r.readString(k) && r.readString(v)));
            r.leave();
            if (k == key) found = std::string(v);
        }
        return found;
    };
    const std::string heading = rig.pathOf("Sound"), link = rig.pathOf("Read more"), plain = rig.pathOf("Plain");
    REQUIRE_FALSE(heading.empty());
    REQUIRE_FALSE(link.empty());
    REQUIRE_FALSE(plain.empty());
    CHECK(c.u32(heading, kAccessible, "GetRole") == 83u);
    CHECK(c.str(heading, kAccessible, "GetRoleName") == "heading");
    CHECK(attribute(heading, "level") == "2");
    CHECK(attribute(heading, "toolkit") == "WidgetBox");
    CHECK(c.u32(link, kAccessible, "GetRole") == 88u);
    CHECK(c.str(link, kAccessible, "GetRoleName") == "link");
    CHECK(attribute(link, "level").empty());
    CHECK(attribute(plain, "level").empty());
    // The text a Label had as a label.
    dbus::Message reply = c.call(heading, kText, "GetText", [](dbus::Writer& w) { w.i32(0).i32(-1); });
    REQUIRE(reply);
    dbus::Reader r(reply.get());
    std::string_view text;
    CHECK((r.readString(text) && text == "Sound"));
}

TEST_CASE("AT-SPI relation set") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    // The label follows its control in the tree.
    auto& slider = rig.canvas.add<Slider>(0.0f, 10.0f, 5.0f);
    auto& label = at(rig.canvas.add<Label>("Volume"), 0, 40);
    slider.setLabeledBy(&label);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    REQUIRE(rig.ctx.accessibilityTree() != nullptr);

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());

    struct Relation {
        std::uint32_t type = 0;
        std::vector<std::pair<std::string, std::string>> targets;
    };
    const auto relations = [&c](const std::string& path) {
        std::vector<Relation> out;
        dbus::Message reply = c.call(path, kAccessible, "GetRelationSet");
        REQUIRE(reply);
        CHECK(sv(dbus::api()->message_get_signature(reply.get())) == "a(ua(so))");
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        while (!r.atEnd()) {
            Relation& rel = out.emplace_back();
            REQUIRE(r.enterStruct());
            REQUIRE(r.readU32(rel.type));
            REQUIRE(r.enterArray());
            while (!r.atEnd()) {
                std::string_view name, p;
                REQUIRE(r.enterStruct());
                REQUIRE(r.readString(name));
                REQUIRE(r.readObjectPath(p));
                r.leave();
                rel.targets.emplace_back(std::string(name), std::string(p));
            }
            r.leave();
            r.leave();
        }
        return out;
    };
    const auto pathOfRole = [&rig](AccessRole role) {
        return rig.pathWhere([role](const AccessInfo& info) { return info.role == role; });
    };
    const std::string sliderPath = pathOfRole(AccessRole::Slider), labelPath = pathOfRole(AccessRole::Text);
    REQUIRE_FALSE(sliderPath.empty());
    REQUIRE_FALSE(labelPath.empty());

    // One relation, LABELLED_BY (2), to the label.
    const std::vector<Relation> set = relations(sliderPath);
    REQUIRE(set.size() == 1);
    CHECK(set[0].type == 2u);
    REQUIRE(set[0].targets.size() == 1);
    CHECK(set[0].targets[0].first == c.dest);
    CHECK(set[0].targets[0].second == labelPath);
    // None for a node without a label, the window and the application.
    CHECK(relations(labelPath).empty());
    CHECK(relations(rig.rootPath()).empty());
    CHECK(relations(kAppPath).empty());

    // A label without a node names the slider with no relation.
    label.setAccessibilityHidden(true);
    rig.frame();
    CHECK(c.strProperty(sliderPath, kAccessible, "Name") == "Volume");
    CHECK(relations(sliderPath).empty());
}

TEST_CASE("AT-SPI: no reader, no tree") {
    if (!haveBus()) return;
    // No AT_SPI_BUS_ADDRESS (test_main.cpp unsets it), and the private session has no
    // org.a11y.Bus: the bridge finds no accessibility bus and reports no reader.
    REQUIRE(std::getenv("AT_SPI_BUS_ADDRESS") == nullptr);
    Rig rig;
    rig.canvas.add<Button>("OK");
    for (int i = 0; i < 10; ++i) rig.frame();
    CHECK(rig.ctx.accessibilityTree() == nullptr);
    CHECK_FALSE(rig.ctx.screenReaderActive());
    CHECK(nd::atspiBusNameForTesting(*rig.platform).empty());
}

TEST_CASE("AT-SPI: the first client call activates the reader") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    rig.canvas.add<Button>("OK");
    rig.frame();
    CHECK(rig.ctx.accessibilityTree() == nullptr);

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object',member='ChildrenChanged'"));
    // The application itself is no query of a window: still no reader.
    const auto windows = c.refs(kAppPath, "GetChildren");
    REQUIRE(windows.size() == 1);
    rig.frame();
    CHECK(rig.ctx.accessibilityTree() == nullptr);

    // The window root before its first tree: the root only.
    CHECK(c.refs(windows[0].second, "GetChildren").empty());
    for (int i = 0; i < kTurns && rig.ctx.accessibilityTree() == nullptr; ++i) {
        rig.frame();
        if (rig.ctx.accessibilityTree() == nullptr) waitTurn();
    }
    REQUIRE(rig.ctx.accessibilityTree() != nullptr);
    CHECK(rig.ctx.screenReaderActive());
    const std::optional<AtspiEvent> added =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "ChildrenChanged" && s.detail == "add"; });
    REQUIRE(added);
    CHECK(added->path == kAppPath);
    // The tree is there now: the window's root has the button.
    const auto now = c.refs(kAppPath, "GetChildren");
    REQUIRE(now.size() == 1);
    CHECK(now[0].second == rig.rootPath());
    CHECK(c.refs(now[0].second, "GetChildren").size() == 1);
}

TEST_CASE("AT-SPI: extents at scale") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    rig.win.setDpiScale(2.0f);
    rig.ctx.setUserScale(1.25f);
    auto& probe = at(rig.canvas.add<Button>("Go"), 10, 20);
    probe.layout().preferred = Size{40, 8};
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const std::string path = rig.pathOf("Go");
    REQUIRE_FALSE(path.empty());
    dbus::Message reply = c.call(path, "org.a11y.atspi.Component", "GetExtents", [](dbus::Writer& w) { w.u32(1); });
    REQUIRE(reply);
    dbus::Reader r(reply.get());
    std::int32_t x = 0, y = 0, width = 0, height = 0;
    REQUIRE(r.enterStruct());
    CHECK((r.readI32(x) && r.readI32(y) && r.readI32(width) && r.readI32(height)));
    CHECK(x == 25);
    CHECK(y == 50);
    CHECK(width == 100);
    CHECK(height == 20);
}

TEST_CASE("AT-SPI: a removed node's path is an unknown object") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& ok = rig.canvas.add<Button>("OK");
    rig.canvas.add<Button>("Cancel");
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const std::string path = rig.pathOf("OK");
    REQUIRE_FALSE(path.empty());
    CHECK(c.call(path, kAccessible, "GetRole"));
    ok.remove(Transition::Immediate);
    rig.frame();
    rig.frame();
    CHECK_FALSE(c.call(path, kAccessible, "GetRole"));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownObject");
    CHECK_FALSE(c.call("/org/widgetbox/a11y/999/1", kAccessible, "GetRole"));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownObject");
}

TEST_CASE("AT-SPI: destroying the Platform mid-call") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    rig.canvas.add<Button>("OK");
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    const std::string root = rig.rootPath();
    REQUIRE_FALSE(root.empty());
    // A second client calls in a loop while the Platform goes, until a call fails: each gets an
    // answer or an error (the bus's NoReply or ServiceUnknown once the bridge left), never a hang
    // past its 5 s timeout. The loop's count only bounds a bridge that never leaves.
    Client caller;
    REQUIRE(caller.conn);
    caller.dest = c.dest;
    std::atomic<bool> started{false};
    int answered = 0;
    bool failed = false;
    std::thread t([&] {
        for (int i = 0; i < 100000 && !failed; ++i) {
            if (caller.call(root, kAccessible, "GetChildren"))
                ++answered;
            else
                failed = true;
            started.store(true);
        }
    });
    for (int i = 0; i < kTurns && !started.load(); ++i) waitTurn();
    rig.destroy();
    t.join();
    CHECK(failed);
    CHECK(caller.lastError != "no message");
    CHECK(answered > 0);
}

TEST_CASE("AT-SPI: focus and announcements are signals") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& first = rig.canvas.add<Button>("First");
    auto& second = at(rig.canvas.add<Button>("Second"), 0, 40);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));

    first.focus();
    const std::optional<AtspiEvent> focused = waitSignal(rig, c, [](const AtspiEvent& s) {
        return s.member == "StateChanged" && s.detail == "focused" && s.detail1 == 1;
    });
    REQUIRE(focused);
    CHECK(focused->path == rig.pathOf("First"));

    second.focus();
    const std::string firstPath = rig.pathOf("First");
    const std::optional<AtspiEvent> left = waitSignal(rig, c, [&](const AtspiEvent& s) {
        return s.member == "StateChanged" && s.detail == "focused" && s.detail1 == 0;
    });
    REQUIRE(left);
    CHECK(left->path == firstPath);

    rig.ctx.announce("Saved");
    const std::optional<AtspiEvent> said =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "Announcement"; });
    REQUIRE(said);
    CHECK(said->text == "Saved");
    CHECK(said->detail1 == 1);  // polite

    // Also where it is the focused node's new name.
    second.setText("Sent");
    rig.ctx.announce("Sent");
    const std::optional<AtspiEvent> sent =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "Announcement"; });
    REQUIRE(sent);
    CHECK(sent->text == "Sent");
}

TEST_CASE("AT-SPI: a rebinding button's capture sends one announcement at each end") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    for (const bool named : {false, true}) {
        INFO("named ", named);
        Rig rig;
        auto& b = rig.canvas.add<KeyBindingButton>(InputBinding{Key::W});
        if (named) b.setAccessibleName("Forward");
        const auto bound = b.captured.connect([&](const std::optional<InputBinding>& got) {
            if (got) b.setBinding(got);
        });
        nd::forceScreenReaderForTesting(*rig.platform, true);
        rig.frame();
        b.focus();
        rig.frame();
        rig.frame();
        Client c;
        REQUIRE(c.conn);
        c.dest = rig.busName();
        REQUIRE_FALSE(c.dest.empty());
        REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));
        // What a key press sends: the announcements and new names, up to an announcement of the test's own.
        const auto said = [&](Key k) {
            rig.ctx.queueEvent(rig.win.id(), KeyEvent{k, true, false, {}, k});
            rig.ctx.queueEvent(rig.win.id(), KeyEvent{k, false, false, {}, k});
            rig.frame();
            rig.ctx.announce("end");
            std::vector<std::string> out;
            waitSignal(rig, c, [&](const AtspiEvent& e) {
                if (e.member == "Announcement" && e.text == "end") return true;
                if (e.member == "Announcement") out.push_back(e.text);
                if (e.member == "PropertyChange" && e.detail == "accessible-name") out.push_back("name " + e.text);
                return false;
            });
            return out;
        };
        using Said = std::vector<std::string>;
        CHECK(said(Key::Enter) == Said{"Press a key or button\u2026"});
        REQUIRE(b.capturing());
        CHECK(said(Key::S) == (named ? Said{"S"} : Said{"name S", "S"}));
        REQUIRE_FALSE(b.capturing());
        (void)said(Key::Enter);
        CHECK(said(Key::Escape) == Said{"S"});
    }
}

namespace {

// A node with a fixed role and name, and states the case sets.
struct StateProbe : Widget {
    AccessRole accessRole;
    std::string accessName;
    AccessStates states;
    StateProbe(AccessRole r, std::string n) : accessRole(r), accessName(std::move(n)) {}
    Size measure(Size) override { return {60, 10}; }
    void setStates(AccessStates s) {
        states = s;
        invalidatePaint();
    }
    void rename(std::string n) {
        accessName = std::move(n);
        invalidatePaint();
    }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        out.role = accessRole;
        out.name = accessName;
        out.states = states;
    }
};

bool isNameChange(const AtspiEvent& s) { return s.member == "PropertyChange" && s.detail == "accessible-name"; }

}  // namespace

TEST_CASE("AT-SPI: state, name, value and modal signals") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& box = rig.canvas.add<Checkbox>("Agree");
    auto& section = at(rig.canvas.add<StateProbe>(AccessRole::TreeItem, "Section"), 0, 40);
    AccessStates folded;
    folded.expandable = true;
    section.setStates(folded);
    auto& row = at(rig.canvas.add<StateProbe>(AccessRole::ListItem, "Row"), 0, 80);
    AccessStates selectable;
    selectable.selectable = true;
    row.setStates(selectable);
    auto& slider = at(rig.canvas.add<Slider>(0.0f, 10.0f, 5.0f), 0, 120);
    slider.setStep(1.0f);
    auto& dialog = rig.win.overlay().add<Dialog>("Confirm");
    dialog.add<Button>("Yes");
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Window'"));
    // Every name change seen while waiting for another signal (a NodeChanged's name comes first).
    int names = 0;
    const auto waitFor = [&](const std::function<bool(const AtspiEvent&)>& want) {
        return waitSignal(rig, c, [&](const AtspiEvent& s) {
            if (isNameChange(s)) ++names;
            return want(s);
        });
    };

    // The window's first focus: Window Activate on its root.
    box.focus();
    const std::optional<AtspiEvent> activated = waitFor([](const AtspiEvent& s) { return s.member == "Activate"; });
    REQUIRE(activated);
    CHECK(activated->path == rig.rootPath());

    // A toggle: checked, and no name.
    names = 0;
    box.setChecked(true);
    const std::optional<AtspiEvent> checked =
        waitFor([](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "checked"; });
    REQUIRE(checked);
    CHECK(checked->detail1 == 1);
    CHECK(checked->path == rig.pathOf("Agree"));
    CHECK(names == 0);

    // An expand: expanded, and no name.
    AccessStates open = folded;
    open.expanded = true;
    section.setStates(open);
    const std::optional<AtspiEvent> expanded =
        waitFor([](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "expanded"; });
    REQUIRE(expanded);
    CHECK(expanded->detail1 == 1);
    CHECK(expanded->path == rig.pathOf("Section"));
    CHECK(names == 0);

    // A selection: selected, and no name.
    AccessStates picked = selectable;
    picked.selected = true;
    row.setStates(picked);
    const std::optional<AtspiEvent> selected =
        waitFor([](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "selected"; });
    REQUIRE(selected);
    CHECK(selected->detail1 == 1);
    CHECK(selected->path == rig.pathOf("Row"));
    CHECK(names == 0);

    // An invalid reason: invalid-entry on, then off.
    box.setInvalidReason("Must agree");
    const std::optional<AtspiEvent> invalid =
        waitFor([](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "invalid-entry"; });
    REQUIRE(invalid);
    CHECK(invalid->detail1 == 1);
    CHECK(invalid->path == rig.pathOf("Agree"));
    box.setInvalidReason({});
    const std::optional<AtspiEvent> valid =
        waitFor([](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "invalid-entry"; });
    REQUIRE(valid);
    CHECK(valid->detail1 == 0);

    // A real rename: accessible-name with the new name.
    section.rename("Chapter");
    const std::optional<AtspiEvent> renamed = waitSignal(rig, c, isNameChange);
    REQUIRE(renamed);
    CHECK(renamed->text == "Chapter");
    CHECK(renamed->path == rig.pathOf("Chapter"));

    // A value change: accessible-value.
    slider.setValue(7.0f);
    const std::optional<AtspiEvent> value = waitSignal(rig, c, [](const AtspiEvent& s) {
        return s.member == "PropertyChange" && s.detail == "accessible-value";
    });
    REQUIRE(value);
    CHECK(value->path == rig.pathWhere([](const AccessInfo& info) { return info.role == AccessRole::Slider; }));

    // A modal opening, then closing: modal on, then off, on the window's root.
    dialog.open();
    const std::optional<AtspiEvent> modal =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "modal"; });
    REQUIRE(modal);
    CHECK(modal->detail1 == 1);
    CHECK(modal->path == rig.rootPath());
    dialog.reject();
    const std::optional<AtspiEvent> modeless =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "StateChanged" && s.detail == "modal"; });
    REQUIRE(modeless);
    CHECK(modeless->detail1 == 0);
}

TEST_CASE("AT-SPI: a changed role and heading level are signalled") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& text = rig.canvas.add<Label>("Sound");
    auto& more = at(rig.canvas.add<Button>("Read more"), 0, 40);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));
    const std::string textPath = rig.pathOf("Sound"), morePath = rig.pathOf("Read more");
    REQUIRE_FALSE(textPath.empty());
    REQUIRE_FALSE(morePath.empty());
    // The role and level signals seen so far; waitSignal stops at each.
    int roles = 0, levels = 0;
    const auto next = [&](std::string_view member, std::string_view detail) {
        return waitSignal(rig, c, [&](const AtspiEvent& s) {
            if (s.member == "PropertyChange" && s.detail == "accessible-role") ++roles;
            if (s.member == "AttributesChanged") ++levels;
            return s.member == member && s.detail == detail;
        });
    };

    // A Label that becomes a heading: its role and its level.
    text.setAccessibleHeading(2);
    std::optional<AtspiEvent> role = next("PropertyChange", "accessible-role");
    REQUIRE(role);
    CHECK(role->path == textPath);
    CHECK(role->number == 83u);
    CHECK(c.u32(textPath, kAccessible, "GetRole") == 83u);
    std::optional<AtspiEvent> level = next("AttributesChanged", "level");
    REQUIRE(level);
    CHECK(level->path == textPath);
    CHECK(level->text == "2");

    // Another level: the level alone. A rename: neither.
    text.setAccessibleHeading(3);
    level = next("AttributesChanged", "level");
    REQUIRE(level);
    CHECK(level->text == "3");
    CHECK(roles == 1);
    text.setText("Music");
    REQUIRE(next("PropertyChange", "accessible-name"));
    CHECK(roles == 1);
    CHECK(levels == 2);

    // A plain Label again: no level.
    text.setAccessibleHeading(0);
    role = next("PropertyChange", "accessible-role");
    REQUIRE(role);
    CHECK(role->number == c.u32(textPath, kAccessible, "GetRole"));
    CHECK(role->number != 83u);
    level = next("AttributesChanged", "level");
    REQUIRE(level);
    CHECK(level->text.empty());

    // Any other cause: a role of the app's own.
    more.setAccessibleRole(AccessRole::Link);
    role = next("PropertyChange", "accessible-role");
    REQUIRE(role);
    CHECK(role->path == morePath);
    CHECK(role->number == 88u);
    CHECK(levels == 3);
}

namespace {

// A fake org.a11y.Bus on the private session: IsEnabled and ScreenReaderEnabled as `enabled` says, and the
// session itself as the a11y bus's address. The test's loop answers it between frames.
struct FakeA11yBus {
    std::unique_ptr<dbus::Connection> conn = dbus::Connection::open(dbus::sessionAddress());
    bool enabled;
    int addressCalls = 0;
    explicit FakeA11yBus(bool on) : enabled(on) {
        REQUIRE(conn);
        REQUIRE(conn->requestName("org.a11y.Bus") == dbus::kRequestNamePrimaryOwner);
    }
    void writeStatus(dbus::Writer& w) const {
        for (const char* key : {"IsEnabled", "ScreenReaderEnabled"})
            w.beginDict().str(key).beginVariant("b").boolean(enabled).end().end();
    }
    void answer() {
        const dbus::Api* a = dbus::api();
        while (dbus::Message m = conn->pop()) {
            if (a->message_get_type(m.get()) != dbus::kMessageMethodCall) continue;
            const std::string_view member = sv(a->message_get_member(m.get()));
            dbus::Message reply(a->message_new_method_return(m.get()));
            REQUIRE(reply);
            {
                dbus::Writer w(reply.get());
                dbus::Reader r(m.get());
                std::string_view iface, name;
                if (member == "GetAddress") {
                    ++addressCalls;
                    w.str(dbus::sessionAddress());
                } else if (member == "GetAll") {
                    w.beginArray("{sv}");
                    writeStatus(w);
                    w.end();
                } else if (member == "Get" && r.readString(iface) && r.readString(name)) {
                    w.beginVariant("b").boolean(enabled).end();
                }
            }
            conn->send(reply.get());
        }
        conn->flush();
    }
    // Both flags change, as the desktop tells it.
    void set(bool on) {
        enabled = on;
        dbus::Message changed(dbus::api()->message_new_signal("/org/a11y/bus", "org.freedesktop.DBus.Properties",
                                                              "PropertiesChanged"));
        REQUIRE(changed);
        {
            dbus::Writer w(changed.get());
            w.str("org.a11y.Status").beginArray("{sv}");
            writeStatus(w);
            w.end().beginArray("s").end();
        }
        REQUIRE(conn->send(changed.get()));
        conn->flush();
    }
    // Frames and answers until `done` holds (counted turns).
    void until(Rig& rig, const std::function<bool()>& done) {
        for (int i = 0; i < kTurns && !done(); ++i) {
            answer();
            rig.frame();
            if (!done()) waitTurn(conn->fd());
        }
    }
};

}  // namespace

TEST_CASE("AT-SPI: org.a11y.Status turns the reader on and off") {
    if (!haveBus()) return;
    AtspiBusGuard guard("");  // the a11y bus comes from org.a11y.Bus.GetAddress
    FakeA11yBus fake(true);
    Rig rig;
    rig.canvas.add<Button>("OK");
    fake.until(rig, [&] { return rig.ctx.screenReaderActive(); });
    CHECK(rig.ctx.screenReaderActive());
    CHECK(fake.addressCalls == 1);
    // On the a11y bus (the address GetAddress gave): registered there.
    std::string name;
    for (int i = 0; i < kTurns && name.empty(); ++i) {
        name = nd::atspiBusNameForTesting(*rig.platform);
        if (name.empty()) waitTurn();
    }
    CHECK_FALSE(name.empty());

    // Both flags turn false: the reader goes.
    fake.set(false);
    fake.until(rig, [&] { return !rig.ctx.screenReaderActive(); });
    CHECK_FALSE(rig.ctx.screenReaderActive());
}

TEST_CASE("AT-SPI text: a field published before the bus was joined tells its first change") {
    if (!haveBus()) return;
    AtspiBusGuard guard("");
    FakeA11yBus fake(false);
    Rig rig;
    auto& field = rig.canvas.add<TextField>("ab");
    // The host learns of a reader from elsewhere, so that the tree is there and at rest first.
    nd::forceScreenReaderForTesting(*rig.platform, true);
    field.focus();
    field.setSelection(2, 2);
    for (int i = 0; i < 20; ++i) {
        fake.answer();
        rig.frame();
        waitTurn(fake.conn->fd());
    }
    REQUIRE(rig.ctx.screenReaderActive());
    REQUIRE(nd::atspiBusNameForTesting(*rig.platform).empty());
    Client c;
    REQUIRE(c.conn);
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));

    fake.set(true);
    fake.until(rig, [&] { return !nd::atspiBusNameForTesting(*rig.platform).empty(); });
    REQUIRE_FALSE(nd::atspiBusNameForTesting(*rig.platform).empty());
    rig.ctx.queueEvent(rig.win.id(), TextInputEvent{"c"});
    const std::optional<AtspiEvent> inserted =
        waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "TextChanged"; });
    REQUIRE(inserted);
    CHECK(inserted->detail == "insert");
    CHECK(inserted->detail1 == 2);
    CHECK(inserted->text == "c");
}


namespace {

// A text reply's (s, i, i): GetStringAtOffset and GetText*Offset.
struct TextSpan {
    std::string text;
    std::int32_t start = -2, end = -2;
};
TextSpan textSpan(Client& c, const std::string& path, const char* member, std::int32_t offset, std::uint32_t kind) {
    TextSpan out;
    dbus::Message reply = c.call(path, kText, member, [&](dbus::Writer& w) { w.i32(offset).u32(kind); });
    REQUIRE(reply);
    dbus::Reader r(reply.get());
    std::string_view text;
    REQUIRE(r.readString(text));
    out.text = text;
    REQUIRE(r.readI32(out.start));
    REQUIRE(r.readI32(out.end));
    return out;
}

// A Rig with a TextField of `text` (its selection set to `anchor`, `caret`), on the a11y bus with
// the reader forced on, and a client of it.
struct TextRig {
    Rig rig;
    TextField& field;
    Client c;
    std::string path;
    TextRig(const char* text, std::size_t anchor, std::size_t caret) : field(rig.canvas.add<TextField>(text)) {
        field.setSelection(anchor, caret);
        REQUIRE(c.conn);
        // On the bus before the first tree, so the bridge sees the tree it seeds its text from.
        c.dest = rig.busName();
        REQUIRE_FALSE(c.dest.empty());
        nd::forceScreenReaderForTesting(*rig.platform, true);
        rig.frame();
        rig.frame();
        path = rig.pathWhere([](const AccessInfo& info) { return info.role == AccessRole::TextField; });
        REQUIRE_FALSE(path.empty());
    }
    // Frames until `done` holds (counted turns).
    void until(const std::function<bool()>& done) {
        for (int i = 0; i < kTurns && !done(); ++i) {
            rig.frame();
            if (!done()) waitTurn();
        }
    }
};

}  // namespace

TEST_CASE("AT-SPI text: offsets are code points") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    TextRig t(kWide, 7, 7);
    Client& c = t.c;
    const std::string& path = t.path;

    CHECK(t.c.i32Property(path, kText, "CaretOffset") == 3);
    CHECK(t.c.i32Property(path, kText, "CharacterCount") == 9);
    {
        dbus::Message reply = c.call(path, kText, "GetText", [](dbus::Writer& w) { w.i32(0).i32(-1); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view text;
        CHECK((r.readString(text) && text == kWide));
    }
    {
        dbus::Message reply = c.call(path, kText, "GetText", [](dbus::Writer& w) { w.i32(2).i32(4); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view text;
        CHECK((r.readString(text) && text == "\xF0\x9F\x98\x80" "b"));
    }
    // Bytes >= 0x80 are word bytes: the first word runs to the space after "b".
    const TextSpan word = textSpan(c, path, "GetStringAtOffset", 3, 1);
    CHECK(word.text == "a\xC3\xA9\xF0\x9F\x98\x80" "b ");
    CHECK(word.start == 0);
    CHECK(word.end == 5);
    const TextSpan ch = textSpan(c, path, "GetStringAtOffset", 2, 0);
    CHECK(ch.text == "\xF0\x9F\x98\x80");
    CHECK(ch.start == 2);
    CHECK(ch.end == 3);
    const TextSpan line = textSpan(c, path, "GetStringAtOffset", 4, 3);
    CHECK(line.text == kWide);
    CHECK(line.start == 0);
    CHECK(line.end == 9);
    {
        dbus::Message reply = c.call(path, kText, "GetCharacterAtOffset", [](dbus::Writer& w) { w.i32(2); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t cp = 0;
        CHECK((r.readI32(cp) && cp == 0x1F600));
    }
    // Boundaries: word start (1), at, before and after the second word.
    const TextSpan at = textSpan(c, path, "GetTextAtOffset", 6, 1);
    CHECK(at.text == "wide");
    CHECK(at.start == 5);
    CHECK(at.end == 9);
    const TextSpan before = textSpan(c, path, "GetTextBeforeOffset", 6, 1);
    CHECK(before.text == word.text);
    CHECK(before.start == 0);
    CHECK(before.end == 5);
    const TextSpan after = textSpan(c, path, "GetTextAfterOffset", 1, 1);
    CHECK(after.text == "wide");
    CHECK(after.start == 5);
    CHECK(after.end == 9);
    const TextSpan none = textSpan(c, path, "GetTextAfterOffset", 6, 1);
    CHECK(none.text.empty());
    CHECK(none.start == 9);
    CHECK(none.end == 9);
    {
        dbus::Message reply = c.call(path, kText, "GetNSelections");
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t n = -1;
        CHECK((r.readI32(n) && n == 0));
    }
    {
        dbus::Message reply = c.call(path, kText, "GetOffsetAtPoint", [](dbus::Writer& w) { w.i32(1).i32(1).u32(1); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t o = 0;
        CHECK((r.readI32(o) && o == -1));
    }
    {
        dbus::Message reply = c.call(path, kText, "GetAttributes", [](dbus::Writer& w) { w.i32(4); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        CHECK(r.atEnd());
        r.leave();
        std::int32_t s = -1, e = -1;
        CHECK((r.readI32(s) && r.readI32(e)));
        CHECK(s == 0);
        CHECK(e == 9);
    }
    {
        dbus::Message reply = c.call(path, kText, "GetCharacterExtents", [](dbus::Writer& w) { w.i32(0).u32(1); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t x = 0, y = 0, width = 0, height = 0;
        CHECK((r.readI32(x) && r.readI32(y) && r.readI32(width) && r.readI32(height)));
        CHECK(width > 0);
        CHECK(height > 0);
    }

    // The caret, a selection and its removal go back in bytes.
    REQUIRE(c.boolean(path, kText, "SetCaretOffset", [](dbus::Writer& w) { w.i32(1); }));
    t.until([&] { return t.field.caret() == 1; });
    CHECK(t.field.anchor() == 1);
    CHECK(t.field.caret() == 1);
    REQUIRE(c.boolean(path, kText, "SetSelection", [](dbus::Writer& w) { w.i32(0).i32(5).i32(9); }));
    t.until([&] { return t.field.caret() == 13; });
    CHECK(t.field.anchor() == 9);
    CHECK(t.field.caret() == 13);
    t.rig.frame();
    {
        dbus::Message reply = c.call(path, kText, "GetSelection", [](dbus::Writer& w) { w.i32(0); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::int32_t s = -1, e = -1;
        CHECK((r.readI32(s) && r.readI32(e)));
        CHECK(s == 5);
        CHECK(e == 9);
    }
    CHECK_FALSE(c.boolean(path, kText, "SetSelection", [](dbus::Writer& w) { w.i32(1).i32(0).i32(1); }));
    REQUIRE(c.boolean(path, kText, "RemoveSelection", [](dbus::Writer& w) { w.i32(0); }));
    t.until([&] { return t.field.anchor() == 13; });
    CHECK(t.field.anchor() == 13);
    CHECK(t.field.caret() == 13);
}

TEST_CASE("AT-SPI editable text") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    TextRig t(kWide, 7, 7);
    Client& c = t.c;
    const std::string& path = t.path;

    REQUIRE(c.boolean(path, kEditableText, "InsertText", [](dbus::Writer& w) { w.i32(1).str("X").i32(1); }));
    t.until([&] { return t.field.text() != kWide; });
    CHECK(t.field.text() == "aX\xC3\xA9\xF0\x9F\x98\x80" "b wide");
    t.rig.frame();
    // Code points 2 to 4: the e-acute and the emoji.
    REQUIRE(c.boolean(path, kEditableText, "DeleteText", [](dbus::Writer& w) { w.i32(2).i32(4); }));
    t.until([&] { return t.field.text() == "aXb wide"; });
    CHECK(t.field.text() == "aXb wide");
    REQUIRE(c.boolean(path, kEditableText, "SetTextContents", [](dbus::Writer& w) { w.str("new"); }));
    t.until([&] { return t.field.text() == "new"; });
    CHECK(t.field.text() == "new");
    // An empty span (past the end) changes nothing and succeeds.
    CHECK(c.boolean(path, kEditableText, "DeleteText", [](dbus::Writer& w) { w.i32(20).i32(-1); }));
    // No clipboard through the bridge: CopyText has no out argument (an empty reply), CutText and
    // PasteText answer false.
    {
        dbus::Message reply =
            c.call(path, kEditableText, "CopyText", [](dbus::Writer& w) { w.i32(0).i32(1); });
        REQUIRE(reply);
        CHECK(dbus::Reader(reply.get()).atEnd());
    }
    CHECK_FALSE(c.boolean(path, kEditableText, "CutText", [](dbus::Writer& w) { w.i32(0).i32(1); }));
    CHECK_FALSE(c.boolean(path, kEditableText, "PasteText", [](dbus::Writer& w) { w.i32(0); }));
    t.rig.frame();
    t.rig.frame();
    CHECK(t.field.text() == "new");

    // A password field: its value is not on the node, so no InsertText or DeleteText.
    auto& secret = at(t.rig.canvas.add<TextField>("hunter2"), 0, 40);
    secret.setPassword(true);
    t.rig.frame();
    t.rig.frame();
    const std::string secretPath =
        t.rig.pathWhere([](const AccessInfo& info) { return info.states.password; });
    REQUIRE_FALSE(secretPath.empty());
    // Answered (EditableText is listed: the field has SetText), and false.
    for (const bool insert : {true, false}) {
        dbus::Message reply = c.call(secretPath, kEditableText, insert ? "InsertText" : "DeleteText",
                                     [insert](dbus::Writer& w) {
                                         if (insert)
                                             w.i32(0).str("X").i32(1);
                                         else
                                             w.i32(0).i32(-1);
                                     });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        bool done = true;
        CHECK((r.readBool(done) && !done));
    }
    t.rig.frame();
    t.rig.frame();
    CHECK(secret.text() == "hunter2");
}

TEST_CASE("AT-SPI editable text of a list's row and a table's cell") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    // Texts that commitEdit writes and announces.
    struct Names : ListModel {
        std::string name = "a\xC3\xA9" "b";
        int commits = 0;
        std::size_t rowCount() const override { return 1; }
        std::string text(std::size_t, std::size_t) const override { return name; }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string text) override {
            name = std::move(text);
            ++commits;
            rowsChanged.emit(0, 1);
            return std::nullopt;
        }
    };
    const auto names = std::make_shared<Names>();
    const auto cells = std::make_shared<Names>();
    auto& list = at(rig.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 80};
    list.setModel(names);
    list.setEditable(true);
    auto& table = at(rig.canvas.add<TableView>(), 0, 100);
    table.setColumns({{.title = "A", .width = 60}});
    table.layout().preferred = Size{200, 80};
    table.setModel(cells);
    table.setEditable(true);
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    for (const AccessRole role : {AccessRole::ListItem, AccessRole::Cell}) {
        CAPTURE(static_cast<int>(role));
        const auto& model = role == AccessRole::Cell ? cells : names;
        const auto until = [&](int commits) {
            for (int i = 0; i < kTurns && model->commits < commits; ++i) {
                rig.frame();
                if (model->commits < commits) waitTurn();
            }
            rig.frame();  // the bridge has the new text
        };
        const std::string path = rig.pathWhere([&](const AccessInfo& info) { return info.role == role; });
        REQUIRE_FALSE(path.empty());
        REQUIRE(c.boolean(path, kEditableText, "InsertText", [](dbus::Writer& w) { w.i32(2).str("X").i32(1); }));
        until(1);
        REQUIRE(model->name == "a\xC3\xA9Xb");
        REQUIRE(c.boolean(path, kEditableText, "DeleteText", [](dbus::Writer& w) { w.i32(1).i32(3); }));
        until(2);
        REQUIRE(model->name == "ab");
        REQUIRE(c.boolean(path, kEditableText, "SetTextContents", [](dbus::Writer& w) { w.str("new"); }));
        until(3);
        CHECK(model->name == "new");
    }
}

TEST_CASE("AT-SPI: a row edited as another text than it shows is not edited by a client") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    // Shows "Play  (Button)" and edits "Play"; with no kind, shows what it edits.
    struct Shown : ListModel {
        std::string name = "Play", kind = "  (Button)";
        std::size_t rowCount() const override { return 1; }
        std::string text(std::size_t, std::size_t) const override { return name + kind; }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> editText(std::size_t, std::size_t) const override { return name; }
        std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string text) override {
            name = std::move(text);
            rowsChanged.emit(0, 1);
            return std::nullopt;
        }
    };
    const auto rows = std::make_shared<Shown>();
    const auto cells = std::make_shared<Shown>();
    auto& list = at(rig.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 80};
    list.setModel(rows);
    list.setEditable(true);
    auto& table = at(rig.canvas.add<TableView>(), 0, 100);
    table.setColumns({{.title = "A", .width = 160}});
    table.layout().preferred = Size{200, 80};
    table.setModel(cells);
    table.setEditable(true);
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    for (const AccessRole role : {AccessRole::ListItem, AccessRole::Cell}) {
        CAPTURE(static_cast<int>(role));
        const auto& model = role == AccessRole::Cell ? cells : rows;
        const std::string path = rig.pathWhere([&](const AccessInfo& info) { return info.role == role; });
        REQUIRE_FALSE(path.empty());
        // A client can read the name alone, so whatever it sent would hold the kind too.
        const auto write = [&](const char* text) {
            return c.call(path, kEditableText, "SetTextContents", [text](dbus::Writer& w) { w.str(text); });
        };
        CHECK_FALSE(write("Play  (Button)x"));
        CHECK_FALSE(c.call(path, kEditableText, "InsertText", [](dbus::Writer& w) { w.i32(14).str("x").i32(1); }));
        CHECK_FALSE(c.call(path, kEditableText, "DeleteText", [](dbus::Writer& w) { w.i32(4).i32(-1); }));
        for (int i = 0; i < 3; ++i) rig.frame();
        CHECK(model->name == "Play");
        // The same row, showing what is edited: as any row.
        model->kind.clear();
        model->rowsChanged.emit(0, 1);
        rig.frame();
        rig.frame();
        REQUIRE(write("Start"));
        for (int i = 0; i < kTurns && model->name != "Start"; ++i) {
            rig.frame();
            if (model->name != "Start") waitTurn();
        }
        CHECK(model->name == "Start");
    }
}

TEST_CASE("AT-SPI: a row announces whether it is editable, and its edit text is not its value") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    // Shows name + kind and edits the name.
    struct Shown : ListModel {
        std::string name = "Play", kind;
        std::size_t rowCount() const override { return 1; }
        std::string text(std::size_t, std::size_t) const override { return name + kind; }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
        std::optional<std::string> editText(std::size_t, std::size_t) const override { return name; }
        std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string) override { return std::nullopt; }
    };
    const auto model = std::make_shared<Shown>();
    auto& list = at(rig.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 80};
    list.setModel(model);
    list.setEditable(true);
    auto& marker = at(rig.canvas.add<StateProbe>(AccessRole::Button, "0"), 0, 120);
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));
    const std::string path = rig.pathWhere([](const AccessInfo& info) { return info.role == AccessRole::ListItem; });
    REQUIRE_FALSE(path.empty());
    // The row's "editable" changes and values sent until a rename made after `change` arrives.
    int step = 0;
    std::vector<int> editable;
    std::vector<std::string> values;
    const auto after = [&](const std::function<void()>& change) {
        editable.clear();
        values.clear();
        change();
        rig.frame();
        const std::string name = std::to_string(++step);
        marker.rename(name);
        REQUIRE(waitSignal(rig, c, [&](const AtspiEvent& s) {
            if (s.path == path && s.member == "StateChanged" && s.detail == "editable") editable.push_back(s.detail1);
            if (s.path == path && s.member == "PropertyChange" && s.detail == "accessible-value") values.push_back(s.text);
            return isNameChange(s) && s.text == name;
        }));
    };
    const auto show = [&](const char* name, const char* kind) {
        return [&model, name, kind] {
            model->name = name;
            model->kind = kind;
            model->rowsChanged.emit(0, 1);
        };
    };
    // A first event: what comes after is compared with its snapshot.
    rig.ctx.announce("ready");
    REQUIRE(waitSignal(rig, c, [](const AtspiEvent& s) { return s.member == "Announcement"; }));
    after(show("Play", "  (Button)"));
    CHECK(editable == std::vector<int>{0});
    CHECK(values.empty());
    // The edit text alone: nothing a client can read changed.
    after(show("Pla", "y  (Button)"));
    CHECK(editable.empty());
    CHECK(values.empty());
    after(show("Play", ""));
    CHECK(editable == std::vector<int>{1});
    CHECK(values.empty());
    after([&] { list.setEditable(false); });
    CHECK(editable == std::vector<int>{0});
    after([&] { list.setEditable(true); });
    CHECK(editable == std::vector<int>{1});
}

TEST_CASE("AT-SPI: an action on a row is refused once the rows changed") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    const auto names = std::make_shared<StringListModel>(std::vector<std::string>{"a", "b", "c"});
    const auto others = std::make_shared<StringListModel>(std::vector<std::string>{"x", "y"});
    auto& list = at(rig.canvas.add<ListView>(), 0, 0);
    list.layout().preferred = Size{200, 100};
    list.setModel(names);
    list.setEditable(true);
    auto& other = at(rig.canvas.add<ListView>(), 0, 120);
    other.layout().preferred = Size{200, 100};
    other.setModel(others);
    std::vector<ItemKey> activated;
    list.activated.connect([&](ItemKey k) { activated.push_back(k); });
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();
    // An action is posted before its call is answered, so it waits for the next poll().
    const auto write = [&](std::string_view name, const char* text) {
        const std::string path = rig.pathOf(name);
        REQUIRE_FALSE(path.empty());
        REQUIRE(c.boolean(path, kEditableText, "SetTextContents", [&](dbus::Writer& w) { w.str(text); }));
    };
    const auto describe = [&] {  // a frame without its poll()
        rig.ctx.update(0);
        rig.ctx.render();
    };

    // An unchanged view: accepted.
    write("b", "B");
    rig.frame();
    CHECK(names->at(1) == "B");
    rig.frame();

    // A row inserted and described since: refused.
    write("B", "no");
    REQUIRE(c.boolean(rig.pathOf("B"), "org.a11y.atspi.Action", "DoAction", [](dbus::Writer& w) { w.i32(0); }));
    REQUIRE(c.boolean(rig.pathOf("B"), "org.a11y.atspi.Component", "GrabFocus", {}));
    names->insert(0, "0");
    describe();
    rig.frame();
    rig.frame();
    CHECK(names->at(1) == "a");
    CHECK(names->at(2) == "B");
    CHECK(activated.empty());
    CHECK_FALSE(list.current());

    // A change in another view: accepted.
    write("a", "A");
    others->insert(0, "w");
    describe();
    rig.frame();
    CHECK(names->at(1) == "A");
}

TEST_CASE("AT-SPI text: a label's name, and nodes without the interfaces") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    rig.canvas.add<Label>("Hello");
    at(rig.canvas.add<Button>("OK"), 0, 40);
    Client c;
    REQUIRE(c.conn);
    c.dest = rig.busName();
    REQUIRE_FALSE(c.dest.empty());
    nd::forceScreenReaderForTesting(*rig.platform, true);
    rig.frame();
    rig.frame();

    // A Text node with no value serves its name.
    const std::string label = rig.pathWhere(
        [](const AccessInfo& info) { return info.role == AccessRole::Text && info.name == "Hello"; });
    REQUIRE_FALSE(label.empty());
    {
        dbus::Message reply = c.call(label, kText, "GetText", [](dbus::Writer& w) { w.i32(0).i32(-1); });
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        std::string_view text;
        CHECK((r.readString(text) && text == "Hello"));
    }
    // A label has no EditableText, a button neither interface.
    CHECK_FALSE(c.call(label, kEditableText, "SetTextContents", [](dbus::Writer& w) { w.str("x"); }));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownMethod");
    const std::string ok = rig.pathOf("OK");
    REQUIRE_FALSE(ok.empty());
    CHECK_FALSE(c.call(ok, kText, "GetText", [](dbus::Writer& w) { w.i32(0).i32(-1); }));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownMethod");
    CHECK_FALSE(c.call(ok, kEditableText, "SetTextContents", [](dbus::Writer& w) { w.str("x"); }));
    CHECK(c.lastError == "org.freedesktop.DBus.Error.UnknownMethod");
}

TEST_CASE("AT-SPI text signals") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    TextRig t("ab", 2, 2);
    Client& c = t.c;
    REQUIRE(c.conn->addMatch("type='signal',interface='org.a11y.atspi.Event.Object'"));
    t.field.focus();
    t.rig.frame();
    t.rig.frame();

    // Typing "c" at the end: the insert, then the caret.
    t.rig.ctx.queueEvent(t.rig.win.id(), TextInputEvent{"c"});
    const auto textEvent = [](const AtspiEvent& s) {
        return s.member == "TextChanged" || s.member == "TextCaretMoved" || s.member == "TextSelectionChanged";
    };
    const std::optional<AtspiEvent> inserted = waitSignal(t.rig, c, textEvent);
    REQUIRE(inserted);
    CHECK(inserted->member == "TextChanged");
    CHECK(inserted->path == t.path);
    CHECK(inserted->detail == "insert");
    CHECK(inserted->detail1 == 2);
    CHECK(inserted->detail2 == 1);
    CHECK(inserted->text == "c");
    const std::optional<AtspiEvent> caret = waitSignal(t.rig, c, textEvent);
    REQUIRE(caret);
    CHECK(caret->member == "TextCaretMoved");
    CHECK(caret->detail1 == 3);

    // A replaced span is a delete, then an insert, in code points.
    t.field.setText("a\xC3\xA9z");
    const std::optional<AtspiEvent> deleted = waitSignal(t.rig, c, textEvent);
    REQUIRE(deleted);
    CHECK(deleted->member == "TextChanged");
    CHECK(deleted->detail == "delete");
    CHECK(deleted->detail1 == 1);
    CHECK(deleted->detail2 == 2);
    CHECK(deleted->text == "bc");
    const std::optional<AtspiEvent> replaced = waitSignal(t.rig, c, textEvent);
    REQUIRE(replaced);
    CHECK(replaced->detail == "insert");
    CHECK(replaced->detail1 == 1);
    CHECK(replaced->detail2 == 2);
    CHECK(replaced->text == "\xC3\xA9z");

    // A non-empty selection: the caret (bytes 0 to 3 are code points 0 to 2), then the selection.
    t.field.setSelection(0, 3);
    const std::optional<AtspiEvent> moved = waitSignal(t.rig, c, textEvent);
    REQUIRE(moved);
    CHECK(moved->member == "TextCaretMoved");
    CHECK(moved->detail1 == 2);
    const std::optional<AtspiEvent> selected = waitSignal(t.rig, c, textEvent);
    REQUIRE(selected);
    CHECK(selected->member == "TextSelectionChanged");

    // Collapsing it: the selection changed too (only the anchor moved: no caret event).
    t.field.setSelection(3, 3);
    const std::optional<AtspiEvent> collapsed = waitSignal(t.rig, c, textEvent);
    REQUIRE(collapsed);
    CHECK(collapsed->member == "TextSelectionChanged");

    // A field nothing has changed since it appeared: its first edit is reported too (the bridge
    // records a text node as each new snapshot shows it).
    auto& other = at(t.rig.canvas.add<TextField>("old"), 0, 40);
    t.rig.frame();
    t.rig.frame();
    const std::string otherPath = t.rig.pathWhere([](const AccessInfo& info) { return info.value == "old"; });
    REQUIRE_FALSE(otherPath.empty());
    other.setText("older");
    const std::optional<AtspiEvent> first = waitSignal(
        t.rig, c, [&otherPath](const AtspiEvent& s) { return s.member == "TextChanged" && s.path == otherPath; });
    REQUIRE(first);
    CHECK(first->detail == "insert");
    CHECK(first->detail1 == 3);
    CHECK(first->text == "er");
}

}  // TEST_SUITE

#endif
