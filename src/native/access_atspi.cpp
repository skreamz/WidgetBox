// The Linux AT-SPI bridge (Layer 4f): a SnapshotAccessOut ({dropLiveAnnouncements = false}) that
// serves AT-SPI's objects for its snapshots on the accessibility bus, over the runtime-loaded libdbus
// (dbus_loader.hpp). Linux only (not Android).
//
// One thread per Platform, started by the constructor when libdbus loads and AT_SPI_BUS_ADDRESS or
// a session bus address is set (both read once, there); otherwise there is no thread and no reader.
// The thread:
//   1. connects to the session bus, when there is one (its Hello bounded at 5 s:
//      dbus::Connection::open);
//   2. adds a match for org.a11y.Bus's PropertiesChanged on /org/a11y/bus, then reads
//      org.a11y.Status IsEnabled and ScreenReaderEnabled (Properties.GetAll);
//   3. while IsEnabled || ScreenReaderEnabled, or whenever AT_SPI_BUS_ADDRESS is set, connects to
//      the a11y bus (AT_SPI_BUS_ADDRESS, else org.a11y.Bus.GetAddress) and stays connected;
//   4. embeds the application with the registry (Socket.Embed, a blocking call bounded at 5 s;
//      without a registry the parent is ("", /org/a11y/atspi/null));
//   5. posts ScreenReaderEnabled when it is true. Never an initial false (Ruling CI-mac-reader:
//      Shared would report it as a change and override the host's state); false is posted only
//      when the flag turns from true to false;
//   6. blocks in poll() on its connections' sockets and an eventfd, with no timeout. The eventfd
//      wakes it for the signals the notify hook queues and for shutdown. After each wake it
//      answers every queued call, emits the queued signals and flushes (a blocking write of the
//      outgoing queue, so a large queue never waits on a POLLOUT nobody polls), and does it again
//      while a flush or blocking call left messages in libdbus's queue (poll() cannot see those).
//      A poll() that fails for any reason but EINTR ends the bus side, as shutdown does.
// Shutdown (the destructor) writes the eventfd; the thread unembeds (Socket.Unembed, no reply
// awaited), closes its connections and is joined. It waits for at most the one blocking bus call
// in progress (each is bounded at 5 s), or indefinitely on a peer that stops reading while the
// thread flushes to it. A connection's local Disconnected (or a hangup
// libdbus reports none for) drops that side only: the process never exits.
//
// Objects. The application is /org/a11y/atspi/accessible/root (role application; named by the
// first window's root). Its children are the windows' roots, in WindowId order (std::map's, as
// SnapshotAccessOut::windows() gives them): the attached windows and those with a published
// snapshot. Window w's node of virtual id v (its AccessIdMap's) is /org/widgetbox/a11y/<w>/<v>.
// Virtual ids are never 0, so /org/widgetbox/a11y/<w>/0 stands for the window's root, whatever it
// is: before the window's first snapshot (no reader yet) the application lists that path, which
// answers as an empty window (the first query answers with the root only); once a snapshot is
// published the application lists the root's own path and /0 answers as the root.
// A reference is (our unique name, path). Any method call on a node path marks the reader
// query-active once (postScreenReader(true)); calls on the application do not.
//
// Interfaces: Accessible, Application (the application only), Component, Action, Value, Text and
// EditableText (access_atspi_text.cpp; only on a node whose GetInterfaces lists them), each read
// from the latest snapshot (SnapshotAccessOut::snapshot). An unknown path answers
// org.freedesktop.DBus.Error.UnknownObject, an unknown method UnknownMethod;
// org.freedesktop.DBus.Peer's Ping and GetMachineId are answered on both buses. Actions are posted
// through Shared (postAccessAction) and applied by the host's next poll(). Ruling: coordinates are
// the window's pixels for both the window and the screen coordinate types: the window's screen
// origin needs X11 calls, and Wayland has none. The parent type is relative to the parent's rect.
//
// Texts of its own: GetLocalizedRoleName, an action's GetLocalizedName and the max length at the
// end of a field's Description are in the language of the snapshot's strings, and Locale and
// GetLocale name it (atspiLocale). GetRoleName, GetName and GetActions keep AT-SPI's own names,
// which clients compare. A new language comes as a TreeChanged of each window's root, so as a
// ChildrenChanged.
//
// Signals come from the notify hook on the host thread: each flush's events, with the snapshot
// published for their window, are queued for the thread (only while it is on the a11y bus), which
// emits them after the eventfd wake, in org.a11y.atspi.Event's (siiva{sv}) form. A NodeChanged
// sends only what changed against the window's snapshot before (PropertyChange accessible-role, which
// a client that keeps roles needs to drop the old one, as libatspi does by default, and
// accessible-name; AttributesChanged level, a heading's, empty without one; StateChanged checked,
// indeterminate, expanded, selected, invalid-entry); a ValueChanged, PropertyChange
// accessible-value (AccessInfo::value; a row's edit text is not sent); a ScreenChanged, StateChanged
// modal on the root, on while a node is modal. A new snapshot sends StateChanged editable for the
// nodes in which that differs from the one before.
//
// Text signals. The thread keeps, per window and node, the text and selection (code points) it
// last reported of each node of a text role (atspi_text::isTextRole). It seeds them from each new
// snapshot (a node first seen is recorded as it is, so its first edit is reported), drops a node
// the snapshot no longer has, and forgets everything when the reader turns off or the bridge
// leaves the a11y bus. A NodeChanged or ValueChanged of such a node whose text differs sends
// TextChanged: "delete" then "insert" of the span between the common prefix and suffix
// (atspi_text::textChange; detail1 the offset, detail2 the length, the text). One whose selection
// moved sends TextCaretMoved (the caret's offset) when the caret moved, and TextSelectionChanged
// when the selection is or was non-empty. Typing arrives as a NodeChanged with the value and the
// selection changed (Ruling T5-textchanged).
#include "access_atspi.hpp"

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/strings.hpp>

#include "access_atspi_text.hpp"
#include "access_map.hpp"
#include "access_map_desktop.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "access_text.hpp"
#include "dbus_loader.hpp"
#include "native_detail.hpp"

