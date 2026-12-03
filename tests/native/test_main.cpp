// The native tests' main. Before any test runs, it keeps every test off the developer's real
// D-Bus: unless WB_DBUS_TEST_SESSION=1 (set only by ctest's widgetbox_native_dbus, which runs the
// binary under dbus-run-session with tests/native/dbus-test-session.conf), it unsets
// DBUS_SESSION_BUS_ADDRESS and AT_SPI_BUS_ADDRESS. So no test, and no Platform a test constructs,
// reaches the real session or accessibility bus, where a screen reader may run; the `dbus` suite
// skips with a MESSAGE without them.
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
#if !defined(_WIN32)
    const char* session = std::getenv("WB_DBUS_TEST_SESSION");
    if (!session || std::strcmp(session, "1") != 0) {
        ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
        ::unsetenv("AT_SPI_BUS_ADDRESS");
    }
#endif
    doctest::Context context;
    context.applyCommandLine(argc, argv);
    return context.run();
}
