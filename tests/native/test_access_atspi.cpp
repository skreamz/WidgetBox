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
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/widgets.hpp>

#if defined(WB_HAVE_ATSPI_CONSTANTS)
#include <atspi/atspi-constants.h>
#endif

#include "access_atspi.hpp"
#include "access_map_desktop.hpp"
#include "dbus_loader.hpp"
#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;
namespace dbus = wb::native::detail::dbus;

#if defined(WB_HAVE_ATSPI_CONSTANTS)
// The values access_atspi.cpp writes out.
static_assert(ATSPI_ROLE_APPLICATION == 75);
static_assert(ATSPI_LAYER_WIDGET == 3);
static_assert(ATSPI_COORD_TYPE_WINDOW == 1 && ATSPI_COORD_TYPE_PARENT == 2);
#endif

namespace {

constexpr const char* kAppPath = "/org/a11y/atspi/accessible/root";
constexpr const char* kAccessible = "org.a11y.atspi.Accessible";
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
        AccessTree* tree = ctx.accessibilityTree();
        const AccessNode* root = tree ? tree->root(win.id()) : nullptr;
        std::vector<const AccessNode*> pending;
        if (root) pending.push_back(root);
        while (!pending.empty()) {
            const AccessNode* n = pending.back();
            pending.pop_back();
            if (n->info.name == name) return nd::atspiPathForTesting(*platform, win.id(), n->id);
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
};

// A signal the client received: its member and the (detail, detail1) of the AT-SPI event.
struct AtspiEvent {
    std::string member, path, detail, text;
    std::int32_t detail1 = 0;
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
                     {}, {}, 0};
            dbus::Reader r(m.get());
            std::string_view detail;
            std::int32_t d2 = 0;
            if (r.readString(detail)) s.detail = detail;
            r.readI32(s.detail1);
            r.readI32(d2);
            if (r.enterVariant()) {
                std::string_view text;
                if (r.readString(text)) s.text = text;
                r.leave();
            }
            if (want(s)) return s;
        }
        waitTurn(c.conn->fd());
    }
    return std::nullopt;
}

}  // namespace

TEST_SUITE("dbus") {

TEST_CASE("AT-SPI: a client walks the dialog") {
    if (!haveBus()) return;
    AtspiBusGuard guard(dbus::sessionAddress());
    Rig rig;
    auto& ok = rig.canvas.add<Button>("OK");
    int clicks = 0;
    ok.onClick([&] { ++clicks; });
    at(rig.canvas.add<Checkbox>("Loud"), 0, 40);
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
    {
        dbus::Message reply = c.call(okPath, kAccessible, "GetState");
        REQUIRE(reply);
        dbus::Reader r(reply.get());
        REQUIRE(r.enterArray());
        std::uint32_t low = 0;
        REQUIRE(r.readU32(low));
        CHECK((low & (1u << nd::atspi_state::kEnabled)) != 0u);
        CHECK((low & (1u << nd::atspi_state::kShowing)) != 0u);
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
}

TEST_CASE("AT-SPI: org.a11y.Status turns the reader on and off") {
    if (!haveBus()) return;
    AtspiBusGuard guard("");  // the a11y bus comes from org.a11y.Bus.GetAddress
    const dbus::Api* a = dbus::api();
    // A fake org.a11y.Bus on the private session: IsEnabled and ScreenReaderEnabled true, and the
    // session itself as the a11y bus's address. The test's loop answers it between frames.
    auto fake = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(fake);
    REQUIRE(fake->requestName("org.a11y.Bus") == dbus::kRequestNamePrimaryOwner);
    bool enabled = true;
    int addressCalls = 0;
    const auto writeStatus = [&enabled](dbus::Writer& w, std::string_view only) {
        for (const char* key : {"IsEnabled", "ScreenReaderEnabled"}) {
            if (!only.empty() && only != key) continue;
            w.beginDict().str(key).beginVariant("b").boolean(enabled).end().end();
        }
    };
    const auto answerFake = [&] {
        while (dbus::Message m = fake->pop()) {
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
                    writeStatus(w, {});
                    w.end();
                } else if (member == "Get" && r.readString(iface) && r.readString(name)) {
                    w.beginVariant("b").boolean(enabled).end();
                }
            }
            fake->send(reply.get());
        }
        fake->flush();
    };

    Rig rig;
    rig.canvas.add<Button>("OK");
    for (int i = 0; i < kTurns && !rig.ctx.screenReaderActive(); ++i) {
        answerFake();
        rig.frame();
        if (!rig.ctx.screenReaderActive()) waitTurn(fake->fd());
    }
    CHECK(rig.ctx.screenReaderActive());
    CHECK(addressCalls == 1);
    // On the a11y bus (the address GetAddress gave): registered there.
    std::string name;
    for (int i = 0; i < kTurns && name.empty(); ++i) {
        name = nd::atspiBusNameForTesting(*rig.platform);
        if (name.empty()) waitTurn();
    }
    CHECK_FALSE(name.empty());

    // Both flags turn false: the reader goes.
    enabled = false;
    dbus::Message changed(a->message_new_signal("/org/a11y/bus", "org.freedesktop.DBus.Properties",
                                                "PropertiesChanged"));
    REQUIRE(changed);
    {
        dbus::Writer w(changed.get());
        w.str("org.a11y.Status").beginArray("{sv}");
        writeStatus(w, {});
        w.end().beginArray("s").end();
    }
    REQUIRE(fake->send(changed.get()));
    fake->flush();
    for (int i = 0; i < kTurns && rig.ctx.screenReaderActive(); ++i) {
        answerFake();
        rig.frame();
        if (rig.ctx.screenReaderActive()) waitTurn(fake->fd());
    }
    CHECK_FALSE(rig.ctx.screenReaderActive());
}

}  // TEST_SUITE

#endif