namespace wb::native::detail {
namespace {

constexpr std::string_view kAppPath = "/org/a11y/atspi/accessible/root";
constexpr std::string_view kNullPath = "/org/a11y/atspi/null";
constexpr std::string_view kNodePrefix = "/org/widgetbox/a11y/";

constexpr const char* kIfAccessible = "org.a11y.atspi.Accessible";
constexpr const char* kIfApplication = "org.a11y.atspi.Application";
constexpr const char* kIfComponent = "org.a11y.atspi.Component";
constexpr const char* kIfAction = "org.a11y.atspi.Action";
constexpr const char* kIfValue = "org.a11y.atspi.Value";
constexpr const char* kIfEventObject = "org.a11y.atspi.Event.Object";
constexpr const char* kIfEventWindow = "org.a11y.atspi.Event.Window";
constexpr const char* kIfProperties = "org.freedesktop.DBus.Properties";
constexpr const char* kIfPeer = "org.freedesktop.DBus.Peer";
constexpr const char* kIfLocal = "org.freedesktop.DBus.Local";

constexpr const char* kErrUnknownObject = "org.freedesktop.DBus.Error.UnknownObject";
constexpr const char* kErrUnknownMethod = "org.freedesktop.DBus.Error.UnknownMethod";
constexpr const char* kErrUnknownProperty = "org.freedesktop.DBus.Error.UnknownProperty";
constexpr const char* kErrInvalidArgs = "org.freedesktop.DBus.Error.InvalidArgs";
constexpr const char* kErrReadOnly = "org.freedesktop.DBus.Error.PropertyReadOnly";
constexpr const char* kErrNotSupported = "org.freedesktop.DBus.Error.NotSupported";

// org.a11y.Bus on the session bus: the a11y bus's address and its status.
constexpr const char* kA11yBusName = "org.a11y.Bus";
constexpr const char* kA11yBusPath = "/org/a11y/bus";
constexpr const char* kStatusInterface = "org.a11y.Status";
constexpr const char* kStatusMatch =
    "type='signal',sender='org.a11y.Bus',path='/org/a11y/bus',interface='org.freedesktop.DBus.Properties',"
    "member='PropertiesChanged'";
// The registry the application embeds itself with.
constexpr const char* kRegistryName = "org.a11y.atspi.Registry";
constexpr const char* kSocketInterface = "org.a11y.atspi.Socket";
// The bridge's own blocking calls (the status, the address, Embed): bounded, never waited on forever.
constexpr int kCallTimeoutMs = 5000;

// atspi-constants.h's values (test_access_atspi.cpp checks them against it when installed).
constexpr std::uint32_t kRoleApplication = 75;    // ATSPI_ROLE_APPLICATION
constexpr std::uint32_t kLayerWidget = 3;         // ATSPI_LAYER_WIDGET
constexpr std::uint32_t kRelationLabelledBy = 2;  // ATSPI_RELATION_LABELLED_BY
constexpr std::uint32_t kCoordParent = 2;         // ATSPI_COORD_TYPE_PARENT
constexpr std::uint32_t kLocaleMessages = 0;      // ATSPI_LOCALE_TYPE_MESSAGES

std::string nodePath(WindowId w, int v) {
    std::string p(kNodePrefix);
    p += std::to_string(static_cast<std::uint32_t>(w));
    p += '/';
    p += std::to_string(v);
    return p;
}

template <class T>
bool parseNumber(std::string_view s, T& out) {
    if (s.empty()) return false;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && end == s.data() + s.size();
}

// /org/widgetbox/a11y/<w>/<v> with v >= 0.
bool parseNodePath(std::string_view p, WindowId& w, int& v) {
    if (!p.starts_with(kNodePrefix)) return false;
    p.remove_prefix(kNodePrefix.size());
    const std::size_t slash = p.find('/');
    if (slash == std::string_view::npos) return false;
    std::uint32_t window = 0;
    int id = 0;
    if (!parseNumber(p.substr(0, slash), window) || !parseNumber(p.substr(slash + 1), id) || id < 0) return false;
    w = static_cast<WindowId>(window);
    v = id;
    return true;
}

bool emptyRect(const std::array<int, 4>& r) { return r[0] >= r[2] || r[1] >= r[3]; }

std::string_view sv(const char* s) { return s ? std::string_view(s) : std::string_view(); }

bool listsInterface(const AccessInfo& info, std::string_view iface) {
    const std::vector<std::string_view> all = atspiInterfaces(info);
    return std::find(all.begin(), all.end(), iface) != all.end();
}

// The object a call addresses.
struct Target {
    bool app = false;
    WindowId window{};
    std::shared_ptr<const AccessSnapshot> snap;
    // The node; null for the application, and for a window's /0 before it has a root.
    const AccessSnapshotNode* node = nullptr;
};

class AtspiAccessOut;

// The live outs by their Shared: how the test hooks find a Platform's.
std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}
std::map<const Shared*, AtspiAccessOut*>& registry() {
    static std::map<const Shared*, AtspiAccessOut*> r;
    return r;
}

class AtspiAccessOut final : public SnapshotAccessOut {
public:
    explicit AtspiAccessOut(std::shared_ptr<Shared> shared)
        : SnapshotAccessOut(SnapshotOptions{.dropLiveAnnouncements = false}), shared_(std::move(shared)) {
        start();
        // Registered last, once nothing above can throw (the test hooks find the out through it).
        std::lock_guard lock(registryMutex());
        registry()[shared_.get()] = this;
    }
    ~AtspiAccessOut() override {
        {
            std::lock_guard lock(registryMutex());
            const auto it = registry().find(shared_.get());
            if (it != registry().end() && it->second == this) registry().erase(it);
        }
        if (thread_.joinable()) {
            stop_.store(true);
            wake();
            thread_.join();
        }
        if (wakeFd_ >= 0) ::close(wakeFd_);
    }
    AtspiAccessOut(const AtspiAccessOut&) = delete;
    AtspiAccessOut& operator=(const AtspiAccessOut&) = delete;

    void attach(WindowId id, const NativeWindow&) override {
        std::lock_guard lock(stateMutex_);
        attached_.insert(id);
    }
    void detach(WindowId id) override {
        {
            std::lock_guard lock(stateMutex_);
            attached_.erase(id);
        }
        SnapshotAccessOut::detach(id);
    }

    // Any thread.
    std::string busName() const {
        std::lock_guard lock(stateMutex_);
        return busName_;
    }
    // Host thread (reads the published snapshot).
    std::string pathOf(WindowId w, AccessNodeId id) const {
        const std::shared_ptr<const AccessSnapshot> snap = snapshot(w);
        if (!snap) return {};
        for (const AccessSnapshotNode& n : snap->nodes)
            if (n.node == id) return nodePath(w, n.id);
        return {};
    }

private:
    struct Pending {
        SnapshotEvent event;
        std::shared_ptr<const AccessSnapshot> snap;  // the window's, as the flush published it
    };
    struct FocusAt {
        WindowId window{};
        int id = -1;
        bool operator==(const FocusAt&) const = default;
    };

    // ---- Any thread ----

    void wake() const {
        const std::uint64_t one = 1;
        const ssize_t written = ::write(wakeFd_, &one, sizeof one);
        (void)written;  // a full counter already wakes the thread
    }

    // ---- The host thread ----

    // The notify hook: hands the flush's events to the thread, while it is on the a11y bus.
    void queueEvents() {
        std::vector<SnapshotEvent> events = takeEvents();
        if (events.empty()) return;
        std::vector<Pending> batch;
        batch.reserve(events.size());
        std::map<WindowId, std::shared_ptr<const AccessSnapshot>> snaps;
        for (SnapshotEvent& e : events) {
            auto [it, fresh] = snaps.try_emplace(e.window);
            if (fresh) it->second = snapshot(e.window);
            batch.push_back({std::move(e), it->second});
        }
        {
            std::lock_guard lock(stateMutex_);
            if (!serving_) return;
            for (Pending& p : batch) pending_.push_back(std::move(p));
        }
        wake();
    }

