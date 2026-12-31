// The two games on wb::App in docs/guides/game-ui.md, section 3: the guide shows the code that the
// renderers' own test programs compile and run.
#include <doctest/doctest.h>

#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>

namespace {

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(s, '\r');
    return s;
}

}  // namespace

TEST_CASE("the game UI guide's games are the code compiled in the renderers' tests") {
    const std::string root = std::string(WB_EXAMPLES_DIR) + "/..";
    const std::string guide = readText(root + "/docs/guides/game-ui.md");
    const std::string begin = "\n// guide: begin\n", end = "// guide: end\n", fence = "\n```cpp\n";
    std::size_t at = guide.find("\n## 3. ");
    REQUIRE(at != std::string::npos);
    for (const char* file : {"/tests/sdl3/gpu/test_gpu_game_ui_guide.cpp", "/tests/app_vulkan/test_game_ui_guide.cpp"}) {
        CAPTURE(file);
        const std::string code = readText(root + file);
        const std::size_t from = code.find(begin), to = code.find(end);
        REQUIRE(from != std::string::npos);
        REQUIRE(to != std::string::npos);
        // The section's next code block, fence to fence.
        at = guide.find(fence, at);
        REQUIRE(at != std::string::npos);
        const std::size_t start = at + fence.size();
        at = guide.find("\n```\n", start);
        REQUIRE(at != std::string::npos);
        CHECK(guide.substr(start, at + 1 - start) == code.substr(from + begin.size(), to - from - begin.size()));
    }
}
