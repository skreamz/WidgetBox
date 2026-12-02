// The document picker (iOS's system picker: native::showDocumentPicker) over a fake show hook
// that records the request and answers as the native module would.
#include <doctest/doctest.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/sdl3.hpp>

#include "file_picker.hpp"

using namespace wb;

namespace {

// A picker over a fake show hook; `answers` collects what finish was called with.
struct DocHarness {
  int shows = 0;
  bool take = true;  // what the fake show returns
  FileDialogMode mode = FileDialogMode::Open;
  std::vector<std::string> extensions;
  sdl3::detail::DocumentPickerHooks::Done done;
  std::vector<FileDialogResult> answers;
  std::vector<std::string> taken;    // paths the fake exists hook reports
  std::vector<std::string> checked;  // paths it was asked about
  std::unique_ptr<sdl3::detail::PickerImpl> picker;

  DocHarness() {
    sdl3::detail::DocumentPickerHooks hooks;
    hooks.exists = [this](const std::string& path) {
      checked.push_back(path);
      for (const std::string& t : taken)
        if (t == path) return true;
      return false;
    };
    hooks.show = [this](FileDialogMode m, std::vector<std::string> exts, sdl3::detail::DocumentPickerHooks::Done d) {
      ++shows;
      mode = m;
      extensions = std::move(exts);
      if (!take) return false;
      done = std::move(d);
      return true;
    };
    picker = sdl3::detail::makeDocumentPicker(std::move(hooks));
  }
  bool start(const FileDialogOptions& o) {
    return picker->start(o, [this](FileDialogResult r) { answers.push_back(std::move(r)); });
  }
  void answer(bool accepted, std::vector<std::string> paths) {
    REQUIRE(done);
    auto d = std::move(done);
    done = nullptr;
    d(accepted, std::move(paths));
  }
};

FileDialogOptions docMode(FileDialogMode mode) {
  FileDialogOptions o;
  o.mode = mode;
  return o;
}

}  // namespace

