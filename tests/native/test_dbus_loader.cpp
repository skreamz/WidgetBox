// The runtime-loaded libdbus (dbus_loader.cpp): its function table, the Reader and Writer over
// message iterators, and private connections. Linux only. The bus cases run only under the private
// session that ctest's widgetbox_native_dbus gives them (dbus-run-session with
// tests/native/dbus-test-session.conf); test_main.cpp unsets DBUS_SESSION_BUS_ADDRESS otherwise, so
// they skip rather than reach the developer's real session bus.
#if defined(__linux__) && !defined(__ANDROID__)

#include <doctest/doctest.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "dbus_loader.hpp"

#if defined(WB_HAVE_DBUS_H)
#include <cstddef>

#include <dbus/dbus.h>
#endif

namespace dbus = wb::native::detail::dbus;

namespace {

bool haveLibdbus() {
    if (dbus::api()) return true;
    MESSAGE("libdbus-1.so.3 is not installed: skipped");
    return false;
}

bool haveBus() {
    if (!haveLibdbus()) return false;
    if (!dbus::sessionAddress().empty()) return true;
    MESSAGE("no private session bus (ctest runs it as widgetbox_native_dbus under dbus-run-session): skipped");
    return false;
}

// The counted bound of every wait: 600 turns of a 50 ms poll() (30 s), never a deadline.
constexpr int kTurns = 600;
constexpr int kTurnMs = 50;

// The next message on c that pred accepts; null after kTurns turns.
template <class Pred>
dbus::Message waitFor(dbus::Connection& c, Pred pred) {
    for (int i = 0; i < kTurns; ++i) {
        while (dbus::Message m = c.pop())
            if (pred(m.get())) return m;
        pollfd p{c.fd(), POLLIN, 0};
        ::poll(&p, 1, kTurnMs);
    }
    return {};
}

// Joins a thread on scope exit, so a failed REQUIRE (which throws) cannot leave it joinable and
// std::terminate the binary.
struct JoinOnExit {
    std::thread& thread;
    ~JoinOnExit() {
        if (thread.joinable()) thread.join();
    }
};

std::string_view sv(const char* s) { return s ? std::string_view(s) : std::string_view(); }

// Everything the Echo call carries: every basic type, (so), a{ss} and a variant d.
struct EchoArgs {
    std::uint32_t u = 0;
    std::int32_t i = 0;
    bool b = false;
    double d = 0;
    std::string s, o, bad;
    std::string structName, structPath;
    std::vector<std::pair<std::string, std::string>> dict;
    double variant = 0;
};

void writeEcho(dbus::Writer& w, const EchoArgs& e) {
    w.u32(e.u).i32(e.i).boolean(e.b).dbl(e.d).str(e.s).path(e.o).str(e.bad);
    w.beginStruct().str(e.structName).path(e.structPath).end();
    w.beginArray("{ss}");
    for (const auto& [k, v] : e.dict) w.beginDict().str(k).str(v).end();
    w.end();
    w.beginVariant("d").dbl(e.variant).end();
}

bool readEcho(dbus::Reader& r, EchoArgs& e) {
    std::string_view text;
    if (!r.readU32(e.u) || !r.readI32(e.i) || !r.readBool(e.b) || !r.readDouble(e.d)) return false;
    if (!r.readString(text)) return false;
    e.s = text;
    if (!r.readObjectPath(text)) return false;
    e.o = text;
    if (!r.readString(text)) return false;
    e.bad = text;
    if (!r.enterStruct() || !r.readString(text)) return false;
    e.structName = text;
    if (!r.readObjectPath(text)) return false;
    e.structPath = text;
    r.leave();
    if (!r.enterArray()) return false;
    while (!r.atEnd()) {
        std::string_view k, v;
        if (!r.enterStruct() || !r.readString(k) || !r.readString(v)) return false;
        r.leave();
        e.dict.emplace_back(std::string(k), std::string(v));
    }
    r.leave();
    if (!r.enterVariant() || !r.readDouble(e.variant)) return false;
    r.leave();
    return r.atEnd();
}

}  // namespace

