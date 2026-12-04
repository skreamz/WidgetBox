// The runtime-loaded libdbus (Layer 4f) that the Linux AT-SPI bridge talks through. libdbus-1.so.3
// is opened with dlopen at the first api() call and kept until exit; nothing links it and no D-Bus
// header is included: the few public types and constants used are declared here, as libdbus-1's
// public API defines them (test_dbus_loader.cpp checks them against <dbus/dbus.h> when it is
// installed). Internal; Linux only (not Android).
//
// Threads: libdbus's thread support is switched on once, in api(). A Connection, and the messages
// a thread builds or reads, are used by one thread at a time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

// libdbus's opaque types (global, as in its header).
struct DBusConnection;
struct DBusMessage;

namespace wb::native::detail::dbus {

// dbus_bool_t: a 32-bit unsigned int.
using Bool = std::uint32_t;

// DBusBusType.
inline constexpr int kBusSession = 0;
inline constexpr int kBusSystem = 1;
inline constexpr int kBusStarter = 2;

// DBUS_MESSAGE_TYPE_*.
inline constexpr int kMessageInvalid = 0;
inline constexpr int kMessageMethodCall = 1;
inline constexpr int kMessageMethodReturn = 2;
inline constexpr int kMessageError = 3;
inline constexpr int kMessageSignal = 4;

// DBUS_TYPE_*: the argument type codes.
inline constexpr int kTypeInvalid = 0;
inline constexpr int kTypeByte = 'y';
inline constexpr int kTypeBool = 'b';
inline constexpr int kTypeInt16 = 'n';
inline constexpr int kTypeInt32 = 'i';
inline constexpr int kTypeUint32 = 'u';
inline constexpr int kTypeInt64 = 'x';
inline constexpr int kTypeUint64 = 't';
inline constexpr int kTypeDouble = 'd';
inline constexpr int kTypeString = 's';
inline constexpr int kTypeObjectPath = 'o';
inline constexpr int kTypeSignature = 'g';
inline constexpr int kTypeArray = 'a';
inline constexpr int kTypeVariant = 'v';
inline constexpr int kTypeStruct = 'r';
inline constexpr int kTypeDictEntry = 'e';

// DBUS_TIMEOUT_USE_DEFAULT, DBUS_NAME_FLAG_* and DBUS_REQUEST_NAME_REPLY_*.
inline constexpr int kTimeoutDefault = -1;
// DBusDispatchStatus: DBUS_DISPATCH_DATA_REMAINS (the incoming queue holds a message).
inline constexpr int kDispatchDataRemains = 0;
inline constexpr unsigned kNameFlagAllowReplacement = 0x1;
inline constexpr unsigned kNameFlagReplaceExisting = 0x2;
inline constexpr unsigned kNameFlagDoNotQueue = 0x4;
inline constexpr int kRequestNamePrimaryOwner = 1;
inline constexpr int kRequestNameInQueue = 2;
inline constexpr int kRequestNameExists = 3;
inline constexpr int kRequestNameAlreadyOwner = 4;

// DBusError: a public struct (name and message, then libdbus's private bits and padding).
struct Error {
    const char* name;
    const char* message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void* padding1;
};

// DBusMessageIter: 72 bytes on LP64 and 56 on ILP32 (14 pointer-or-int fields), never larger than
// 16 pointers, which is what libdbus itself reserves on wider ABIs. A pointer-aligned buffer of 16
// pointers holds it without the header.
struct MessageIter {
    void* dummy[16];
};

// The libdbus-1 functions used, by their libdbus name without the dbus_ prefix.
struct Api {
    // Connections.
    DBusConnection* (*connection_open_private)(const char* address, Error* error);
    void (*connection_close)(DBusConnection* connection);
    void (*connection_unref)(DBusConnection* connection);
    Bool (*connection_get_unix_fd)(DBusConnection* connection, int* fd);
    Bool (*connection_read_write)(DBusConnection* connection, int timeoutMilliseconds);
    DBusMessage* (*connection_pop_message)(DBusConnection* connection);
    Bool (*connection_send)(DBusConnection* connection, DBusMessage* message, std::uint32_t* serial);
    DBusMessage* (*connection_send_with_reply_and_block)(DBusConnection* connection, DBusMessage* message,
                                                         int timeoutMilliseconds, Error* error);
    void (*connection_flush)(DBusConnection* connection);
    int (*connection_get_dispatch_status)(DBusConnection* connection);
    Bool (*connection_get_is_authenticated)(DBusConnection* connection);
    Bool (*connection_get_is_connected)(DBusConnection* connection);
    // The bus.
    Bool (*bus_set_unique_name)(DBusConnection* connection, const char* uniqueName);
    const char* (*bus_get_unique_name)(DBusConnection* connection);
    // Messages.
    DBusMessage* (*message_new_method_call)(const char* destination, const char* path, const char* iface,
                                            const char* method);
    DBusMessage* (*message_new_method_return)(DBusMessage* methodCall);
    DBusMessage* (*message_new_error)(DBusMessage* replyTo, const char* errorName, const char* errorMessage);
    DBusMessage* (*message_new_signal)(const char* path, const char* iface, const char* name);
    void (*message_unref)(DBusMessage* message);
    int (*message_get_type)(DBusMessage* message);
    const char* (*message_get_path)(DBusMessage* message);
    const char* (*message_get_interface)(DBusMessage* message);
    const char* (*message_get_member)(DBusMessage* message);
    const char* (*message_get_sender)(DBusMessage* message);
    const char* (*message_get_signature)(DBusMessage* message);
    std::uint32_t (*message_get_serial)(DBusMessage* message);
    void (*message_set_no_reply)(DBusMessage* message, Bool noReply);
    // Argument iterators.
    Bool (*message_iter_init)(DBusMessage* message, MessageIter* iter);
    void (*message_iter_init_append)(DBusMessage* message, MessageIter* iter);
    Bool (*message_iter_next)(MessageIter* iter);
    int (*message_iter_get_arg_type)(MessageIter* iter);
    int (*message_iter_get_element_type)(MessageIter* iter);
    void (*message_iter_get_basic)(MessageIter* iter, void* value);
    void (*message_iter_recurse)(MessageIter* iter, MessageIter* sub);
    Bool (*message_iter_append_basic)(MessageIter* iter, int type, const void* value);
    Bool (*message_iter_open_container)(MessageIter* iter, int type, const char* containedSignature,
                                        MessageIter* sub);
    Bool (*message_iter_close_container)(MessageIter* iter, MessageIter* sub);
    // Errors and threads.
    void (*error_init)(Error* error);
    void (*error_free)(Error* error);
    Bool (*error_is_set)(const Error* error);
    Bool (*threads_init_default)();
    // Memory and the machine id. try_get_local_machine_id (libdbus 1.12) is optional: null when the
    // library lacks it (localMachineId() is then empty).
    void (*free)(void* memory);
    char* (*try_get_local_machine_id)(Error* error);
};

// The function table, loaded once (thread-safe). Null when libdbus-1.so.3 or any symbol is
// missing: then there is no D-Bus anywhere.
const Api* api();

// The session bus address (DBUS_SESSION_BUS_ADDRESS), empty when unset.
std::string sessionAddress();
// The local machine id (org.freedesktop.DBus.Peer.GetMachineId's answer), empty when unknown.
std::string localMachineId();

// A message reference, released with message_unref.
struct MessageUnref {
    void operator()(DBusMessage* m) const;
};
using Message = std::unique_ptr<DBusMessage, MessageUnref>;

// How deep a Reader or Writer nests containers (the bridge's deepest is a(ua(so)): 4).
inline constexpr int kMaxDepth = 8;

// Reads a message's arguments in order. Each read checks the current argument's type: on a mismatch
// (or at the end) it returns false and moves nothing; on success it moves to the next argument.
// Strings and object paths point into the message: they live as long as it does.
class Reader {
public:
    explicit Reader(DBusMessage* message);
    // The current argument's type code (kTypeInvalid at the end of the current container).
    int type() const;
    // The current array's element type code.
    int elementType() const;
    bool atEnd() const { return type() == kTypeInvalid; }

