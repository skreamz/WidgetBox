#pragma once
// Private: a font file's bytes.
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace wb::text::detail {

// A file mapped into memory, read-only, or its copy where it cannot be mapped.
class FontFile {
public:
    // Null for what is no file, is empty, cannot be read or does not fit into memory, and for one of 2 GB or
    // more. Never throws for them.
    static std::unique_ptr<FontFile> open(const std::filesystem::path& path);
    ~FontFile();
    FontFile(const FontFile&) = delete;
    FontFile& operator=(const FontFile&) = delete;

    std::span<const std::byte> bytes() const { return bytes_; }

private:
    FontFile() = default;
    std::span<const std::byte> bytes_;
    std::vector<std::byte> copy_;  // empty when the file is mapped
};

}  // namespace wb::text::detail