    // Starts the thread when libdbus loads and a bus address is set. A thread that cannot start
    // (std::thread throws) leaves no thread, no notify hook and no reader.
    void start() {
        if (!dbus::api()) return;
        const char* fixed = std::getenv("AT_SPI_BUS_ADDRESS");
        std::string a11yAddress = fixed ? fixed : "";
        std::string sessionAddress = dbus::sessionAddress();
        if (a11yAddress.empty() && sessionAddress.empty()) return;
        wakeFd_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (wakeFd_ < 0) return;
        setNotify([this] { queueEvents(); });
        try {
            thread_ = std::thread([this, fixedAddress = std::move(a11yAddress), session = std::move(sessionAddress)] {
                run(fixedAddress, session);
            });
        } catch (const std::system_error&) {
            setNotify({});
            ::close(wakeFd_);
            wakeFd_ = -1;
        }
    }

    // ---- The bridge thread ----

    void run(const std::string& fixedAddress, const std::string& sessionAddress) {
        api_ = dbus::api();
        fixedAddress_ = fixedAddress;
        // Each blocking call below is bounded at 5 s (dbus::kBusCallTimeoutMs, kCallTimeoutMs), and
        // shutdown is checked between them, so it waits for one call at most.
        if (!sessionAddress.empty()) session_ = dbus::Connection::open(sessionAddress);
        if (session_ && !stop_.load()) {
            // The match first, so no change between the read and the match is missed.
            session_->addMatch(kStatusMatch);
            if (!stop_.load()) readStatus();
        }
        if (!stop_.load() && (!fixedAddress_.empty() || statusEnabled_ || readerFlag_)) connectA11y();
        if (readerFlag_) {
            asked_ = true;
            shared_->postScreenReader(true);
        }
        const dbus::Connection* sessionHup = nullptr;
        const dbus::Connection* a11yHup = nullptr;
        for (;;) {
            serve();
            // A hangup libdbus queued no Disconnected for: that side goes anyway (no busy loop).
            if (sessionHup && session_.get() == sessionHup) session_.reset();
            if (a11yHup && a11y_.get() == a11yHup) closeA11y();
            if (stop_.load()) break;
            pollfd fds[3];
            nfds_t count = 0;
            fds[count++] = {wakeFd_, POLLIN, 0};
            int sessionAt = -1, a11yAt = -1;
            if (session_ && session_->fd() >= 0) {
                sessionAt = static_cast<int>(count);
                fds[count++] = {session_->fd(), POLLIN, 0};
            }
            if (a11y_ && a11y_->fd() >= 0) {
                a11yAt = static_cast<int>(count);
                fds[count++] = {a11y_->fd(), POLLIN, 0};
            }
            sessionHup = nullptr;
            a11yHup = nullptr;
            if (::poll(fds, count, -1) < 0) {
                if (errno == EINTR) continue;
                break;  // poll cannot wait (EINVAL, ENOMEM): the bus side ends, as at shutdown
            }
            if (fds[0].revents & POLLIN) {
                std::uint64_t counter = 0;
                const ssize_t got = ::read(wakeFd_, &counter, sizeof counter);
                (void)got;
            }
            constexpr short kHangup = POLLHUP | POLLERR | POLLNVAL;
            if (sessionAt >= 0 && (fds[sessionAt].revents & kHangup)) sessionHup = session_.get();
            if (a11yAt >= 0 && (fds[a11yAt].revents & kHangup)) a11yHup = a11y_.get();
        }
        if (a11y_ && embedded_) {
            dbus::Message m(api_->message_new_method_call(kRegistryName, std::string(kAppPath).c_str(),
                                                          kSocketInterface, "Unembed"));
            if (m) {
                {
                    dbus::Writer w(m.get());
                    writeRef(w, kAppPath);
                }
                api_->message_set_no_reply(m.get(), 1);
                a11y_->send(m.get());
                a11y_->flush();
            }
        }
        closeA11y();
        session_.reset();
    }

    // Answers every queued call and signal of both connections, emits the queued events, flushes.
    // Again while either connection's queue holds a message: flush (and the blocking calls)
    // can read incoming messages off the socket into libdbus's queue, which poll() then never
    // reports, so they would wait for an unrelated wake.
    void serve() {
        do {
            while (session_) {
                dbus::Message m = session_->pop();
                if (!m) break;
                onSession(m.get());
            }
            while (a11y_) {
                dbus::Message m = a11y_->pop();
                if (!m) break;
                onA11y(m.get());
            }
            emitPending();
            if (a11y_) a11y_->flush();
            if (session_) session_->flush();
        } while ((session_ && session_->hasQueued()) || (a11y_ && a11y_->hasQueued()));
    }

    bool isDisconnected(DBusMessage* m) const {
        return api_->message_get_type(m) == dbus::kMessageSignal && sv(api_->message_get_interface(m)) == kIfLocal &&
               sv(api_->message_get_member(m)) == "Disconnected";
    }

    void onSession(DBusMessage* m) {
        if (isDisconnected(m)) {
            session_.reset();
            return;
        }
        const int type = api_->message_get_type(m);
        if (type == dbus::kMessageMethodCall) {
            // Nothing is served on the session bus but the Peer interface.
            if (sv(api_->message_get_interface(m)) == kIfPeer)
                answerPeer(*session_, m);
            else
                replyError(*session_, m, kErrUnknownObject);
            return;
        }
        if (type != dbus::kMessageSignal || sv(api_->message_get_path(m)) != kA11yBusPath ||
            sv(api_->message_get_member(m)) != "PropertiesChanged")
            return;
        dbus::Reader r(m);
        std::string_view iface;
        if (!r.readString(iface) || iface != kStatusInterface) return;
        const bool wasReader = readerFlag_;
        readStatusDict(r);
        if ((statusEnabled_ || readerFlag_) && !a11y_) connectA11y();
        if (readerFlag_ && !wasReader) {
            asked_ = true;
            shared_->postScreenReader(true);
        } else if (!readerFlag_ && wasReader) {
            asked_ = false;
            textSeen_.clear();  // the next reader starts from the tree it is given
            shared_->postScreenReader(false);
        }
    }

    // org.a11y.Status's IsEnabled and ScreenReaderEnabled, from an a{sv}.
    void readStatusDict(dbus::Reader& r) {
        if (!r.enterArray()) return;
        while (!r.atEnd()) {
            std::string_view key;
            if (!r.enterStruct()) break;
            if (r.readString(key) && r.enterVariant()) {
                bool on = false;
                if (r.readBool(on)) {
                    if (key == "IsEnabled") statusEnabled_ = on;
                    if (key == "ScreenReaderEnabled") readerFlag_ = on;
                }
                r.leave();
            }
            r.leave();
        }
        r.leave();
    }

    void readStatus() {
        dbus::Message call(api_->message_new_method_call(kA11yBusName, kA11yBusPath, kIfProperties, "GetAll"));
        if (!call) return;
        dbus::Writer(call.get()).str(kStatusInterface);
        dbus::Message reply = session_->call(call.get(), kCallTimeoutMs);
        if (!reply) return;
        dbus::Reader r(reply.get());
        readStatusDict(r);
    }