    bool readU32(std::uint32_t& out);
    bool readI32(std::int32_t& out);
    bool readBool(bool& out);
    bool readDouble(double& out);
    bool readString(std::string_view& out);
    bool readObjectPath(std::string_view& out);

    // Into the current struct (or dict entry), array or variant; false (and nothing moves) when
    // the current argument is another type or kMaxDepth is reached.
    bool enterStruct();
    bool enterArray();
    bool enterVariant();
    // Out of the innermost container entered, to the argument after it.
    void leave();

private:
    bool enter(int want, int alsoWant);
    bool readBasic(int want, void* out);
    MessageIter* top() const { return &stack_[depth_]; }

    const Api* api_;
    mutable MessageIter stack_[kMaxDepth];
    int depth_ = 0;
};

// Appends arguments to a message. Containers open with begin* and close with end(); a container
// still open when the Writer goes away is closed then. beginArray and beginVariant take the
// element's or content's signature ("(so)", "{ss}", "d"); beginDict opens one entry of an array
// opened with "{..}". Strings that are not valid UTF-8 are written with U+FFFD for each bad byte
// (libdbus aborts on them otherwise), and an invalid object path is written as "/" and clears ok().
// Signatures are the caller's and must be valid.
class Writer {
public:
    explicit Writer(DBusMessage* message);
    ~Writer();
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    Writer& i16(std::int16_t v);
    Writer& u32(std::uint32_t v);
    Writer& i32(std::int32_t v);
    Writer& boolean(bool v);
    Writer& dbl(double v);
    Writer& str(std::string_view v);
    Writer& path(std::string_view v);

