#include "font_file.hpp"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace wb::text::detail {
namespace {

// The start of the mapped file of `size` bytes, or null.
const void* map(const std::filesystem::path& path, std::size_t size);
void unmap(const void* data, std::size_t size);

#ifdef _WIN32

const void* map(const std::filesystem::path& path, std::size_t size) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    const void* data = nullptr;
    LARGE_INTEGER now{};
    if (GetFileSizeEx(file, &now) && now.QuadPart == static_cast<LONGLONG>(size)) {
        if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            data = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(mapping);  // the view keeps it
        }
    }
    CloseHandle(file);
    return data;
}

void unmap(const void* data, std::size_t) { UnmapViewOfFile(data); }

#else

const void* map(const std::filesystem::path& path, std::size_t size) {
    // Not to wait for a pipe that took the file's place.
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (file < 0) return nullptr;
    void* data = MAP_FAILED;
    struct stat now{};
    // Asked once more: a read past the end of a file that has become shorter ends the process.
    if (::fstat(file, &now) == 0 && S_ISREG(now.st_mode) && now.st_size == static_cast<off_t>(size))
        data = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, file, 0);
    ::close(file);
    return data == MAP_FAILED ? nullptr : data;
}

void unmap(const void* data, std::size_t size) { ::munmap(const_cast<void*>(data), size); }

#endif

}  // namespace

std::unique_ptr<FontFile> FontFile::open(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) return nullptr;
    const std::uintmax_t length = std::filesystem::file_size(path, error);
    if (error || length == 0 || length > static_cast<std::uintmax_t>(INT_MAX)) return nullptr;
    const auto size = static_cast<std::size_t>(length);
    std::unique_ptr<FontFile> f(new FontFile());
    if (const void* const data = map(path, size)) {
        f->bytes_ = {static_cast<const std::byte*>(data), size};
        return f;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) return nullptr;
    try {
        f->copy_.resize(size);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    if (!in.read(reinterpret_cast<char*>(f->copy_.data()), static_cast<std::streamsize>(size))) return nullptr;
    f->bytes_ = f->copy_;
    return f;
}

FontFile::~FontFile() {
    if (copy_.empty() && !bytes_.empty()) unmap(bytes_.data(), bytes_.size());
}

}  // namespace wb::text::detail
