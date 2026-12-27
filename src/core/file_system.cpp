#include "widgetbox/file_system.hpp"

#include <utility>

#include "widgetbox/context.hpp"

namespace wb {

namespace {

// Floor division and its non-negative remainder (C++ division truncates toward zero).
std::int64_t floorDiv(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

void appendPadded(std::string& out, std::int64_t value, int width) {
    if (value < 0) {
        out += '-';
        value = -value;
    }
    const std::string digits = std::to_string(value);
    for (int i = static_cast<int>(digits.size()); i < width; ++i) out += '0';
    out += digits;
}

// Splits a normalised absolute Posix path into its names ("/" gives none).
std::vector<std::string_view> splitNames(std::string_view normalized) {
    std::vector<std::string_view> names;
    std::size_t i = 1;
    while (i < normalized.size()) {
        std::size_t j = normalized.find('/', i);
        if (j == std::string_view::npos) j = normalized.size();
        if (j > i) names.push_back(normalized.substr(i, j - i));
        i = j + 1;
    }
    return names;
}

// The normalised absolute Posix form of `path`, or nullopt for a relative path.
std::optional<std::string> absolute(std::string_view path) {
    if (!isAbsolutePath(path, PathStyle::Posix)) return std::nullopt;
    return normalizePath(path, PathStyle::Posix);
}

}  // namespace

std::string FileSystem::formatTime(std::int64_t unixSeconds) const {
    // Days since 1970-01-01 to a civil date (Howard Hinnant's days_from_civil inverse).
    const std::int64_t days = floorDiv(unixSeconds, 86400);
    std::int64_t secondsOfDay = unixSeconds % 86400;  // not unixSeconds - days * 86400: overflows at INT64_MIN
    if (secondsOfDay < 0) secondsOfDay += 86400;
    const std::int64_t z = days + 719468;
    const std::int64_t era = floorDiv(z, 146097);
    const std::int64_t doe = z - era * 146097;                                   // [0, 146096]
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;  // [0, 399]
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);             // [0, 365]
    const std::int64_t mp = (5 * doy + 2) / 153;                                  // [0, 11]
    const std::int64_t day = doy - (153 * mp + 2) / 5 + 1;                        // [1, 31]
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;                         // [1, 12]
    const std::int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);

    std::string out;
    appendPadded(out, year, 4);
    out += '-';
    appendPadded(out, month, 2);
    out += '-';
    appendPadded(out, day, 2);
    out += ' ';
    appendPadded(out, secondsOfDay / 3600, 2);
    out += ':';
    appendPadded(out, secondsOfDay % 3600 / 60, 2);
    return out;
}

struct MemoryFileSystem::Node {
    FileKind kind = FileKind::Directory;
    std::uint64_t size = 0;
    std::optional<std::int64_t> modified{};
    std::map<std::string, std::unique_ptr<Node>, std::less<>> children;
};

MemoryFileSystem::MemoryFileSystem() : root_(std::make_unique<Node>()) {}

MemoryFileSystem::~MemoryFileSystem() = default;

MemoryFileSystem::Node* MemoryFileSystem::find(std::string_view path) {
    const auto normalized = absolute(path);
    if (!normalized) return nullptr;
    Node* node = root_.get();
    for (std::string_view name : splitNames(*normalized)) {
        if (node->kind != FileKind::Directory) return nullptr;
        const auto it = node->children.find(name);
        if (it == node->children.end()) return nullptr;
        node = it->second.get();
    }
    return node;
}

MemoryFileSystem::Node* MemoryFileSystem::ensureDirectory(const std::string& normalized) {
    Node* node = root_.get();
    for (std::string_view name : splitNames(normalized)) {
        auto it = node->children.find(name);
        if (it == node->children.end()) {
            it = node->children.emplace(std::string(name), std::make_unique<Node>()).first;
        } else if (it->second->kind != FileKind::Directory) {
            it->second = std::make_unique<Node>();
        }
        node = it->second.get();
    }
    return node;
}