    Writer& beginStruct();
    Writer& beginArray(const char* elementSignature);
    Writer& beginDict();
    Writer& beginVariant(const char* contentSignature);
    Writer& end();

    // False after an append failed (out of memory, an invalid path, or nesting past kMaxDepth).
    bool ok() const { return ok_; }

private:
    Writer& basic(int type, const void* value);
    Writer& begin(int type, const char* signature);

    const Api* api_;
    MessageIter stack_[kMaxDepth];
    int depth_ = 0;
    int skipped_ = 0;  // containers not opened (failed or too deep): their contents are dropped
    bool ok_ = true;
    std::string scratch_;
};

// How long a call to the bus itself (Hello, AddMatch, RequestName) blocks at most. libdbus's own
// bus_register, bus_add_match and bus_request_name wait its default 25 s, so they are not used.
// Connection::open's authentication and Hello together are bounded by it too.
inline constexpr int kBusCallTimeoutMs = 5000;

// A private connection to a bus, registered with it (so it has a unique name). Closed and
// released on destruction. Used by one thread at a time.
class Connection {
public:
    // Null when libdbus is missing, the address is unreachable, or authentication or registration
    // fails or takes longer than timeoutMs in all. libdbus's blocking calls never time out while
    // authenticating, so open drives the handshake itself (connection_read_write in slices), then
    // sends the bus's Hello with what is left of timeoutMs and sets the unique name it answers
    // (bus_set_unique_name): a bus that accepts the connection and never answers costs at most
    // timeoutMs.
    static std::unique_ptr<Connection> open(std::string_view address, int timeoutMs = kBusCallTimeoutMs);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // The socket to poll for input (-1 if libdbus gives none).
    int fd() const { return fd_; }
    std::string_view uniqueName() const { return name_; }
    DBusConnection* raw() const { return conn_; }

    // The next incoming message, after reading and writing what the socket has ready without
    // blocking; null when none is queued. Poll fd() only after pop() returns null.
    Message pop();
    // Queues a message (false: out of memory); flush() blocks until the queue is written.
    bool send(DBusMessage* message);
    void flush();
    // Whether libdbus's incoming queue holds a message: a blocking call (flush, call) can read
    // messages off the socket into it, which poll() on fd() then never reports.
    bool hasQueued() const;
    // A method call's reply, blocking up to timeoutMs; null on an error reply, a timeout or a
    // disconnect, with the error's name in *errorName when given.
    Message call(DBusMessage* message, int timeoutMs, std::string* errorName = nullptr);
    // bus AddMatch, waiting for the bus's answer (up to kBusCallTimeoutMs).
    bool addMatch(const char* rule);
    // bus RequestName with kNameFlagDoNotQueue: a kRequestName* reply, or -1 on an error (or no
    // answer within kBusCallTimeoutMs).
    int requestName(const char* name);

private:
    Connection(const Api* a, DBusConnection* c);

    const Api* api_;
    DBusConnection* conn_;
    int fd_ = -1;
    std::string name_;
};

}  // namespace wb::native::detail::dbus
