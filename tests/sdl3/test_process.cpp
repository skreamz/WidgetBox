#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/process.hpp>
#include <widgetbox/sdl3.hpp>

#include "scratch.hpp"

#ifndef _WIN32
#include <sys/wait.h>
#endif

// ThreadSanitizer starts its symbolizer as a child of this process once it symbolizes a report,
// suppressed ones included (tests/sanitizers/tsan.supp: libdbus inside SDL_Init/SDL_Quit), so
// waitpid(-1) is not a test of our own children there.
#if defined(__SANITIZE_THREAD__)
#define WB_TEST_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define WB_TEST_UNDER_TSAN 1
#endif
#endif

using namespace wb;

namespace {

constexpr Uint64 kDeadlineMs = 10000;  // a failure guard only, never an asserted timing

std::unique_ptr<ChildProcess> launch(std::vector<std::string> args, bool captureStderr = false,
                                     std::vector<std::string> environment = {}, std::string cwd = {}) {
  sdl3::ProcessLauncher launcher;
  ProcessSpec spec;
  spec.args = {WB_TEST_CHILD};
  for (auto& a : args) spec.args.push_back(std::move(a));
  spec.captureStderr = captureStderr;
  spec.environment = std::move(environment);
  spec.workingDirectory = std::move(cwd);
  std::string err;
  auto child = launcher.start(spec, &err);
  INFO("start error: " << err);
  REQUIRE(child);
  return child;
}

std::span<const std::byte> bytesOf(std::string_view s) {
  return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}

// Polls until Closed or Error, appending the bytes of every result including the closing one.
std::string readAll(ChildProcess& child, bool err = false) {
  std::string out;
  const Uint64 deadline = SDL_GetTicks() + kDeadlineMs;
  std::byte buf[4096];
  for (;;) {
    const IoResult r = err ? child.readError(buf) : child.read(buf);
    out.append(reinterpret_cast<const char*>(buf), r.bytes);
    if (r.status == IoStatus::Closed || r.status == IoStatus::Error) return out;
    if (SDL_GetTicks() > deadline) {
      FAIL("readAll timed out");
      return out;
    }
    if (r.status == IoStatus::NotReady) SDL_Delay(1);
  }
}

std::optional<int> waitExit(ChildProcess& child) {
  const Uint64 deadline = SDL_GetTicks() + kDeadlineMs;
  for (;;) {
    if (auto c = child.exitCode()) return c;
    if (SDL_GetTicks() > deadline) return std::nullopt;
    SDL_Delay(1);
  }
}

}  // namespace

TEST_CASE("a child echoes its input until the input closes") {
  auto child = launch({"--echo"});
  CHECK(child->write(bytesOf("hello\n")).bytes == 6);
  {
    // The echo arrives before the input closes (line-buffered child).
    std::string early;
    std::byte buf[16];
    const Uint64 deadline = SDL_GetTicks() + kDeadlineMs;
    while (early.size() < 6 && SDL_GetTicks() < deadline) {
      const IoResult r = child->read(buf);
      early.append(reinterpret_cast<const char*>(buf), r.bytes);
      if (r.status == IoStatus::NotReady) SDL_Delay(1);
      else if (r.status != IoStatus::Ok) break;
    }
    CHECK(early == "hello\n");
  }
  child->closeInput();
  CHECK(readAll(*child).empty());
  CHECK(waitExit(*child) == 0);
}

TEST_CASE("reads report NotReady without blocking") {
  auto child = launch({"--echo"});
  std::byte buf[16];
  const IoResult r = child->read(buf);
  CHECK(r.bytes == 0);
  CHECK(r.status == IoStatus::NotReady);
}

TEST_CASE("the exit code is reported") {
  auto child = launch({"--exit", "7"});
  CHECK(waitExit(*child) == 7);
}

TEST_CASE("a write to an exited child reports Error, never blocking") {
  auto child = launch({"--exit", "0"});
  REQUIRE(waitExit(*child) == 0);
  const IoResult r = child->write(bytesOf("x"));
  CHECK((r.status == IoStatus::Error || r.status == IoStatus::Closed));
  CHECK(r.bytes == 0);
}

TEST_CASE("a write after closeInput reports Error") {
  auto child = launch({"--echo"});
  child->closeInput();
  child->closeInput();
  CHECK(child->write(bytesOf("x")).status == IoStatus::Error);
}

TEST_CASE("stderr is captured only when asked") {
  {
    auto child = launch({"--echo", "--stderr", "100000"}, true);
    CHECK(child->write(bytesOf("out")).bytes == 3);
    child->closeInput();
    CHECK(readAll(*child, true).size() == 100000);
    CHECK(readAll(*child) == "out");
    CHECK(waitExit(*child) == 0);
  }
  {
    auto child = launch({"--echo", "--stderr", "100000"}, false);
    std::byte buf[8];
    CHECK(child->readError(buf).status == IoStatus::Closed);
    child->closeInput();
    CHECK(readAll(*child).empty());
    CHECK(waitExit(*child) == 0);  // no pipe filled: the child ran to completion
  }
}

