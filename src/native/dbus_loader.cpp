// The runtime-loaded libdbus (dbus_loader.hpp): dlopen of libdbus-1.so.3, the Reader and Writer
// over its message iterators, and private connections.
#include "dbus_loader.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "utf8_decode.hpp"

namespace wb::native::detail::dbus {

namespace {

template <class F>
bool resolve(void* lib, const char* name, F& out) {
    void* p = ::dlsym(lib, name);
    if (!p) return false;
    out = reinterpret_cast<F>(p);
    return true;
}

const Api* load() {
    void* lib = ::dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return nullptr;
    static Api table{};
    Api& t = table;
    const bool ok =
        resolve(lib, "dbus_connection_open_private", t.connection_open_private) &&
        resolve(lib, "dbus_connection_close", t.connection_close) &&
        resolve(lib, "dbus_connection_unref", t.connection_unref) &&
        resolve(lib, "dbus_connection_get_unix_fd", t.connection_get_unix_fd) &&
        resolve(lib, "dbus_connection_read_write", t.connection_read_write) &&
        resolve(lib, "dbus_connection_pop_message", t.connection_pop_message) &&
        resolve(lib, "dbus_connection_send", t.connection_send) &&
        resolve(lib, "dbus_connection_send_with_reply_and_block", t.connection_send_with_reply_and_block) &&
        resolve(lib, "dbus_connection_flush", t.connection_flush) &&
        resolve(lib, "dbus_connection_get_dispatch_status", t.connection_get_dispatch_status) &&
        resolve(lib, "dbus_connection_get_is_authenticated", t.connection_get_is_authenticated) &&
        resolve(lib, "dbus_connection_get_is_connected", t.connection_get_is_connected) &&
        resolve(lib, "dbus_bus_set_unique_name", t.bus_set_unique_name) &&
        resolve(lib, "dbus_bus_get_unique_name", t.bus_get_unique_name) &&
        resolve(lib, "dbus_message_new_method_call", t.message_new_method_call) &&
        resolve(lib, "dbus_message_new_method_return", t.message_new_method_return) &&
        resolve(lib, "dbus_message_new_error", t.message_new_error) &&
        resolve(lib, "dbus_message_new_signal", t.message_new_signal) &&
        resolve(lib, "dbus_message_unref", t.message_unref) &&
        resolve(lib, "dbus_message_get_type", t.message_get_type) &&
        resolve(lib, "dbus_message_get_path", t.message_get_path) &&
        resolve(lib, "dbus_message_get_interface", t.message_get_interface) &&
        resolve(lib, "dbus_message_get_member", t.message_get_member) &&
        resolve(lib, "dbus_message_get_sender", t.message_get_sender) &&
        resolve(lib, "dbus_message_get_signature", t.message_get_signature) &&
        resolve(lib, "dbus_message_get_serial", t.message_get_serial) &&
        resolve(lib, "dbus_message_set_no_reply", t.message_set_no_reply) &&
        resolve(lib, "dbus_message_iter_init", t.message_iter_init) &&
        resolve(lib, "dbus_message_iter_init_append", t.message_iter_init_append) &&
        resolve(lib, "dbus_message_iter_next", t.message_iter_next) &&
        resolve(lib, "dbus_message_iter_get_arg_type", t.message_iter_get_arg_type) &&
        resolve(lib, "dbus_message_iter_get_element_type", t.message_iter_get_element_type) &&
        resolve(lib, "dbus_message_iter_get_basic", t.message_iter_get_basic) &&
        resolve(lib, "dbus_message_iter_recurse", t.message_iter_recurse) &&
        resolve(lib, "dbus_message_iter_append_basic", t.message_iter_append_basic) &&
        resolve(lib, "dbus_message_iter_open_container", t.message_iter_open_container) &&
        resolve(lib, "dbus_message_iter_close_container", t.message_iter_close_container) &&
        resolve(lib, "dbus_error_init", t.error_init) &&
        resolve(lib, "dbus_error_free", t.error_free) &&
        resolve(lib, "dbus_error_is_set", t.error_is_set) &&
        resolve(lib, "dbus_threads_init_default", t.threads_init_default) && resolve(lib, "dbus_free", t.free);
    if (ok && !resolve(lib, "dbus_try_get_local_machine_id", t.try_get_local_machine_id))
        t.try_get_local_machine_id = nullptr;  // optional (libdbus 1.12)
    if (!ok || !t.threads_init_default()) {
        ::dlclose(lib);
        return nullptr;
    }
    // The handle stays open until exit: the table points into it.
    return &table;
}

// A DBusError, freed on scope exit.
struct ScopedError {
    explicit ScopedError(const Api* a) : fns(a) { fns->error_init(&error); }
    ~ScopedError() { fns->error_free(&error); }
    ScopedError(const ScopedError&) = delete;
    ScopedError& operator=(const ScopedError&) = delete;
    bool set() const { return fns->error_is_set(&error) != 0; }
    const Api* fns;
    Error error{};
};

// D-Bus object path syntax: "/", or "/"-separated non-empty elements of [A-Za-z0-9_].
bool validPath(std::string_view p) {
    if (p.empty() || p.front() != '/') return false;
    if (p.size() == 1) return true;
    if (p.back() == '/') return false;
    char prev = '/';
    for (std::size_t k = 1; k < p.size(); ++k) {
        const char c = p[k];
        if (c == '/') {
            if (prev == '/') return false;
        } else if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
        prev = c;
    }
    return true;
}

// s as valid UTF-8 without NUL: each byte that starts no valid sequence (or is NUL) becomes U+FFFD.
void sanitizeUtf8(std::string_view s, std::string& out) {
    out.clear();
    for (std::size_t k = 0; k < s.size();) {
        const CodePoint cp = codePointAt(s, k);
        if ((cp.bytes == 1 && cp.value == 0xFFFD) || cp.value == 0) {
            out += "\xEF\xBF\xBD";
        } else {
            out.append(s.substr(k, cp.bytes));
        }
        k += cp.bytes;
    }
}

}  // namespace

const Api* api() {
    static const Api* const loaded = load();
    return loaded;
}

std::string sessionAddress() {
    const char* a = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    return a ? std::string(a) : std::string();
}

std::string localMachineId() {
    const Api* a = api();
    if (!a || !a->try_get_local_machine_id) return {};
    ScopedError err(a);
    char* id = a->try_get_local_machine_id(&err.error);
    if (!id) return {};
    std::string out(id);
    a->free(id);
    return out;
}

void MessageUnref::operator()(DBusMessage* m) const {
    if (m) api()->message_unref(m);
}

// Reader.

Reader::Reader(DBusMessage* message) : api_(api()) { api_->message_iter_init(message, &stack_[0]); }

int Reader::type() const { return api_->message_iter_get_arg_type(top()); }

int Reader::elementType() const {
    return type() == kTypeArray ? api_->message_iter_get_element_type(top()) : kTypeInvalid;
}

bool Reader::readBasic(int want, void* out) {
    if (type() != want) return false;
    api_->message_iter_get_basic(top(), out);
    api_->message_iter_next(top());
    return true;
}

bool Reader::readU32(std::uint32_t& out) { return readBasic(kTypeUint32, &out); }
bool Reader::readI32(std::int32_t& out) { return readBasic(kTypeInt32, &out); }
bool Reader::readDouble(double& out) { return readBasic(kTypeDouble, &out); }

bool Reader::readBool(bool& out) {
    Bool v = 0;
    if (!readBasic(kTypeBool, &v)) return false;
    out = v != 0;
    return true;
}

bool Reader::readString(std::string_view& out) {
    const char* s = nullptr;
    if (!readBasic(kTypeString, static_cast<void*>(&s))) return false;
    out = s ? std::string_view(s) : std::string_view();
    return true;
}

bool Reader::readObjectPath(std::string_view& out) {
    const char* s = nullptr;
    if (!readBasic(kTypeObjectPath, static_cast<void*>(&s))) return false;
    out = s ? std::string_view(s) : std::string_view();
    return true;
}

bool Reader::enter(int want, int alsoWant) {
    const int t = type();
    if ((t != want && t != alsoWant) || depth_ + 1 >= kMaxDepth) return false;
    api_->message_iter_recurse(&stack_[depth_], &stack_[depth_ + 1]);
    ++depth_;
    return true;
}

bool Reader::enterStruct() { return enter(kTypeStruct, kTypeDictEntry); }
bool Reader::enterArray() { return enter(kTypeArray, kTypeArray); }
bool Reader::enterVariant() { return enter(kTypeVariant, kTypeVariant); }

void Reader::leave() {
    if (depth_ == 0) return;
    --depth_;
    api_->message_iter_next(top());
}

// Writer.

Writer::Writer(DBusMessage* message) : api_(api()) { api_->message_iter_init_append(message, &stack_[0]); }

Writer::~Writer() {
    while (depth_ > 0 || skipped_ > 0) end();
}

Writer& Writer::basic(int type, const void* value) {
    if (skipped_ > 0) return *this;
    if (!api_->message_iter_append_basic(&stack_[depth_], type, value)) ok_ = false;
    return *this;
}

Writer& Writer::i16(std::int16_t v) { return basic(kTypeInt16, &v); }
Writer& Writer::u32(std::uint32_t v) { return basic(kTypeUint32, &v); }
Writer& Writer::i32(std::int32_t v) { return basic(kTypeInt32, &v); }
Writer& Writer::dbl(double v) { return basic(kTypeDouble, &v); }

Writer& Writer::boolean(bool v) {
    const Bool b = v ? 1u : 0u;
    return basic(kTypeBool, &b);
}

Writer& Writer::str(std::string_view v) {
    sanitizeUtf8(v, scratch_);
    const char* s = scratch_.c_str();
    return basic(kTypeString, static_cast<const void*>(&s));
}

Writer& Writer::path(std::string_view v) {
    if (validPath(v)) {
        scratch_.assign(v);
    } else {
        scratch_.assign("/");
        if (skipped_ == 0) ok_ = false;
    }
    const char* s = scratch_.c_str();
    return basic(kTypeObjectPath, static_cast<const void*>(&s));
}

Writer& Writer::begin(int type, const char* signature) {
    if (skipped_ > 0 || depth_ + 1 >= kMaxDepth ||
        !api_->message_iter_open_container(&stack_[depth_], type, signature, &stack_[depth_ + 1])) {
        ++skipped_;
        ok_ = false;
        return *this;
    }
    ++depth_;
    return *this;
}

Writer& Writer::beginStruct() { return begin(kTypeStruct, nullptr); }
Writer& Writer::beginArray(const char* elementSignature) { return begin(kTypeArray, elementSignature); }
Writer& Writer::beginDict() { return begin(kTypeDictEntry, nullptr); }
Writer& Writer::beginVariant(const char* contentSignature) { return begin(kTypeVariant, contentSignature); }

Writer& Writer::end() {
    if (skipped_ > 0) {
        --skipped_;
        return *this;
    }
    if (depth_ == 0) return *this;
    if (!api_->message_iter_close_container(&stack_[depth_ - 1], &stack_[depth_])) ok_ = false;
    --depth_;
    return *this;
}

// Connection.

Connection::Connection(const Api* a, DBusConnection* c) : api_(a), conn_(c) {}

namespace {

constexpr const char* kBusName = "org.freedesktop.DBus";
constexpr const char* kBusPath = "/org/freedesktop/DBus";

// A method call to the bus itself.
Message busCall(const Api* a, const char* member) {
    return Message(a->message_new_method_call(kBusName, kBusPath, kBusName, member));
}

}  // namespace

std::unique_ptr<Connection> Connection::open(std::string_view address, int timeoutMs) {
    const Api* a = api();
    if (!a) return nullptr;
    const std::string addr(address);
    ScopedError err(a);
    DBusConnection* c = a->connection_open_private(addr.c_str(), &err.error);
    if (!c) return nullptr;
    std::unique_ptr<Connection> result(new Connection(a, c));
    // The handshake, in slices of at most 50 ms until the deadline (a blocking call would wait on
    // it with no timeout).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const auto left = [&deadline] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
            .count();
    };
    while (!a->connection_get_is_authenticated(c)) {
        // Read once: a second read could be negative, which read_write takes as "block forever".
        const long long slice = left();
        if (!a->connection_get_is_connected(c) || slice <= 0) return nullptr;
        a->connection_read_write(c, static_cast<int>(std::min<long long>(slice, 50)));
    }
    // dbus_bus_register's Hello, with what is left of the bound (it waits libdbus's default 25 s).
    const long long remaining = left();
    if (remaining <= 0) return nullptr;
    Message hello = busCall(a, "Hello");
    if (!hello) return nullptr;
    Message reply = result->call(hello.get(), static_cast<int>(remaining));
    if (!reply) return nullptr;
    Reader r(reply.get());
    std::string_view unique;
    if (!r.readString(unique) || unique.empty()) return nullptr;
    result->name_ = unique;
    if (!a->bus_set_unique_name(c, result->name_.c_str())) return nullptr;
    int socket = -1;
    if (a->connection_get_unix_fd(c, &socket)) result->fd_ = socket;
    return result;
}