    std::string a11yBusAddress() {
        if (!fixedAddress_.empty()) return fixedAddress_;
        if (!session_) return {};
        dbus::Message call(api_->message_new_method_call(kA11yBusName, kA11yBusPath, kA11yBusName, "GetAddress"));
        if (!call) return {};
        dbus::Message reply = session_->call(call.get(), kCallTimeoutMs);
        if (!reply) return {};
        dbus::Reader r(reply.get());
        std::string_view address;
        return r.readString(address) ? std::string(address) : std::string();
    }

    void connectA11y() {
        const std::string address = a11yBusAddress();
        if (address.empty() || stop_.load()) return;
        a11y_ = dbus::Connection::open(address);
        if (!a11y_ || stop_.load()) return;
        uniqueName_ = std::string(a11y_->uniqueName());
        // What a client can read from here on, so that the first change has something to compare with
        // where a tree was published before (another source told the host of a reader).
        for (const WindowId w : windows()) {
            current_[w] = snapshot(w);
            seedText(w, current_[w].get());
        }
        {
            std::lock_guard lock(stateMutex_);
            busName_ = uniqueName_;
            serving_ = true;
        }
        embed();
    }

    void embed() {
        parentName_.clear();
        parentPath_ = kNullPath;
        dbus::Message call(
            api_->message_new_method_call(kRegistryName, std::string(kAppPath).c_str(), kSocketInterface, "Embed"));
        if (!call) return;
        {
            dbus::Writer w(call.get());
            writeRef(w, kAppPath);
        }
        dbus::Message reply = a11y_->call(call.get(), kCallTimeoutMs);
        if (!reply) return;  // no registry: the null parent
        embedded_ = true;
        dbus::Reader r(reply.get());
        std::string_view name, path;
        if (r.enterStruct() && r.readString(name) && r.readObjectPath(path)) {
            parentName_ = name;
            parentPath_ = path;
        }
    }

    // Leaves the a11y bus (its Disconnected, a hangup, or shutdown): no more serving or signals.
    void closeA11y() {
        {
            std::lock_guard lock(stateMutex_);
            serving_ = false;
            busName_.clear();
            pending_.clear();
        }
        a11y_.reset();
        uniqueName_.clear();
        embedded_ = false;
        focus_.reset();
        current_.clear();
        previous_.clear();
        textSeen_.clear();
    }

    void activate() {
        if (asked_) return;
        asked_ = true;
        shared_->postScreenReader(true);
    }

    // ---- Replies ----

    void replyEmpty(dbus::Connection& c, DBusMessage* call) {
        dbus::Message reply(api_->message_new_method_return(call));
        if (reply) c.send(reply.get());
    }
    void replyError(dbus::Connection& c, DBusMessage* call, const char* name) {
        dbus::Message reply(api_->message_new_error(call, name, name));
        if (reply) c.send(reply.get());
    }

    // org.freedesktop.DBus.Peer, the same on both buses: Ping, GetMachineId (UnknownMethod when
    // libdbus knows no machine id), and UnknownMethod for any other member.
    void answerPeer(dbus::Connection& c, DBusMessage* call) {
        const std::string_view member = sv(api_->message_get_member(call));
        if (member == "Ping") {
            replyEmpty(c, call);
            return;
        }
        if (member == "GetMachineId") {
            if (machineId_.empty()) machineId_ = dbus::localMachineId();
            if (!machineId_.empty()) {
                dbus::Message reply(api_->message_new_method_return(call));
                if (!reply) return;
                dbus::Writer(reply.get()).str(machineId_);
                c.send(reply.get());
                return;
            }
        }
        replyError(c, call, kErrUnknownMethod);
    }

    void writeRef(dbus::Writer& w, std::string_view path) const { w.beginStruct().str(uniqueName_).path(path).end(); }
    void writeNullRef(dbus::Writer& w) const { w.beginStruct().str("").path(kNullPath).end(); }

    // ---- Objects ----

    // The application's children: the attached windows and those with a snapshot, in WindowId order.
    std::vector<WindowId> appWindows() const {
        const std::vector<WindowId> published = windows();
        std::set<WindowId> all(published.begin(), published.end());
        {
            std::lock_guard lock(stateMutex_);
            all.insert(attached_.begin(), attached_.end());
        }
        return {all.begin(), all.end()};
    }
    bool isAttached(WindowId w) const {
        std::lock_guard lock(stateMutex_);
        return attached_.contains(w);
    }
    std::string rootPath(WindowId w) const {
        const std::shared_ptr<const AccessSnapshot> snap = snapshot(w);
        return nodePath(w, snap && !snap->nodes.empty() ? snap->nodes.front().id : 0);
    }

    std::optional<Target> resolve(std::string_view path) const {
        if (path == kAppPath) return Target{.app = true, .window = {}, .snap = nullptr, .node = nullptr};
        WindowId w{};
        int v = 0;
        if (!parseNodePath(path, w, v)) return std::nullopt;
        Target t{.app = false, .window = w, .snap = snapshot(w), .node = nullptr};
        if (v == 0) {
            if (t.snap && !t.snap->nodes.empty())
                t.node = &t.snap->nodes.front();
            else if (!t.snap && !isAttached(w))
                return std::nullopt;
            return t;
        }
        t.node = t.snap ? t.snap->find(v) : nullptr;
        if (!t.node) return std::nullopt;
        return t;
    }

    std::string pathOfNode(const Target& t, int v) const { return nodePath(t.window, v); }
    std::string selfPath(const Target& t) const {
        if (t.app) return std::string(kAppPath);
        return nodePath(t.window, t.node ? t.node->id : 0);
    }
    void writeParent(dbus::Writer& w, const Target& t) const {
        if (t.app) {
            w.beginStruct().str(parentName_).path(parentPath_).end();
        } else if (!t.node || t.node->parent == kAndroidHostViewId) {
            writeRef(w, kAppPath);
        } else {
            writeRef(w, pathOfNode(t, t.node->parent));
        }
    }
    std::vector<std::string> childPaths(const Target& t) const {
        std::vector<std::string> out;
        if (t.app) {
            for (const WindowId w : appWindows()) out.push_back(rootPath(w));
        } else if (t.node) {
            for (const int c : t.node->children) out.push_back(pathOfNode(t, c));
        }
        return out;
    }
    int indexInParent(const Target& t) const {
        if (t.app) return -1;
        if (!t.node || t.node->parent == kAndroidHostViewId) {
            const std::vector<WindowId> all = appWindows();
            const auto it = std::find(all.begin(), all.end(), t.window);
            return it == all.end() ? -1 : static_cast<int>(it - all.begin());
        }
        const AccessSnapshotNode* parent = t.snap->find(t.node->parent);
        if (!parent) return -1;
        const auto it = std::find(parent->children.begin(), parent->children.end(), t.node->id);
        return it == parent->children.end() ? -1 : static_cast<int>(it - parent->children.begin());
    }
    std::string appName() const {
        const std::vector<WindowId> all = appWindows();
        if (all.empty()) return {};
        const std::shared_ptr<const AccessSnapshot> snap = snapshot(all.front());
        return snap && !snap->nodes.empty() ? snap->nodes.front().info.name : std::string();
    }
    // The texts an answer about t is in: its window's snapshot's; for the application, or a window
    // without one, the first snapshot's, else English.
    std::shared_ptr<const Strings> stringsOf(const Target& t) const {
        if (t.snap) return t.snap->strings;
        const std::vector<WindowId> published = windows();
        for (const WindowId w : published)
            if (const std::shared_ptr<const AccessSnapshot> snap = snapshot(w)) return snap->strings;
        return englishTable();
    }
    // A window before its root (/0 with no node) answers as an empty window.
    static AccessInfo infoOf(const Target& t) {
        if (t.node) return t.node->info;
        AccessInfo info;
        info.role = AccessRole::Window;
        return info;
    }