TEST_CASE("environment entries and the working directory reach the child") {
  {
    auto child = launch({"--env", "WB_X"}, false, {"WB_X=42"});
    CHECK_FALSE(SDL_getenv("WB_X"));  // the entry never reaches our own environment
    CHECK(readAll(*child) == "42");
  }
  {
    auto child = launch({"--env", "WB_X_UNSET_BY_TEST"});
    CHECK(readAll(*child) == "<unset>");
  }
  {
    const std::string dir = wb::test::scratchPath("proc-cwd");
    SDL_CreateDirectory(dir.c_str());
    const std::string marker = dir + "/marker.txt";
    SDL_IOStream* f = SDL_IOFromFile(marker.c_str(), "wb");
    REQUIRE(f);
    SDL_CloseIO(f);
    auto child = launch({"--has-file", "marker.txt"}, false, {}, dir);  // dir is absolute (under WB_TEST_TMP_DIR)
    CHECK(readAll(*child) == "yes");
    auto other = launch({"--has-file", "marker.txt"});  // our own cwd has none
    CHECK(readAll(*other) == "no");
    SDL_RemovePath(marker.c_str());
    SDL_RemovePath(dir.c_str());
  }
}

TEST_CASE("a missing program fails with a message") {
  sdl3::ProcessLauncher launcher;
  std::string err;
  ProcessSpec missing;
  missing.args = {"widgetbox-no-such-program"};
  CHECK_FALSE(launcher.start(missing, &err));
  CHECK_FALSE(err.empty());
  CHECK_FALSE(launcher.start(ProcessSpec{}, nullptr));
}

TEST_CASE("kill and destruction reap a running child") {
  auto child = launch({"--echo"});
  CHECK_FALSE(child->exitCode().has_value());
  child->kill(true);
  const auto code = waitExit(*child);
  REQUIRE(code.has_value());
  CHECK(*code != 0);
  auto another = launch({"--echo"});
  another.reset();
#if !defined(_WIN32) && !defined(WB_TEST_UNDER_TSAN)
  // Destruction reaped it: this process has no child left, running or zombie (every other case
  // destroys its children too), so waitpid reports ECHILD.
  int status = 0;
  CHECK(waitpid(-1, &status, WNOHANG) == -1);
  CHECK(errno == ECHILD);
#endif
}

TEST_CASE("a full input pipe makes write partial or NotReady, never blocking") {
  auto child = launch({"--echo"});
  const std::string chunk(64 * 1024, 'x');
  bool limited = false;
  for (int i = 0; i < 128 && !limited; ++i) {  // 8 MB
    const IoResult r = child->write(bytesOf(chunk));
    if (r.bytes < chunk.size() || r.status == IoStatus::NotReady) limited = true;
    REQUIRE(r.status != IoStatus::Error);
  }
  CHECK(limited);
}

TEST_CASE("App provides the launcher") {
  AppOptions options;
  options.headless = true;
  App app(options);
  auto launcher = app.processLauncher();
  REQUIRE(launcher);
  CHECK(launcher->supported());
  CHECK(app.processLauncher() == launcher);
}

TEST_CASE("a child outliving the App stays safe to use and destroy") {
  // A transport can outlive the App on a detached thread (an LSP client gave up waiting for a
  // child it could not reap). After SDL_Quit the child's pipes read as ended, writes fail, and
  // kill, the reap and the destructor touch nothing SDL released.
  std::unique_ptr<ChildProcess> child;
  {
    AppOptions options;
    options.headless = true;
    App app(options);
    ProcessSpec spec;
    spec.args = {WB_TEST_CHILD, "--echo"};
    spec.captureStderr = true;
    child = app.processLauncher()->start(spec);
    REQUIRE(child);
    REQUIRE(child->write(bytesOf("before\n")).status == IoStatus::Ok);
    std::string got;
    const Uint64 deadline = SDL_GetTicks() + kDeadlineMs;
    while (got.find('\n') == std::string::npos && SDL_GetTicks() < deadline) {
      std::byte buf[64];
      const IoResult r = child->read(buf);
      got.append(reinterpret_cast<const char*>(buf), r.bytes);
      if (r.bytes == 0) SDL_Delay(1);
    }
    CHECK(got == "before\n");
  }  // ~App: SDL_Quit with the child still running
  std::thread other([&] {
    std::byte buf[16];
    const IoResult r = child->read(buf);
    CHECK(r.bytes == 0);
    CHECK(r.status == IoStatus::Closed);
    CHECK(child->readError(buf).status == IoStatus::Closed);
    CHECK(child->write(bytesOf("after\n")).status == IoStatus::Error);
    child->closeInput();
    child->kill(true);
    CHECK(waitExit(*child).has_value());
    // This thread is the test's own: it ends its use of SDL (reaping after SDL_Quit sets SDL
    // errors here, which only this frees).
    child->releaseThreadResources();
    CHECK(child->read(buf).status == IoStatus::Closed);
    child.reset();
  });
  other.join();
}

TEST_CASE("releaseThreadResources frees a host thread's SDL state with SDL never initialized") {
  // No App: SDL has no main thread recorded (run alone, as ctest does, SDL was never started).
  // A write to an exited child sets an SDL error on the host thread; releasing frees it.
  sdl3::ProcessLauncher launcher;
  for (int i = 0; i < 3; ++i) {
    std::thread host([&] {
      ProcessSpec spec;
      spec.args = {WB_TEST_CHILD, "--exit", "0"};
      auto child = launcher.start(spec);
      REQUIRE(child);
      CHECK(waitExit(*child).has_value());
      std::byte b[4]{};
      for (int k = 0; k < 3; ++k) CHECK(child->write(b).status == IoStatus::Error);  // EPIPE
      child->releaseThreadResources();
      CHECK(child->write(b).status == IoStatus::Error);
      CHECK(child->read(b).status == IoStatus::Closed);
      child->closeInput();
      child->kill(true);
      CHECK(child->exitCode() == 0);
    });
    host.join();
  }
}