TEST_CASE("the document picker asks for files with the selected filter's extensions") {
  DocHarness h;
  FileDialogOptions o = docMode(FileDialogMode::OpenMultiple);
  o.filters = {{"Images", {"*.PNG", "*.jpg"}}, {"Text", {"*.txt"}}};
  REQUIRE(h.start(o));
  CHECK(h.mode == FileDialogMode::OpenMultiple);
  CHECK(h.extensions == std::vector<std::string>{"png", "jpg"});
  h.answer(true, {"/p/a.png", "/p/b.jpg"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/p/a.png", "/p/b.jpg"});
  CHECK(h.answers[0].filterIndex == 0);

  o.mode = FileDialogMode::Open;
  o.filterIndex = 1;
  REQUIRE(h.start(o));
  CHECK(h.mode == FileDialogMode::Open);
  CHECK(h.extensions == std::vector<std::string>{"txt"});
  h.answer(true, {"/p/c.txt"});
  REQUIRE(h.answers.size() == 2);
  CHECK(h.answers[1].paths == std::vector<std::string>{"/p/c.txt"});
  CHECK(h.answers[1].filterIndex == 1);

  // No filters: any type.
  REQUIRE(h.start(docMode(FileDialogMode::Open)));
  CHECK(h.extensions.empty());
  h.answer(false, {});
}

TEST_CASE("the document picker saves into a picked folder under the default name") {
  DocHarness h;
  FileDialogOptions save = docMode(FileDialogMode::Save);
  save.defaultName = "wb_smoke.txt";
  save.filters = {{"Text", {"*.txt"}}};
  REQUIRE(h.start(save));
  CHECK(h.mode == FileDialogMode::Save);
  CHECK(h.extensions.empty());  // a folder picker: no file types
  h.answer(true, {"/private/var/mobile/Docs/"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/private/var/mobile/Docs/wb_smoke.txt"});
}

TEST_CASE("the document picker declines Save without a default name") {
  DocHarness h;
  CHECK_FALSE(h.start(docMode(FileDialogMode::Save)));
  CHECK(h.shows == 0);
  CHECK(h.answers.empty());
}

TEST_CASE("the document picker declines a Save name that is not a plain name") {
  DocHarness h;
  for (const char* name : {"a/b.txt", "../x.txt", "a\\b.txt", ".", "..", "  ", "/"}) {
    CAPTURE(name);
    FileDialogOptions save = docMode(FileDialogMode::Save);
    save.defaultName = name;
    CHECK_FALSE(h.start(save));
  }
  CHECK(h.shows == 0);
  CHECK(h.answers.empty());
}

TEST_CASE("the document picker saves under a free default name as is") {
  DocHarness h;
  h.taken = {"/d/other.txt"};
  FileDialogOptions save = docMode(FileDialogMode::Save);
  save.defaultName = "notes.txt";
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/d/notes.txt"});
  CHECK(h.checked == std::vector<std::string>{"/d/notes.txt"});
}

TEST_CASE("the document picker numbers a taken Save name instead of overwriting it") {
  DocHarness h;
  h.taken = {"/d/notes.txt"};
  FileDialogOptions save = docMode(FileDialogMode::Save);
  save.defaultName = "notes.txt";
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/d/notes (1).txt"});

  h.taken.push_back("/d/notes (1).txt");
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  REQUIRE(h.answers.size() == 2);
  CHECK(h.answers[1].paths == std::vector<std::string>{"/d/notes (2).txt"});

  // The extension is from the last dot; a leading dot is not one.
  h.taken = {"/d/a.tar.gz", "/d/.profile", "/d/README"};
  save.defaultName = "a.tar.gz";
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  save.defaultName = ".profile";
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  save.defaultName = "README";
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  REQUIRE(h.answers.size() == 5);
  CHECK(h.answers[2].paths == std::vector<std::string>{"/d/a.tar (1).gz"});
  CHECK(h.answers[3].paths == std::vector<std::string>{"/d/.profile (1)"});
  CHECK(h.answers[4].paths == std::vector<std::string>{"/d/README (1)"});
}

TEST_CASE("the document picker overwrites a taken Save name without confirmOverwrite") {
  DocHarness h;
  h.taken = {"/d/notes.txt"};
  FileDialogOptions save = docMode(FileDialogMode::Save);
  save.defaultName = "notes.txt";
  save.confirmOverwrite = false;
  REQUIRE(h.start(save));
  h.answer(true, {"/d"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/d/notes.txt"});
  CHECK(h.checked.empty());
}

TEST_CASE("the document picker answers a picked folder for SelectFolder") {
  DocHarness h;
  FileDialogOptions o = docMode(FileDialogMode::SelectFolder);
  o.filters = {{"Text", {"*.txt"}}};
  REQUIRE(h.start(o));
  CHECK(h.mode == FileDialogMode::SelectFolder);
  CHECK(h.extensions.empty());
  h.answer(true, {"/p/folder"});
  REQUIRE(h.answers.size() == 1);
  CHECK(h.answers[0].accepted);
  CHECK(h.answers[0].paths == std::vector<std::string>{"/p/folder"});
}

TEST_CASE("a cancelled or empty document picker answer is not accepted and has no paths") {
  DocHarness h;
  REQUIRE(h.start(docMode(FileDialogMode::Open)));
  h.answer(false, {"/ignored"});
  REQUIRE(h.start(docMode(FileDialogMode::SelectFolder)));
  h.answer(true, {});
  FileDialogOptions save = docMode(FileDialogMode::Save);
  save.defaultName = "x.txt";
  REQUIRE(h.start(save));
  h.answer(false, {});
  REQUIRE(h.answers.size() == 3);
  for (const FileDialogResult& r : h.answers) {
    CHECK_FALSE(r.accepted);
    CHECK(r.paths.empty());
  }
}

TEST_CASE("a document picker that cannot present declines, and one with no show hook too") {
  DocHarness h;
  h.take = false;
  CHECK_FALSE(h.start(docMode(FileDialogMode::Open)));
  CHECK(h.shows == 1);
  CHECK(h.answers.empty());

  auto bare = sdl3::detail::makeDocumentPicker({});
  CHECK_FALSE(bare->start(docMode(FileDialogMode::Open), [](FileDialogResult) {}));
}

TEST_CASE("a document picker answer reaches done through the FileSystem's post") {
  Context ctx;
  auto link = std::make_shared<sdl3::detail::ContextLink>(ctx);
  sdl3::FileSystem fs;
  fs.setContextLink(link);
  sdl3::detail::DocumentPickerHooks::Done held;
  sdl3::detail::DocumentPickerHooks hooks;
  hooks.show = [&held](FileDialogMode, std::vector<std::string>, sdl3::detail::DocumentPickerHooks::Done d) {
    held = std::move(d);
    return true;
  };
  fs.setSystemPicker(sdl3::detail::makeDocumentPicker(std::move(hooks)));
  int calls = 0;
  FileDialogResult got;
  REQUIRE(fs.showSystemPicker(docMode(FileDialogMode::SelectFolder), [&](const FileDialogResult& r) {
    ++calls;
    got = r;
  }));
  REQUIRE(held);
  held(true, {"/p/f"});
  CHECK(calls == 0);  // posted, even on the UI thread
  ctx.update(0);
  CHECK(calls == 1);
  CHECK(got.accepted);
  CHECK(got.paths == std::vector<std::string>{"/p/f"});
}