    // ---- Properties ----

    std::vector<std::string_view> propertyNames(const Target& t, std::string_view iface) const {
        if (iface == kIfAccessible) return {"Name", "Description", "Parent", "ChildCount", "Locale", "AccessibleId"};
        if (t.app) {
            if (iface == kIfApplication) return {"ToolkitName", "Version", "AtspiVersion", "Id"};
            return {};
        }
        if (iface == kIfAction) return {"NActions"};
        if (iface == kIfValue && t.node && t.node->info.range)
            return {"MinimumValue", "MaximumValue", "CurrentValue", "MinimumIncrement", "Text"};
        if (iface == atspi_text::kIfText && t.node && listsInterface(t.node->info, iface))
            return atspi_text::textPropertyNames();
        return {};
    }
    // Writes the property's variant; the name is one propertyNames lists.
    void writeProperty(dbus::Writer& w, const Target& t, std::string_view iface, std::string_view name) const {
        const auto text = [&w](std::string_view s) { w.beginVariant("s").str(s).end(); };
        const auto number = [&w](double d) { w.beginVariant("d").dbl(d).end(); };
        if (iface == kIfAccessible) {
            if (name == "Name") text(t.app ? appName() : infoOf(t).name);
            else if (name == "Description") text(t.app ? std::string() : descriptionText(infoOf(t), *stringsOf(t)));
            else if (name == "Parent") {
                w.beginVariant("(so)");
                writeParent(w, t);
                w.end();
            } else if (name == "ChildCount") w.beginVariant("i").i32(static_cast<std::int32_t>(childPaths(t).size())).end();
            else if (name == "Locale") text(atspiLocale(stringsOf(t)->language()));
            else if (name == "AccessibleId") text(t.node ? "wb-" + std::to_string(t.node->id) : std::string());
            return;
        }
        if (iface == kIfApplication) {
            if (name == "ToolkitName") text("WidgetBox");
            else if (name == "Version") text("4f");
            else if (name == "AtspiVersion") text("2.1");
            else if (name == "Id") w.beginVariant("i").i32(appId_).end();
            return;
        }
        if (iface == kIfAction) {
            w.beginVariant("i").i32(static_cast<std::int32_t>(atspiActions(infoOf(t).actions).size())).end();
            return;
        }
        if (iface == atspi_text::kIfText) {
            atspi_text::writeTextProperty(w, t.node->info, name);
            return;
        }
        if (iface == kIfValue) {
            const AccessInfo& info = t.node->info;
            const AccessRange r = floatSafeRange(*info.range);
            if (name == "MinimumValue") number(r.min);
            else if (name == "MaximumValue") number(r.max);
            else if (name == "CurrentValue") number(r.now);
            else if (name == "MinimumIncrement") number(r.step);
            else if (name == "Text") text(iosValueText(info, *stringsOf(t)));
        }
    }
    // Properties.Get, GetAll and Set. Returns an error name, or null with `w` filled.
    const char* properties(DBusMessage* call, const Target& t, std::string_view member, dbus::Writer& w) {
        dbus::Reader r(call);
        std::string_view iface, name;
        if (member == "GetAll") {
            if (!r.readString(iface)) return kErrInvalidArgs;
            w.beginArray("{sv}");
            for (const std::string_view n : propertyNames(t, iface)) {
                w.beginDict().str(n);
                writeProperty(w, t, iface, n);
                w.end();
            }
            w.end();
            return nullptr;
        }
        if (!r.readString(iface) || !r.readString(name)) return kErrInvalidArgs;
        const std::vector<std::string_view> names = propertyNames(t, iface);
        if (std::find(names.begin(), names.end(), name) == names.end()) return kErrUnknownProperty;
        if (member == "Get") {
            writeProperty(w, t, iface, name);
            return nullptr;
        }
        if (member != "Set") return kErrUnknownMethod;
        if (!r.enterVariant()) return kErrInvalidArgs;
        if (iface == kIfApplication && name == "Id") {
            std::int32_t id = 0;
            if (!r.readI32(id)) return kErrInvalidArgs;
            appId_ = id;
            return nullptr;
        }
        if (iface == kIfValue && name == "CurrentValue") {
            double target = 0;
            if (!r.readDouble(target)) return kErrInvalidArgs;
            return setValue(t, target);
        }
        return kErrReadOnly;
    }
    // No SetValue action: one Increment or Decrement toward the value (the UIA ruling).
    const char* setValue(const Target& t, double target) {
        const AccessInfo& info = t.node->info;
        if (std::isnan(target)) return kErrInvalidArgs;
        const double now = floatSafeRange(*info.range).now;  // the CurrentValue reported
        if (target == now) return nullptr;
        const AccessAction a = target > now ? AccessAction::Increment : AccessAction::Decrement;
        if (!info.actions.has(a)) return kErrNotSupported;
        shared_->postAccessAction(t.node->node, a, {}, t.node->partsChange);
        return nullptr;
    }

    // ---- Methods ----

