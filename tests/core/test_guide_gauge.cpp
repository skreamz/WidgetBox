// The gauge of docs/guides/custom-drawing.md: the guide shows the code compiled here, and it paints.
#include <doctest/doctest.h>

#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>

#include "guide_gauge.hpp"
#include "widgetbox/context.hpp"

namespace {

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(s, '\r');
    return s;
}

}  // namespace

TEST_CASE("the custom drawing guide's gauge is the code compiled here") {
    const std::string root = std::string(WB_EXAMPLES_DIR) + "/..";
    const std::string code = readText(root + "/tests/core/guide_gauge.hpp");
    const std::string guide = readText(root + "/docs/guides/custom-drawing.md");
    const std::size_t from = code.find("\nclass Gauge : public wb::Widget {\n");
    REQUIRE(from != std::string::npos);
    // The whole code block under "A gauge", fence to fence, so a cut or a stray line shows.
    const std::size_t section = guide.find("\n## 4. A gauge\n");
    REQUIRE(section != std::string::npos);
    const std::string fence = "\n```cpp\n";
    const std::size_t open = guide.find(fence, section);
    REQUIRE(open != std::string::npos);
    const std::size_t start = open + fence.size(), close = guide.find("\n```\n", start);
    REQUIRE(close != std::string::npos);
    CHECK(guide.substr(start, close + 1 - start) == code.substr(from + 1));
}

TEST_CASE("the custom drawing guide's gauge fills with its value") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 200}});
    auto& g = win.root().add<Gauge>(200.f);
    ctx.update(0);
    REQUIRE(g.bounds() == wb::Rect{0, 0, 200, 200});
    const auto primary = g.theme().tokens().palette.primary.packABGR();
    const auto vertices = [&] {
        std::size_t n = 0;
        for (const auto& v : ctx.paintWindow(win).vertices) n += v.color == primary;
        return n;
    };
    CHECK(vertices() == 0);  // at 0 only the dial, the needle and the text
    g.setValue(50);
    const std::size_t quarter = vertices();
    CHECK(quarter > 0);
    g.setValue(150);
    CHECK(vertices() > quarter);
    // Half way the needle points straight up.
    g.setValue(100);
    const auto text = g.theme().tokens().palette.text.packABGR();
    float top = 200, x = 0;
    for (const auto& v : ctx.paintWindow(win).vertices)
        if (v.color == text && v.pos.y < top) {
            top = v.pos.y;
            x = v.pos.x;
        }
    CHECK(top < 40);
    CHECK(x == doctest::Approx(100).epsilon(0.02));
}