MemoryFileSystem& MemoryFileSystem::addDirectory(std::string_view path) {
    if (const auto normalized = absolute(path)) ensureDirectory(*normalized);
    return *this;
}

MemoryFileSystem& MemoryFileSystem::addFile(std::string_view path, std::uint64_t size,
                                            std::optional<std::int64_t> modified) {
    const auto normalized = absolute(path);
    if (!normalized || *normalized == "/") return *this;
    if (const Node* existing = find(*normalized); existing && existing->kind == FileKind::Directory) return *this;
    Node* parent = ensureDirectory(parentPath(*normalized, PathStyle::Posix));
    auto node = std::make_unique<Node>();
    node->kind = FileKind::File;
    node->size = size;
    node->modified = modified;
    parent->children.insert_or_assign(std::string(fileName(*normalized, PathStyle::Posix)), std::move(node));
    return *this;
}

bool MemoryFileSystem::remove(std::string_view path) {
    const auto normalized = absolute(path);
    if (!normalized || *normalized == "/") return false;
    Node* parent = find(parentPath(*normalized, PathStyle::Posix));
    if (!parent || parent->kind != FileKind::Directory) return false;
    // A std::string key: heterogeneous erase (C++23) is missing from NDK r30's libc++.
    return parent->children.erase(std::string(fileName(*normalized, PathStyle::Posix))) > 0;
}

MemoryFileSystem& MemoryFileSystem::setListError(std::string_view path, std::string message) {
    const std::string key = absolute(path).value_or(std::string(path));
    if (message.empty())
        listErrors_.erase(key);
    else
        listErrors_[key] = std::move(message);
    return *this;
}

MemoryFileSystem& MemoryFileSystem::setDeferred(Context* ctx) {
    deferred_ = ctx;
    return *this;
}

MemoryFileSystem& MemoryFileSystem::setPlaces(std::vector<FilePlace> places) {
    places_ = std::move(places);
    return *this;
}

std::size_t MemoryFileSystem::listCount() const { return listCount_; }

std::vector<FilePlace> MemoryFileSystem::places() { return places_; }

std::optional<FileInfo> MemoryFileSystem::stat(std::string_view path) {
    const Node* node = find(path);
    if (!node) return std::nullopt;
    FileInfo info;
    const std::string normalized = normalizePath(path, PathStyle::Posix);
    info.name = std::string(fileName(normalized, PathStyle::Posix));
    info.kind = node->kind;
    info.size = node->size;
    info.modified = node->modified;
    info.hidden = !info.name.empty() && info.name.front() == '.';
    return info;
}

void MemoryFileSystem::listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) {
    ++listCount_;
    DirectoryListing listing;
    const std::string key = absolute(path).value_or(std::string(path));
    const Node* node = find(path);
    if (const auto it = listErrors_.find(key); it != listErrors_.end()) {
        listing.error = it->second;
    } else if (!node || node->kind != FileKind::Directory) {
        listing.error = "No such folder: " + std::string(path);
        listing.code = FileError::NotFound;
    } else {
        listing.ok = true;
        listing.entries.reserve(node->children.size());
        for (const auto& [name, child] : node->children) {
            FileInfo info;
            info.name = name;
            info.kind = child->kind;
            info.size = child->size;
            info.modified = child->modified;
            info.hidden = !name.empty() && name.front() == '.';
            listing.entries.push_back(std::move(info));
        }
    }
    if (!done) return;
    if (deferred_) {
        deferred_->post([onDone = std::move(done), result = std::move(listing)]() mutable {
            onDone(std::move(result));
        });
    } else {
        done(std::move(listing));
    }
}

bool MemoryFileSystem::makeDirectory(std::string_view path) {
    const auto normalized = absolute(path);
    if (!normalized) return false;
    // Refuse before creating anything: a file at the path or at any parent.
    const Node* node = root_.get();
    for (std::string_view name : splitNames(*normalized)) {
        const auto it = node->children.find(name);
        if (it == node->children.end()) break;
        node = it->second.get();
        if (node->kind != FileKind::Directory) return false;
    }
    ensureDirectory(*normalized);
    return true;
}

}  // namespace wb
