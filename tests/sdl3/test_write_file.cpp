// wb::sdl3::writeFile, read back through wb::sdl3::readFile, in this process's scratch folder.
#include <doctest/doctest.h>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <widgetbox/sdl3.hpp>

#include "scratch.hpp"

using namespace wb;

TEST_CASE("writeFile then readFile round-trips bytes") {
  const std::string path = test::scratchPath("write_file_round_trip.bin");
  std::vector<std::byte> bytes;
  for (int i = 0; i < 300; ++i) bytes.push_back(static_cast<std::byte>(i % 256));
  REQUIRE(sdl3::writeFile(path, bytes));
  const auto back = sdl3::readFile(path);
  REQUIRE(back.has_value());
  REQUIRE(back->size() == bytes.size());
  for (std::size_t i = 0; i < bytes.size(); ++i) CHECK(static_cast<std::byte>((*back)[i]) == bytes[i]);

  // A second write replaces the whole file, and an empty write leaves it empty.
  const std::vector<std::byte> shorter{std::byte{'a'}, std::byte{'b'}};
  REQUIRE(sdl3::writeFile(path, shorter));
  CHECK(sdl3::readFile(path) == std::string("ab"));
  REQUIRE(sdl3::writeFile(path, std::span<const std::byte>{}));
  CHECK(sdl3::readFile(path) == std::string());
}

TEST_CASE("writeFile fails on a missing directory") {
  const std::string path = test::scratchDir() + "/no_such_folder/file.bin";
  const std::vector<std::byte> bytes{std::byte{1}};
  CHECK_FALSE(sdl3::writeFile(path, bytes));
  CHECK_FALSE(sdl3::readFile(path).has_value());
}