Connection::~Connection() {
    api_->connection_close(conn_);
    api_->connection_unref(conn_);
}

Message Connection::pop() {
    DBusMessage* m = api_->connection_pop_message(conn_);
    if (!m) {
        api_->connection_read_write(conn_, 0);
        m = api_->connection_pop_message(conn_);
    }
    return Message(m);
}

bool Connection::send(DBusMessage* message) { return api_->connection_send(conn_, message, nullptr) != 0; }

void Connection::flush() { api_->connection_flush(conn_); }

bool Connection::hasQueued() const {
    return api_->connection_get_dispatch_status(conn_) == kDispatchDataRemains;
}

Message Connection::call(DBusMessage* message, int timeoutMs, std::string* errorName) {
    ScopedError err(api_);
    Message reply(api_->connection_send_with_reply_and_block(conn_, message, timeoutMs, &err.error));
    if (!reply && errorName) *errorName = err.set() && err.error.name ? err.error.name : "";
    return reply;
}

bool Connection::addMatch(const char* rule) {
    Message m = busCall(api_, "AddMatch");
    if (!m) return false;
    {
        Writer w(m.get());
        w.str(rule ? rule : "");
        if (!w.ok()) return false;
    }
    return static_cast<bool>(call(m.get(), kBusCallTimeoutMs));
}

int Connection::requestName(const char* name) {
    Message m = busCall(api_, "RequestName");
    if (!m) return -1;
    {
        Writer w(m.get());
        w.str(name ? name : "").u32(kNameFlagDoNotQueue);
        if (!w.ok()) return -1;
    }
    Message reply = call(m.get(), kBusCallTimeoutMs);
    if (!reply) return -1;
    Reader r(reply.get());
    std::uint32_t result = 0;
    return r.readU32(result) ? static_cast<int>(result) : -1;
}

}  // namespace wb::native::detail::dbus
