// The FileSystem interface's defaults and MemoryFileSystem (widgetbox/file_system.hpp).
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/file_system.hpp"

namespace {

const wb::FileInfo* findEntry(const wb::DirectoryListing& listing, const std::string& name) {
    for (const auto& e : listing.entries)
        if (e.name == name) return &e;
    return nullptr;
}

wb::DirectoryListing listNow(wb::FileSystem& fs, const std::string& path) {
    std::optional<wb::DirectoryListing> out;
    fs.listDirectory(path, [&](wb::DirectoryListing l) { out = std::move(l); });
    REQUIRE(out.has_value());
    return *out;
}

// A file system that implements only what it must, so the defaults are the base class's.
class MinimalFileSystem : public wb::FileSystem {
public:
    std::optional<wb::FileInfo> stat(std::string_view) override { return std::nullopt; }
    void listDirectory(std::string_view, std::function<void(wb::DirectoryListing)> done) override { done({}); }
};

}  // namespace

TEST_CASE("MemoryFileSystem lists a folder's entries with kinds and sizes") {
    wb::MemoryFileSystem fs;
    fs.addFile("/assets/tex/a.png", 1024).addFile("/assets/b.txt");
    const auto listing = listNow(fs, "/assets");
    CHECK(listing.ok);
    CHECK(listing.error.empty());
    REQUIRE(listing.entries.size() == 2);
    const auto* tex = findEntry(listing, "tex");
    REQUIRE(tex != nullptr);
    CHECK(tex->kind == wb::FileKind::Directory);
    const auto* b = findEntry(listing, "b.txt");
    REQUIRE(b != nullptr);
    CHECK(b->kind == wb::FileKind::File);
    CHECK(b->size == 0);
    CHECK_FALSE(b->modified.has_value());
    const auto texListing = listNow(fs, "/assets/tex");
    REQUIRE(texListing.entries.size() == 1);
    CHECK(texListing.entries[0].name == "a.png");
    CHECK(texListing.entries[0].size == 1024);
    CHECK(fs.listCount() == 2);

    const auto info = fs.stat("/assets/tex/a.png");
    REQUIRE(info.has_value());
    CHECK(info->name == "a.png");
    CHECK(info->kind == wb::FileKind::File);
    CHECK(info->size == 1024);
    const auto root = fs.stat("/");
    REQUIRE(root.has_value());
    CHECK(root->kind == wb::FileKind::Directory);
    CHECK(fs.stat("/assets/./tex/../b.txt").has_value());

    fs.addFile("/assets/.hidden", 5, 1234);
    const auto hidden = fs.stat("/assets/.hidden");
    REQUIRE(hidden.has_value());
    CHECK(hidden->hidden);
    CHECK(hidden->modified == std::optional<std::int64_t>{1234});

    CHECK(fs.remove("/assets/tex"));
    CHECK_FALSE(fs.stat("/assets/tex/a.png").has_value());
    CHECK_FALSE(fs.remove("/assets/tex"));
    CHECK_FALSE(fs.remove("/"));
    CHECK(listNow(fs, "/assets").entries.size() == 2);
}

TEST_CASE("listing a missing folder or one with an error fails with a message") {
    wb::MemoryFileSystem fs;
    fs.addDirectory("/locked").addFile("/file.txt");
    auto missing = listNow(fs, "/nope");
    CHECK_FALSE(missing.ok);
    CHECK(missing.error == "No such folder: /nope");
    CHECK(missing.entries.empty());
    CHECK_FALSE(fs.stat("/nope").has_value());

    auto onFile = listNow(fs, "/file.txt");
    CHECK_FALSE(onFile.ok);
    CHECK(onFile.error == "No such folder: /file.txt");

    fs.setListError("/locked", "Permission denied");
    auto locked = listNow(fs, "/locked");
    CHECK_FALSE(locked.ok);
    CHECK(locked.error == "Permission denied");
    fs.setListError("/locked", "");
    CHECK(listNow(fs, "/locked").ok);
}

TEST_CASE("a deferred listing answers on a later update") {
    wb::Context ctx;
    wb::MemoryFileSystem fs;
    fs.addFile("/a/b.txt", 3).setDeferred(&ctx);
    int calls = 0;
    std::optional<wb::DirectoryListing> got;
    fs.listDirectory("/a", [&](wb::DirectoryListing l) {
        ++calls;
        got = std::move(l);
    });
    CHECK(calls == 0);
    ctx.update(0);
    CHECK(calls == 1);
    REQUIRE(got.has_value());
    CHECK(got->ok);
    REQUIRE(got->entries.size() == 1);
    CHECK(got->entries[0].name == "b.txt");
    ctx.update(0);
    CHECK(calls == 1);

    fs.setDeferred(nullptr);
    fs.listDirectory("/a", [&](wb::DirectoryListing) { ++calls; });
    CHECK(calls == 2);
}

