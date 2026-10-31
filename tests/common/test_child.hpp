#pragma once

// The test child's behaviours, shared by widgetbox_test_child and (later) widgetbox_fake_lsp.
// Standard C++ only. runChildMode returns -1 when argv holds none of the flags (the caller then
// goes on with its own work), else the process exit code.
//   --echo          copy stdin to stdout line by line (flushed per line) until end of file, exit 0
//   --exit N        exit with code N
//   --stderr N      write N bytes to stderr (and echo stdin to stdout when --echo is also given)
//   --env NAME      print the value of NAME, or "<unset>"
//   --has-file NAME print "yes" or "no" for a file relative to the working directory
//   --hang          read and discard stdin until end of file, then wait forever (until killed)

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

inline int runChildMode(int argc, char** argv) {
  bool echo = false;
  bool hang = false;
  bool any = false;
  bool haveExit = false;
  int exitCode = 0;
  long stderrBytes = 0;
  const char* envName = nullptr;
  const char* fileName = nullptr;
  for (int i = 1; i < argc; ++i) {
    const char* a = argv[i];
    const bool more = i + 1 < argc;
    if (std::strcmp(a, "--echo") == 0) {
      echo = any = true;
    } else if (std::strcmp(a, "--hang") == 0) {
      hang = any = true;
    } else if (std::strcmp(a, "--exit") == 0 && more) {
      haveExit = any = true;
      exitCode = std::atoi(argv[++i]);
    } else if (std::strcmp(a, "--stderr") == 0 && more) {
      any = true;
      stderrBytes = std::atol(argv[++i]);
    } else if (std::strcmp(a, "--env") == 0 && more) {
      any = true;
      envName = argv[++i];
    } else if (std::strcmp(a, "--has-file") == 0 && more) {
      any = true;
      fileName = argv[++i];
    }
  }
  if (!any) return -1;
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
  _setmode(_fileno(stderr), _O_BINARY);
#endif
  if (stderrBytes > 0) {
    const std::string chunk(4096, 'e');
    for (long left = stderrBytes; left > 0;) {
      const std::size_t n = left < 4096 ? static_cast<std::size_t>(left) : 4096;
      std::fwrite(chunk.data(), 1, n, stderr);
      left -= static_cast<long>(n);
    }
    std::fflush(stderr);
  }
  if (envName) {
    const char* v = std::getenv(envName);
    std::fputs(v ? v : "<unset>", stdout);
    std::fflush(stdout);
  }
  if (fileName) {
    std::ifstream f(fileName, std::ios::binary);
    std::fputs(f.good() ? "yes" : "no", stdout);
    std::fflush(stdout);
  }
  if (echo) {
    // Line by line, flushed after each line, so a parent can write and read back before it
    // closes the input; a final partial line is copied at end of file.
    std::string line;
    for (int c; (c = std::getc(stdin)) != EOF;) {
      line += static_cast<char>(c);
      if (c == '\n') {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
        line.clear();
      }
    }
    if (!line.empty()) {
      std::fwrite(line.data(), 1, line.size(), stdout);
      std::fflush(stdout);
    }
  }
  if (hang) {
    while (std::getc(stdin) != EOF) {
    }
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
  }
  return haveExit ? exitCode : 0;
}