    const char* accessible(DBusMessage* call, const Target& t, std::string_view member, dbus::Writer& w) {
        dbus::Reader r(call);
        const AccessInfo info = infoOf(t);
        if (member == "GetChildAtIndex") {
            std::int32_t index = 0;
            if (!r.readI32(index)) return kErrInvalidArgs;
            const std::vector<std::string> children = childPaths(t);
            if (index >= 0 && static_cast<std::size_t>(index) < children.size())
                writeRef(w, children[static_cast<std::size_t>(index)]);
            else
                writeNullRef(w);
        } else if (member == "GetChildren") {
            w.beginArray("(so)");
            for (const std::string& c : childPaths(t)) writeRef(w, c);
            w.end();
        } else if (member == "GetIndexInParent") {
            w.i32(indexInParent(t));
        } else if (member == "GetRelationSet") {
            w.beginArray("(ua(so))");
            if (t.node && t.node->labeledBy >= 0) {
                w.beginStruct().u32(kRelationLabelledBy).beginArray("(so)");
                writeRef(w, pathOfNode(t, t.node->labeledBy));
                w.end().end();
            }
            w.end();
        } else if (member == "GetRole") {
            w.u32(t.app ? kRoleApplication : atspiRole(info));
        } else if (member == "GetRoleName") {
            w.str(t.app ? std::string_view("application") : atspiRoleName(info));
        } else if (member == "GetLocalizedRoleName") {
            const std::shared_ptr<const Strings> strings = stringsOf(t);
            w.str(t.app ? strings->get(StringId::AccessRoleApplication) : atspiLocalizedRoleName(info, *strings));
        } else if (member == "GetState") {
            const std::array<std::uint32_t, 2> states =
                t.node ? atspiStates(info, !emptyRect(t.node->rectPx)) : std::array<std::uint32_t, 2>{};
            w.beginArray("u").u32(states[0]).u32(states[1]).end();
        } else if (member == "GetAttributes") {
            w.beginArray("{ss}");
            w.beginDict().str("toolkit").str("WidgetBox").end();
            if (!t.app && info.live != AccessLive::Off)
                w.beginDict().str("live").str(info.live == AccessLive::Assertive ? "assertive" : "polite").end();
            if (const int level = t.app ? 0 : headingLevel(info); level > 0)
                w.beginDict().str("level").str(std::to_string(level)).end();
            w.end();
        } else if (member == "GetApplication") {
            writeRef(w, kAppPath);
        } else if (member == "GetInterfaces") {
            w.beginArray("s");
            if (t.app) {
                w.str(kIfAccessible).str(kIfApplication);
            } else {
                for (const std::string_view i : atspiInterfaces(info)) w.str(i);
            }
            w.end();
        } else {
            return kErrUnknownMethod;
        }
        return nullptr;
    }

    const char* application(DBusMessage* call, const Target& t, std::string_view member, dbus::Writer& w) {
        if (member != "GetLocale") return kErrUnknownMethod;
        dbus::Reader r(call);
        std::uint32_t lctype = 0;
        if (!r.readU32(lctype)) return kErrInvalidArgs;
        // Only the texts' language is known: numbers and dates follow the app's Region, no locale.
        w.str(lctype == kLocaleMessages ? atspiLocale(stringsOf(t)->language()) : std::string());
        return nullptr;
    }

    // The node's rect in `coordType` (window and screen: the window's pixels; parent: relative to
    // the parent's rect), {x, y, width, height}.
    static std::array<int, 4> extents(const Target& t, std::uint32_t coordType) {
        if (!t.node) return {};
        const std::array<int, 4>& r = t.node->rectPx;
        std::array<int, 4> e{r[0], r[1], r[2] - r[0], r[3] - r[1]};
        if (coordType == kCoordParent && t.node->parent != kAndroidHostViewId)
            if (const AccessSnapshotNode* p = t.snap->find(t.node->parent)) {
                e[0] -= p->rectPx[0];
                e[1] -= p->rectPx[1];
            }
        return e;
    }
    const char* component(DBusMessage* call, const Target& t, std::string_view member, dbus::Writer& w) {
        dbus::Reader r(call);
        if (member == "Contains" || member == "GetAccessibleAtPoint") {
            std::int32_t x = 0, y = 0;
            std::uint32_t coordType = 0;
            if (!r.readI32(x) || !r.readI32(y) || !r.readU32(coordType)) return kErrInvalidArgs;
            const std::array<int, 4> e = extents(t, coordType);
            const bool inside = t.node && x >= e[0] && x < e[0] + e[2] && y >= e[1] && y < e[1] + e[3];
            if (member == "Contains") {
                w.boolean(inside);
                return nullptr;
            }
            // The innermost node of the window there (window pixels).
            const int hit = inside ? t.snap->hitTest(t.node->rectPx[0] + (x - e[0]), t.node->rectPx[1] + (y - e[1])) : -1;
            if (hit >= 0)
                writeRef(w, pathOfNode(t, hit));
            else
                writeNullRef(w);
            return nullptr;
        }
        if (member == "GetExtents" || member == "GetPosition") {
            std::uint32_t coordType = 0;
            if (!r.readU32(coordType)) return kErrInvalidArgs;
            const std::array<int, 4> e = extents(t, coordType);
            w.beginStruct().i32(e[0]).i32(e[1]);
            if (member == "GetExtents") w.i32(e[2]).i32(e[3]);
            w.end();
            return nullptr;
        }
        if (member == "GetSize") {
            const std::array<int, 4> e = extents(t, 0);
            w.beginStruct().i32(e[2]).i32(e[3]).end();
        } else if (member == "GetLayer") {
            w.u32(kLayerWidget);
        } else if (member == "GetMDIZOrder") {
            w.i16(0);
        } else if (member == "GetAlpha") {
            w.dbl(1.0);
        } else if (member == "GrabFocus") {
            const bool can = t.node && t.node->info.actions.has(AccessAction::Focus);
            if (can) shared_->postAccessAction(t.node->node, AccessAction::Focus, {}, t.node->partsChange);
            w.boolean(can);
        } else {
            return kErrUnknownMethod;
        }
        return nullptr;
    }

    const char* action(DBusMessage* call, const Target& t, std::string_view member, dbus::Writer& w) {
        dbus::Reader r(call);
        const std::vector<AtspiActionEntry> actions = atspiActions(infoOf(t).actions);
        if (member == "GetNActions") {
            w.i32(static_cast<std::int32_t>(actions.size()));
            return nullptr;
        }
        if (member == "GetActions") {
            w.beginArray("(sss)");
            for (const AtspiActionEntry& a : actions) w.beginStruct().str(a.name).str("").str("").end();
            w.end();
            return nullptr;
        }
        std::int32_t index = 0;
        if (!r.readI32(index)) return kErrInvalidArgs;
        const AtspiActionEntry* entry =
            index >= 0 && static_cast<std::size_t>(index) < actions.size() ? &actions[static_cast<std::size_t>(index)]
                                                                           : nullptr;
        if (member == "GetName") {
            w.str(entry ? entry->name : std::string_view());
        } else if (member == "GetLocalizedName") {
            const std::shared_ptr<const Strings> strings = stringsOf(t);
            w.str(entry ? std::string_view(strings->get(entry->localized)) : std::string_view());
        } else if (member == "GetDescription" || member == "GetKeyBinding") {
            w.str("");
        } else if (member == "DoAction") {
            if (entry && t.node) shared_->postAccessAction(t.node->node, entry->action, {}, t.node->partsChange);
            w.boolean(entry && t.node);
        } else {
            return kErrUnknownMethod;
        }
        return nullptr;
    }

    // Text and EditableText (access_atspi_text.cpp); actions are posted for the node.
    const char* textInterfaces(DBusMessage* call, const Target& t, std::string_view iface,
                               std::string_view member, dbus::Writer& w) {
        const atspi_text::TextCall c{
            .info = t.node->info,
            .extents = [&t](std::uint32_t coordType) { return extents(t, coordType); },
            .post = [this, &t](AccessAction a, const AccessArgs& args) {
                shared_->postAccessAction(t.node->node, a, args, t.node->partsChange);
            }};
        return iface == atspi_text::kIfText ? atspi_text::textMethod(call, member, c, w)
                                            : atspi_text::editableTextMethod(call, member, c, w);
    }