TEST_SUITE("dbus") {

TEST_CASE("dbus: the writer and reader cover the bridge's signatures") {
    if (!haveLibdbus()) return;
    const dbus::Api* a = dbus::api();
    dbus::Message m(a->message_new_signal("/org/example/Obj", "org.example.Test", "All"));
    REQUIRE(m);
    {
        dbus::Writer w(m.get());
        // au, as, a(sss), a(ua(so)), (iiii), (sii), (ii) and variants of s, i and (so).
        w.beginArray("u").u32(1).u32(2).end();
        w.beginArray("s").str("x").str("y").end();
        w.beginArray("(sss)").beginStruct().str("a").str("b").str("c").end().end();
        w.beginArray("(ua(so))").beginStruct().u32(7).beginArray("(so)");
        w.beginStruct().str(":1.1").path("/n/1").end().end().end().end();
        w.beginStruct().i32(1).i32(-2).i32(3).i32(-4).end();
        w.beginStruct().str("s").i32(5).i32(6).end();
        w.beginStruct().i32(8).i32(9).end();
        w.beginVariant("s").str("vs").end();
        w.beginVariant("i").i32(-11).end();
        w.beginVariant("(so)").beginStruct().str(":1.2").path("/v").end().end();
        CHECK(w.ok());
    }
    CHECK(sv(a->message_get_signature(m.get())) == "auasa(sss)a(ua(so))(iiii)(sii)(ii)vvv");

    dbus::Reader r(m.get());
    std::uint32_t u = 0;
    std::int32_t i = 0;
    std::string_view s;
    REQUIRE(r.type() == dbus::kTypeArray);
    CHECK(r.elementType() == dbus::kTypeUint32);
    REQUIRE(r.enterArray());
    CHECK((r.readU32(u) && u == 1));
    CHECK((r.readU32(u) && u == 2));
    CHECK(r.atEnd());
    r.leave();
    REQUIRE(r.enterArray());
    CHECK((r.readString(s) && s == "x"));
    CHECK((r.readString(s) && s == "y"));
    r.leave();
    REQUIRE(r.enterArray());
    REQUIRE(r.enterStruct());
    CHECK((r.readString(s) && s == "a"));
    CHECK((r.readString(s) && s == "b"));
    CHECK((r.readString(s) && s == "c"));
    r.leave();
    CHECK(r.atEnd());
    r.leave();
    REQUIRE(r.enterArray());
    REQUIRE(r.enterStruct());
    CHECK((r.readU32(u) && u == 7));
    REQUIRE(r.enterArray());
    REQUIRE(r.enterStruct());
    CHECK((r.readString(s) && s == ":1.1"));
    CHECK((r.readObjectPath(s) && s == "/n/1"));
    r.leave();
    r.leave();
    r.leave();
    r.leave();
    REQUIRE(r.enterStruct());
    for (const std::int32_t want : {1, -2, 3, -4}) CHECK((r.readI32(i) && i == want));
    r.leave();
    REQUIRE(r.enterStruct());
    CHECK((r.readString(s) && s == "s"));
    CHECK((r.readI32(i) && i == 5));
    CHECK((r.readI32(i) && i == 6));
    r.leave();
    REQUIRE(r.enterStruct());
    CHECK((r.readI32(i) && i == 8));
    CHECK((r.readI32(i) && i == 9));
    r.leave();
    REQUIRE(r.enterVariant());
    CHECK((r.readString(s) && s == "vs"));
    r.leave();
    REQUIRE(r.enterVariant());
    CHECK((r.readI32(i) && i == -11));
    r.leave();
    REQUIRE(r.enterVariant());
    REQUIRE(r.enterStruct());
    CHECK((r.readString(s) && s == ":1.2"));
    CHECK((r.readObjectPath(s) && s == "/v"));
    r.leave();
    r.leave();
    CHECK(r.atEnd());
    // A read of the wrong type, or past the end, fails and moves nothing.
    CHECK_FALSE(r.readU32(u));
    CHECK_FALSE(r.enterStruct());
}

TEST_CASE("dbus: a type mismatch fails without advancing") {
    if (!haveLibdbus()) return;
    const dbus::Api* a = dbus::api();
    dbus::Message m(a->message_new_signal("/", "org.example.Test", "One"));
    REQUIRE(m);
    dbus::Writer(m.get()).str("only");
    dbus::Reader r(m.get());
    std::uint32_t u = 0;
    std::string_view s;
    CHECK_FALSE(r.readU32(u));
    CHECK_FALSE(r.readObjectPath(s));
    CHECK_FALSE(r.enterArray());
    CHECK((r.readString(s) && s == "only"));
    CHECK(r.atEnd());

    dbus::Message empty(a->message_new_signal("/", "org.example.Test", "Empty"));
    dbus::Reader e(empty.get());
    CHECK(e.atEnd());
    CHECK(e.type() == dbus::kTypeInvalid);
}

TEST_CASE("dbus: two private connections exchange a method call") {
    if (!haveBus()) return;
    const dbus::Api* a = dbus::api();
    auto server = dbus::Connection::open(dbus::sessionAddress());
    auto client = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(server);
    REQUIRE(client);
    CHECK(server->fd() >= 0);
    CHECK(server->uniqueName().starts_with(":"));
    CHECK(client->uniqueName().starts_with(":"));
    CHECK(server->uniqueName() != client->uniqueName());

    EchoArgs sent;
    sent.u = 0xDEADBEEFu;
    sent.i = -42;
    sent.b = true;
    sent.d = 2.5;
    sent.s = "h\xC3\xA9llo";
    sent.o = "/org/example/Obj";
    sent.bad = "bad\xFF";  // libdbus aborts on invalid UTF-8: the Writer replaces it with U+FFFD
    sent.structName = ":1.7";
    sent.structPath = "/x/y";
    sent.dict = {{"k1", "v1"}, {"k2", "v2"}};
    sent.variant = -0.125;

    const std::string dest(server->uniqueName());
    EchoArgs echoed;
    bool replied = false, readOk = false;
    int replyType = 0;
    std::thread caller([&] {
        dbus::Message call(a->message_new_method_call(dest.c_str(), "/org/example/Obj", "org.example.Test", "Echo"));
        if (!call) return;
        dbus::Writer w(call.get());
        writeEcho(w, sent);
        dbus::Message reply = client->call(call.get(), 5000);
        replied = static_cast<bool>(reply);
        if (!reply) return;
        replyType = a->message_get_type(reply.get());
        dbus::Reader r(reply.get());
        readOk = readEcho(r, echoed);
    });
    JoinOnExit joiner{caller};

    dbus::Message got = waitFor(*server, [&](DBusMessage* msg) {
        return a->message_get_type(msg) == dbus::kMessageMethodCall && sv(a->message_get_member(msg)) == "Echo";
    });
    REQUIRE(got);
    CHECK(sv(a->message_get_interface(got.get())) == "org.example.Test");
    CHECK(sv(a->message_get_path(got.get())) == "/org/example/Obj");
    CHECK(sv(a->message_get_sender(got.get())) == client->uniqueName());
    CHECK(sv(a->message_get_signature(got.get())) == "uibdsos(so)a{ss}v");
    CHECK(a->message_get_serial(got.get()) != 0u);
    EchoArgs received;
    dbus::Reader r(got.get());
    CHECK(readEcho(r, received));
    CHECK(received.u == sent.u);
    CHECK(received.s == sent.s);
    CHECK(received.bad == "bad\xEF\xBF\xBD");

    dbus::Message ret(a->message_new_method_return(got.get()));
    REQUIRE(ret);
    dbus::Writer w(ret.get());
    writeEcho(w, received);
    CHECK(w.ok());
    CHECK(server->send(ret.get()));
    server->flush();
    caller.join();

    REQUIRE(replied);
    CHECK(replyType == dbus::kMessageMethodReturn);
    CHECK(readOk);
    CHECK(echoed.u == sent.u);
    CHECK(echoed.i == sent.i);
    CHECK(echoed.b == sent.b);
    CHECK(echoed.d == sent.d);
    CHECK(echoed.s == sent.s);
    CHECK(echoed.o == sent.o);
    CHECK(echoed.bad == "bad\xEF\xBF\xBD");
    CHECK(echoed.structName == sent.structName);
    CHECK(echoed.structPath == sent.structPath);
    CHECK(echoed.dict == sent.dict);
    CHECK(echoed.variant == sent.variant);
}

TEST_CASE("dbus: a method call can be answered with an error") {
    if (!haveBus()) return;
    const dbus::Api* a = dbus::api();
    auto server = dbus::Connection::open(dbus::sessionAddress());
    auto client = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(server);
    REQUIRE(client);
    const std::string dest(server->uniqueName());
    std::string errorName;
    bool replied = true;
    std::thread caller([&] {
        dbus::Message call(a->message_new_method_call(dest.c_str(), "/", "org.example.Test", "Nope"));
        if (!call) return;
        replied = static_cast<bool>(client->call(call.get(), 5000, &errorName));
    });
    JoinOnExit joiner{caller};
    dbus::Message got = waitFor(*server, [&](DBusMessage* msg) {
        return a->message_get_type(msg) == dbus::kMessageMethodCall;
    });
    REQUIRE(got);
    dbus::Message err(a->message_new_error(got.get(), "org.freedesktop.DBus.Error.UnknownMethod", "no such method"));
    REQUIRE(err);
    CHECK(server->send(err.get()));
    server->flush();
    caller.join();
    CHECK_FALSE(replied);
    CHECK(errorName == "org.freedesktop.DBus.Error.UnknownMethod");
}

TEST_CASE("dbus: a signal reaches a matching client") {
    if (!haveBus()) return;
    const dbus::Api* a = dbus::api();
    auto server = dbus::Connection::open(dbus::sessionAddress());
    auto client = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(server);
    REQUIRE(client);
    REQUIRE(client->addMatch("type='signal',interface='org.example.Test'"));

    dbus::Message sig(a->message_new_signal("/org/example/Obj", "org.example.Test", "Ping"));
    REQUIRE(sig);
    dbus::Writer(sig.get()).str("pong").u32(3);
    CHECK(server->send(sig.get()));
    server->flush();

    dbus::Message got = waitFor(*client, [&](DBusMessage* msg) {
        return a->message_get_type(msg) == dbus::kMessageSignal && sv(a->message_get_interface(msg)) == "org.example.Test";
    });
    REQUIRE(got);
    CHECK(sv(a->message_get_member(got.get())) == "Ping");
    CHECK(sv(a->message_get_sender(got.get())) == server->uniqueName());
    dbus::Reader r(got.get());
    std::string_view s;
    std::uint32_t u = 0;
    CHECK((r.readString(s) && s == "pong"));
    CHECK((r.readU32(u) && u == 3));
}

TEST_CASE("dbus: a blocking call leaves what it read queued, unseen by poll") {
    if (!haveBus()) return;
    const dbus::Api* a = dbus::api();
    auto server = dbus::Connection::open(dbus::sessionAddress());
    auto client = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(server);
    REQUIRE(client);
    const std::string serverName(server->uniqueName());
    // The client answers the server's call only after sending it another call: from one sender to one
    // destination the bus keeps the order, so that call is read before the reply, inside call().
    std::thread answerer([&] {
        dbus::Message got = waitFor(*client, [&](DBusMessage* msg) {
            return a->message_get_type(msg) == dbus::kMessageMethodCall;
        });
        if (!got) return;
        dbus::Message direct(a->message_new_method_call(serverName.c_str(), "/org/example/Obj", "org.example.Test",
                                                        "Early"));
        a->message_set_no_reply(direct.get(), 1);
        client->send(direct.get());
        dbus::Message ret(a->message_new_method_return(got.get()));
        client->send(ret.get());
        client->flush();
    });
    JoinOnExit joiner{answerer};
    dbus::Message call(a->message_new_method_call(std::string(client->uniqueName()).c_str(), "/", "org.example.Test",
                                                  "Ask"));
    REQUIRE(call);
    CHECK(server->call(call.get(), 5000));
    answerer.join();
    CHECK(server->hasQueued());
    pollfd p{server->fd(), POLLIN, 0};
    CHECK(::poll(&p, 1, 0) == 0);  // nothing left on the socket: poll alone would sleep on it
    // The queue (the bus's NameAcquired may precede it) holds the call; pop() takes from the queue
    // before it reads the socket.
    bool early = false;
    for (int i = 0; i < 16 && server->hasQueued(); ++i) {
        dbus::Message m = server->pop();
        REQUIRE(m);
        early = early || sv(a->message_get_member(m.get())) == "Early";
    }
    CHECK(early);
    CHECK_FALSE(server->hasQueued());
}

TEST_CASE("dbus: the local machine id") {
    if (!haveLibdbus()) return;
    if (!dbus::api()->try_get_local_machine_id) {
        MESSAGE("libdbus before 1.12: no machine id");
        return;
    }
    const std::string id = dbus::localMachineId();
    if (id.empty()) {
        MESSAGE("no machine id on this system");
        return;
    }
    CHECK(id.size() == 32);
}

TEST_CASE("dbus: a connection can own a well-known name") {
    if (!haveBus()) return;
    auto server = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(server);
    CHECK(server->requestName("org.example.WidgetBoxTest") == dbus::kRequestNamePrimaryOwner);
}

namespace {

// A unix socket in a fresh directory under /tmp that accepts connections (the kernel's backlog)
// and answers nothing by itself; removed with its directory at the end.
struct SilentSocket {
    char dir[40] = "/tmp/widgetbox-silent-bus-XXXXXX";
    std::string path;
    int listener = -1;
    SilentSocket() {
        REQUIRE(::mkdtemp(dir) != nullptr);
        path = std::string(dir) + "/bus";
        listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(listener >= 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        REQUIRE(path.size() < sizeof addr.sun_path);
        std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
        REQUIRE(::bind(listener, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) == 0);
        REQUIRE(::listen(listener, 4) == 0);
    }
    SilentSocket(const SilentSocket&) = delete;
    SilentSocket& operator=(const SilentSocket&) = delete;
    ~SilentSocket() {
        if (listener >= 0) ::close(listener);
        ::unlink(path.c_str());
        ::rmdir(dir);
    }
    std::string address() const { return "unix:path=" + path; }
};

}  // namespace

TEST_CASE("dbus: a bus that never answers the handshake opens nothing") {
    if (!haveLibdbus()) return;
    SilentSocket bus;
    // libdbus's blocking calls would wait here forever: open's own slices give up at the bound.
    CHECK_FALSE(dbus::Connection::open(bus.address(), 200));
}

TEST_CASE("dbus: a bus that never answers Hello opens nothing") {
    if (!haveLibdbus()) return;
    SilentSocket bus;
    // A server that completes the SASL handshake (EXTERNAL, unix fds agreed) and then never
    // answers the Hello. It stops after kTurns turns, or once `done` is set.
    std::atomic<bool> done{false};
    bool begun = false;
    std::thread server([&] {
        pollfd accepting{bus.listener, POLLIN, 0};
        int turns = 0;
        while (!done.load() && ::poll(&accepting, 1, kTurnMs) == 0 && ++turns < kTurns) {
        }
        if (done.load() || !(accepting.revents & POLLIN)) return;
        const int peer = ::accept(bus.listener, nullptr, nullptr);
        if (peer < 0) return;
        std::string in;
        const auto say = [peer](std::string_view line) { return ::write(peer, line.data(), line.size()); };
        for (int i = 0; i < kTurns && !done.load(); ++i) {
            pollfd p{peer, POLLIN, 0};
            if (::poll(&p, 1, kTurnMs) <= 0) continue;
            char buf[256];
            const ssize_t got = ::read(peer, buf, sizeof buf);
            if (got <= 0) break;
            if (begun) continue;  // the Hello and anything after it: never answered
            in.append(buf, static_cast<std::size_t>(got));
            for (std::size_t end = in.find("\r\n"); end != std::string::npos; end = in.find("\r\n")) {
                std::string line = in.substr(0, end);
                in.erase(0, end + 2);
                if (!line.empty() && line.front() == '\0') line.erase(0, 1);  // the credentials byte
                if (line.starts_with("AUTH"))
                    (void)say("OK 0123456789abcdef0123456789abcdef\r\n");
                else if (line.starts_with("NEGOTIATE_UNIX_FD"))
                    (void)say("AGREE_UNIX_FD\r\n");
                else if (line.starts_with("BEGIN"))
                    begun = true;
                else
                    (void)say("ERROR\r\n");
            }
        }
        ::close(peer);
    });
    JoinOnExit joiner{server};
    CHECK_FALSE(dbus::Connection::open(bus.address(), 500));
    done.store(true);
    server.join();
    CHECK(begun);  // the handshake did complete: it was the Hello that went unanswered
}

TEST_CASE("dbus: the unique name is the one libdbus knows") {
    if (!haveBus()) return;
    auto c = dbus::Connection::open(dbus::sessionAddress());
    REQUIRE(c);
    CHECK(c->uniqueName().starts_with(":"));
    CHECK(sv(dbus::api()->bus_get_unique_name(c->raw())) == c->uniqueName());
}

TEST_CASE("dbus: an unreachable address opens nothing") {
    if (!haveLibdbus()) return;
    CHECK_FALSE(dbus::Connection::open("unix:path=/nonexistent/widgetbox-no-bus"));
    CHECK_FALSE(dbus::Connection::open("not an address"));
}

#if defined(WB_HAVE_DBUS_H)
TEST_CASE("dbus: the iterator size matches the header") {
    static_assert(sizeof(::DBusMessageIter) <= sizeof(dbus::MessageIter));
    static_assert(alignof(::DBusMessageIter) <= alignof(dbus::MessageIter));
    static_assert(sizeof(::DBusError) == sizeof(dbus::Error));
    static_assert(alignof(::DBusError) == alignof(dbus::Error));
    static_assert(offsetof(::DBusError, name) == offsetof(dbus::Error, name));
    static_assert(offsetof(::DBusError, message) == offsetof(dbus::Error, message));
    static_assert(sizeof(::dbus_bool_t) == sizeof(dbus::Bool));
    static_assert(DBUS_BUS_SESSION == dbus::kBusSession);
    static_assert(DBUS_MESSAGE_TYPE_INVALID == dbus::kMessageInvalid);
    static_assert(DBUS_MESSAGE_TYPE_METHOD_CALL == dbus::kMessageMethodCall);
    static_assert(DBUS_MESSAGE_TYPE_METHOD_RETURN == dbus::kMessageMethodReturn);
    static_assert(DBUS_MESSAGE_TYPE_ERROR == dbus::kMessageError);
    static_assert(DBUS_MESSAGE_TYPE_SIGNAL == dbus::kMessageSignal);
    static_assert(DBUS_TYPE_INVALID == dbus::kTypeInvalid);
    static_assert(DBUS_TYPE_BOOLEAN == dbus::kTypeBool);
    static_assert(DBUS_TYPE_INT16 == dbus::kTypeInt16);
    static_assert(DBUS_TYPE_INT32 == dbus::kTypeInt32);
    static_assert(DBUS_TYPE_UINT32 == dbus::kTypeUint32);
    static_assert(DBUS_TYPE_DOUBLE == dbus::kTypeDouble);
    static_assert(DBUS_TYPE_STRING == dbus::kTypeString);
    static_assert(DBUS_TYPE_OBJECT_PATH == dbus::kTypeObjectPath);
    static_assert(DBUS_TYPE_ARRAY == dbus::kTypeArray);
    static_assert(DBUS_TYPE_VARIANT == dbus::kTypeVariant);
    static_assert(DBUS_TYPE_STRUCT == dbus::kTypeStruct);
    static_assert(DBUS_TYPE_DICT_ENTRY == dbus::kTypeDictEntry);
    static_assert(DBUS_NAME_FLAG_DO_NOT_QUEUE == dbus::kNameFlagDoNotQueue);
    static_assert(DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER == dbus::kRequestNamePrimaryOwner);
    static_assert(DBUS_TIMEOUT_USE_DEFAULT == dbus::kTimeoutDefault);
    static_assert(DBUS_DISPATCH_DATA_REMAINS == dbus::kDispatchDataRemains);
    // libdbus's public iterator is 72 bytes on LP64 (56 on ILP32).
    CHECK(sizeof(::DBusMessageIter) == (sizeof(void*) == 8 ? 72u : 56u));
}
#endif

}  // TEST_SUITE

#endif