TEST_CASE("makeDirectory creates a folder and refuses an existing file") {
    wb::MemoryFileSystem fs;
    fs.addFile("/doc.txt");
    CHECK(fs.makeDirectory("/new"));
    const auto made = fs.stat("/new");
    REQUIRE(made.has_value());
    CHECK(made->kind == wb::FileKind::Directory);
    CHECK_FALSE(fs.makeDirectory("/doc.txt"));
    CHECK(fs.stat("/doc.txt")->kind == wb::FileKind::File);
    CHECK(fs.makeDirectory("/new"));  // an existing folder is fine
}

TEST_CASE("makeDirectory creates missing parents and refuses a file on the way") {
    wb::MemoryFileSystem fs;
    fs.addFile("/doc.txt");
    CHECK(fs.makeDirectory("/missing/child"));
    REQUIRE(fs.stat("/missing").has_value());
    CHECK(fs.stat("/missing")->kind == wb::FileKind::Directory);
    CHECK(fs.stat("/missing/child")->kind == wb::FileKind::Directory);
    CHECK_FALSE(fs.makeDirectory("/doc.txt/sub"));
    CHECK(fs.stat("/doc.txt")->kind == wb::FileKind::File);
    CHECK_FALSE(fs.stat("/doc.txt/sub").has_value());
    CHECK_FALSE(fs.makeDirectory("relative"));
}

TEST_CASE("addFile over an existing folder changes nothing") {
    wb::MemoryFileSystem fs;
    fs.addFile("/dir/inner.txt", 7);
    fs.addFile("/dir", 99).addFile("/dir/other.txt");
    const auto dir = fs.stat("/dir");
    REQUIRE(dir.has_value());
    CHECK(dir->kind == wb::FileKind::Directory);
    CHECK(fs.stat("/dir/inner.txt").has_value());
    CHECK(fs.stat("/dir/other.txt").has_value());
}

TEST_CASE("setListError keys are normalised paths") {
    wb::MemoryFileSystem fs;
    fs.addDirectory("/a/locked");
    fs.setListError("/a/../a/locked/", "Denied");
    CHECK(listNow(fs, "/a/locked").error == "Denied");
    CHECK(listNow(fs, "/a/./locked").error == "Denied");
    fs.setListError("/a/locked/.", "");
    CHECK(listNow(fs, "/a/locked").ok);
}

TEST_CASE("remove takes a nested file and keeps its siblings") {
    wb::MemoryFileSystem fs;
    fs.addFile("/a/b/c.txt").addFile("/a/b/d.txt");
    CHECK(fs.remove("/a/b/c.txt"));
    CHECK_FALSE(fs.stat("/a/b/c.txt").has_value());
    CHECK(fs.stat("/a/b/d.txt").has_value());
    CHECK_FALSE(fs.remove("/a/b/c.txt"));
    CHECK_FALSE(fs.remove("/a/b/d.txt/x"));
}

TEST_CASE("a deferred answer still arrives after the MemoryFileSystem is destroyed") {
    wb::Context ctx;
    int calls = 0;
    std::optional<wb::DirectoryListing> got;
    {
        auto fs = std::make_unique<wb::MemoryFileSystem>();
        fs->addFile("/x/y.txt").setDeferred(&ctx);
        fs->listDirectory("/x", [&](wb::DirectoryListing l) {
            ++calls;
            got = std::move(l);
        });
    }
    CHECK(calls == 0);
    ctx.update(0);
    CHECK(calls == 1);
    REQUIRE(got.has_value());
    CHECK(got->ok);
    REQUIRE(got->entries.size() == 1);
    CHECK(got->entries[0].name == "y.txt");
}

TEST_CASE("formatTime writes UTC by integer arithmetic") {
    MinimalFileSystem fs;
    CHECK(fs.formatTime(0) == "1970-01-01 00:00");
    CHECK(fs.formatTime(951782400) == "2000-02-29 00:00");
    CHECK(fs.formatTime(-86400) == "1969-12-31 00:00");
    CHECK(fs.formatTime(-1) == "1969-12-31 23:59");
    CHECK(fs.formatTime(1700000000) == "2023-11-14 22:13");
    CHECK_FALSE(fs.formatTime(INT64_MAX).empty());  // no overflow at the extremes (UBSan-clean)
    CHECK_FALSE(fs.formatTime(INT64_MIN).empty());
    wb::MemoryFileSystem memory;
    CHECK(memory.formatTime(0) == "1970-01-01 00:00");
}

TEST_CASE("the default system picker hook declines") {
    MinimalFileSystem fs;
    bool called = false;
    CHECK_FALSE(fs.showSystemPicker(wb::FileDialogOptions{}, [&](const wb::FileDialogResult&) { called = true; }));
    CHECK_FALSE(called);
    CHECK(fs.pathStyle() == wb::PathStyle::Posix);
    CHECK(fs.places().empty());
    CHECK_FALSE(fs.makeDirectory("/x"));

    wb::MemoryFileSystem memory;
    CHECK(memory.places().empty());
    memory.setPlaces({{"Root", "/"}});
    REQUIRE(memory.places().size() == 1);
    CHECK(memory.places()[0].label == "Root");
    CHECK_FALSE(memory.showSystemPicker(wb::FileDialogOptions{}, {}));
}