    void onA11y(DBusMessage* m) {
        if (isDisconnected(m)) {
            closeA11y();
            return;
        }
        if (api_->message_get_type(m) != dbus::kMessageMethodCall) return;
        const std::string_view path = sv(api_->message_get_path(m));
        const std::string_view iface = sv(api_->message_get_interface(m));
        const std::string_view member = sv(api_->message_get_member(m));
        if (iface == kIfPeer) {
            answerPeer(*a11y_, m);
            return;
        }
        // Any call on a node object is a reader's query of the window's tree.
        if (path.starts_with(kNodePrefix)) activate();
        const std::optional<Target> t = resolve(path);
        if (!t) {
            replyError(*a11y_, m, kErrUnknownObject);
            return;
        }
        dbus::Message reply(api_->message_new_method_return(m));
        if (!reply) return;
        const char* error = kErrUnknownMethod;
        {
            dbus::Writer w(reply.get());
            if (iface == kIfProperties)
                error = properties(m, *t, member, w);
            else if (iface == kIfAccessible)
                error = accessible(m, *t, member, w);
            else if (iface == kIfApplication && t->app)
                error = application(m, *t, member, w);
            else if (iface == kIfComponent && !t->app)
                error = component(m, *t, member, w);
            else if (iface == kIfAction && !t->app)
                error = action(m, *t, member, w);
            else if ((iface == atspi_text::kIfText || iface == atspi_text::kIfEditableText) && t->node &&
                     listsInterface(t->node->info, iface))
                error = textInterfaces(m, *t, iface, member, w);
        }
        if (error)
            replyError(*a11y_, m, error);
        else
            a11y_->send(reply.get());
    }

    // ---- Signals ----

    // An org.a11y.atspi.Event signal: (detail, detail1, detail2, the variant `fill` writes, {}).
    void emit(const std::string& path, const char* iface, const char* member, std::string_view detail,
              std::int32_t detail1, const char* signature, const std::function<void(dbus::Writer&)>& fill,
              std::int32_t detail2 = 0) {
        dbus::Message m(api_->message_new_signal(path.c_str(), iface, member));
        if (!m) return;
        {
            dbus::Writer w(m.get());
            w.str(detail).i32(detail1).i32(detail2).beginVariant(signature);
            fill(w);
            w.end().beginArray("{sv}").end();
        }
        a11y_->send(m.get());
    }
    void emitState(const std::string& path, std::string_view state, bool on) {
        emit(path, kIfEventObject, "StateChanged", state, on ? 1 : 0, "i", [](dbus::Writer& w) { w.i32(0); });
    }
    void emitChildAdded(const std::string& path, std::string_view change, const std::string& child) {
        emit(path, kIfEventObject, "ChildrenChanged", change, -1, "(so)",
             [this, &child](dbus::Writer& w) { writeRef(w, child); });
    }

    void emitPending() {
        std::vector<Pending> batch;
        {
            std::lock_guard lock(stateMutex_);
            batch.swap(pending_);
        }
        if (!a11y_) return;
        for (const Pending& p : batch) {
            // The snapshot before this flush's, for comparisons (a checkbox's checked state).
            auto& now = current_[p.event.window];
            if (now != p.snap) {
                emitEditable(p.event.window, now.get(), p.snap.get());
                previous_[p.event.window] = now;
                now = p.snap;
                seedText(p.event.window, p.snap.get());
            }
            emitEvent(p);
        }
    }

    // StateChanged editable for the nodes that became editable, or no longer are, since the snapshot
    // last seen. Not from their events: a NodeChanged tells it, or a ValueChanged, which may come
    // some snapshots late (the throttle).
    void emitEditable(WindowId window, const AccessSnapshot* before, const AccessSnapshot* now) {
        if (!before || !now) return;
        for (const AccessSnapshotNode& n : now->nodes) {
            const AccessSnapshotNode* old = before->find(n.id);
            if (!old || old->node != n.node) continue;
            const bool on = atspiEditable(n.info);
            if (on != atspiEditable(old->info)) emitState(nodePath(window, n.id), "editable", on);
        }
    }

    // ---- Text signals ----

    // A text node as the thread last reported it: its text and selection, in code points (-1:
    // none).
    struct TextSeen {
        std::string text;
        int anchor = -1, caret = -1;
    };
    static TextSeen textSeenOf(const AccessInfo& info) {
        const atspi_text::NodeText t = atspi_text::nodeText(info);
        const auto cp = [&t](int byte) { return byte < 0 ? -1 : codePointOffset(t.text, byte); };
        return {std::string(t.text), cp(t.selectionStart), cp(t.selectionEnd)};
    }
    // A new snapshot of the window: its text nodes not seen yet are recorded as they are (so their
    // next change is reported), and those it no longer has are forgotten.
    void seedText(WindowId window, const AccessSnapshot* snap) {
        if (!snap || snap->nodes.empty()) {
            textSeen_.erase(window);
            return;
        }
        std::map<int, TextSeen>& seen = textSeen_[window];
        std::erase_if(seen, [snap](const auto& entry) { return snap->find(entry.first) == nullptr; });
        for (const AccessSnapshotNode& n : snap->nodes)
            if (atspi_text::isTextRole(n.info.role) && !seen.contains(n.id)) seen.emplace(n.id, textSeenOf(n.info));
    }
    // TextChanged, TextCaretMoved and TextSelectionChanged for a NodeChanged or ValueChanged of a
    // text node, against what was last reported of it.
    void emitTextEvents(WindowId window, const std::string& path, const AccessSnapshotNode& node) {
        if (!atspi_text::isTextRole(node.info.role)) return;
        TextSeen now = textSeenOf(node.info);
        const auto [it, fresh] = textSeen_[window].try_emplace(node.id);
        TextSeen before = std::exchange(it->second, now);
        if (fresh) return;  // first seen with this change: nothing to compare with
        if (before.text != now.text) {
            const atspi_text::TextChange c = atspi_text::textChange(before.text, now.text);
            const auto change = [&](std::string_view kind, const std::string& span, int length) {
                emit(path, kIfEventObject, "TextChanged", kind, c.offset, "s",
                     [&span](dbus::Writer& w) { w.str(span); }, length);
            };
            if (c.removedLength > 0) change("delete", c.removed, c.removedLength);
            if (c.insertedLength > 0) change("insert", c.inserted, c.insertedLength);
        }
        if (now.caret != before.caret && now.caret >= 0)
            emit(path, kIfEventObject, "TextCaretMoved", "", now.caret, "i", [](dbus::Writer& w) { w.i32(0); });
        const bool selectionMoved = now.anchor != before.anchor || now.caret != before.caret;
        if (selectionMoved && (now.anchor != now.caret || before.anchor != before.caret))
            emit(path, kIfEventObject, "TextSelectionChanged", "", 0, "i", [](dbus::Writer& w) { w.i32(0); });
    }

