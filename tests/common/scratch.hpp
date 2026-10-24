#pragma once

// Per-process scratch files under WB_TEST_TMP_DIR. ctest runs every doctest case as its own
// process, plus a whole-suite backstop entry, so two processes can run the same case at once:
// fixed file names would collide. Each process writes into its own subdirectory "p<pid>",
// which is emptied and removed when the process exits.

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace wb::test {

namespace detail {

struct ScratchDir {
    std::string path;
    std::vector<std::string> files;

    ScratchDir() {
#ifdef _WIN32
        path = std::string(WB_TEST_TMP_DIR) + "/p" + std::to_string(_getpid());
        _mkdir(path.c_str());
#else
        path = std::string(WB_TEST_TMP_DIR) + "/p" + std::to_string(getpid());
        mkdir(path.c_str(), 0700);
#endif
    }
    ~ScratchDir() {
        for (const std::string& f : files) std::remove(f.c_str());
#ifdef _WIN32
        _rmdir(path.c_str());
#else
        rmdir(path.c_str());
#endif
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
};

inline ScratchDir& scratch() {
    static ScratchDir dir;
    return dir;
}

}  // namespace detail

// This process's scratch directory (created on first use).
inline const std::string& scratchDir() { return detail::scratch().path; }

// A path in this process's scratch directory; the file is removed at exit.
inline std::string scratchPath(std::string_view name) {
    detail::ScratchDir& d = detail::scratch();
    std::string p = d.path + "/" + std::string(name);
    d.files.push_back(p);
    return p;
}

}  // namespace wb::test