    void emitEvent(const Pending& p) {
        using Kind = AccessEvent::Kind;
        const SnapshotEvent& e = p.event;
        const AccessSnapshot* snap = p.snap.get();
        const bool hasRoot = snap && !snap->nodes.empty();
        const std::string root = hasRoot ? nodePath(e.window, snap->nodes.front().id) : std::string();
        const AccessSnapshotNode* node =
            !hasRoot ? nullptr : e.id == kAndroidHostViewId ? &snap->nodes.front() : snap->find(e.id);
        const std::string path = node ? nodePath(e.window, node->id) : std::string();
        const std::shared_ptr<const AccessSnapshot>& before = previous_[e.window];
        const AccessSnapshotNode* old = node && before ? before->find(node->id) : nullptr;
        if (old && old->node != node->node) old = nullptr;
        const bool checkedChanged =
            node && node->info.states.checkable && old && old->info.states.checked != node->info.states.checked;
        switch (e.kind) {
        case Kind::FocusChanged: {
            std::optional<FocusAt> next;
            if (hasRoot && snap->focus >= 0) next = FocusAt{e.window, snap->focus};
            if (next == focus_) break;
            if (next && (!focus_ || focus_->window != next->window))
                emit(root, kIfEventWindow, "Activate", "", 0, "i", [](dbus::Writer& w) { w.i32(0); });
            if (focus_) emitState(nodePath(focus_->window, focus_->id), "focused", false);
            if (next) emitState(nodePath(next->window, next->id), "focused", true);
            focus_ = next;
            break;
        }
        case Kind::TreeChanged: {
            if (e.id != kAndroidHostViewId) {
                if (!node) break;
                // The child: the node's last (the likeliest added), or the node itself when it has none.
                const std::string child =
                    node->children.empty() ? path : nodePath(e.window, node->children.back());
                emitChildAdded(path, "add", child);
                break;
            }
            // The root: a new one is a child added to the application; the same one's children
            // changed; none any more is a child removed from the application.
            const bool hadRoot = before && !before->nodes.empty();
            if (hasRoot && hadRoot && before->nodes.front().id == snap->nodes.front().id) {
                const std::string child =
                    node->children.empty() ? root : nodePath(e.window, node->children.back());
                emitChildAdded(root, "add", child);
            } else if (hasRoot) {
                emitChildAdded(std::string(kAppPath), "add", root);
            } else if (hadRoot) {
                emitChildAdded(std::string(kAppPath), "remove", nodePath(e.window, before->nodes.front().id));
            }
            break;
        }
        case Kind::NodeChanged: {
            // Only what changed since the snapshot before (none when that one lacks the node): a
            // rect-only change, or a keystroke's, sends no name.
            if (!node || !old) {
                if (node) emitTextEvents(e.window, path, *node);
                break;
            }
            const AccessStates& now = node->info.states;
            const AccessStates& was = old->info.states;
            if (const std::uint32_t role = atspiRole(node->info); role != atspiRole(old->info))
                emit(path, kIfEventObject, "PropertyChange", "accessible-role", 0, "u",
                     [role](dbus::Writer& w) { w.u32(role); });
            if (const int level = headingLevel(node->info); level != headingLevel(old->info))
                emit(path, kIfEventObject, "AttributesChanged", "level", 0, "s", [level](dbus::Writer& w) {
                    w.str(level > 0 ? std::to_string(level) : std::string());
                });
            if (node->info.name != old->info.name)
                emit(path, kIfEventObject, "PropertyChange", "accessible-name", 0, "s",
                     [node](dbus::Writer& w) { w.str(node->info.name); });
            if (checkedChanged) emitState(path, "checked", now.checked);
            if (now.mixed != was.mixed) emitState(path, "indeterminate", now.mixed);
            if (now.expanded != was.expanded) emitState(path, "expanded", now.expanded);
            if (now.selected != was.selected) emitState(path, "selected", now.selected);
            if (now.invalid != was.invalid) emitState(path, "invalid-entry", now.invalid);
            emitTextEvents(e.window, path, *node);
            break;
        }
        case Kind::ValueChanged:
            if (!node) break;
            if (checkedChanged) {
                emitState(path, "checked", node->info.states.checked);
            } else if (node->info.range) {
                emit(path, kIfEventObject, "PropertyChange", "accessible-value", 0, "d",
                     [node](dbus::Writer& w) { w.dbl(node->info.range->now); });
            } else if (!old || old->info.editText == node->info.editText || old->info.value != node->info.value) {
                // The value a client reads: a change of the edit text alone says nothing here.
                emit(path, kIfEventObject, "PropertyChange", "accessible-value", 0, "s",
                     [node](dbus::Writer& w) { w.str(node->info.value); });
            }
            emitTextEvents(e.window, path, *node);
            break;
        case Kind::Announcement: {
            if (e.text.empty()) break;
            const std::string at = node ? path : hasRoot ? root : std::string(kAppPath);
            emit(at, kIfEventObject, "Announcement", "", e.live == AccessLive::Assertive ? 2 : 1, "s",
                 [&e](dbus::Writer& w) { w.str(e.text); });
            break;
        }
        case Kind::ScreenChanged:
            // A modal opened (a node now says modal: a Dialog) or closed (none does).
            if (hasRoot) {
                const bool modal = std::any_of(snap->nodes.begin(), snap->nodes.end(),
                                               [](const AccessSnapshotNode& n) { return n.info.states.modal; });
                emitState(root, "modal", modal);
            }
            break;
        }
    }

    std::shared_ptr<Shared> shared_;
    int wakeFd_ = -1;
    std::atomic<bool> stop_{false};
    std::thread thread_;

    // Under stateMutex_ (any thread).
    mutable std::mutex stateMutex_;
    std::set<WindowId> attached_;
    std::string busName_;
    bool serving_ = false;  // on the a11y bus: the notify hook queues signals
    std::vector<Pending> pending_;

    // The bridge thread only.
    const dbus::Api* api_ = nullptr;
    std::string fixedAddress_;  // AT_SPI_BUS_ADDRESS
    std::unique_ptr<dbus::Connection> session_, a11y_;
    std::string uniqueName_;  // a11y_'s
    std::string machineId_;   // read at the first GetMachineId
    std::string parentName_, parentPath_{kNullPath};
    bool embedded_ = false, statusEnabled_ = false, readerFlag_ = false, asked_ = false;
    std::int32_t appId_ = 0;
    std::optional<FocusAt> focus_;
    // Each window's snapshot of the last event emitted, and the one before it.
    std::map<WindowId, std::shared_ptr<const AccessSnapshot>> current_, previous_;
    // What was last reported of each window's text nodes, by virtual id.
    std::map<WindowId, std::map<int, TextSeen>> textSeen_;
};

}  // namespace

std::shared_ptr<AccessOut> makeAtspiAccessOut(std::shared_ptr<Shared> shared) {
    return std::make_shared<AtspiAccessOut>(std::move(shared));
}

std::string atspiBusNameForTesting(Platform& p) {
    std::lock_guard lock(registryMutex());
    const auto it = registry().find(PlatformAccess::sharedPtr(p).get());
    return it == registry().end() ? std::string() : it->second->busName();
}

std::string atspiPathForTesting(Platform& p, WindowId w, AccessNodeId id) {
    std::lock_guard lock(registryMutex());
    const auto it = registry().find(PlatformAccess::sharedPtr(p).get());
    return it == registry().end() ? std::string() : it->second->pathOf(w, id);
}

}  // namespace wb::native::detail
