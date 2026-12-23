// The media player's window in-process: a headless wb::App on the offscreen driver (test_main.cpp)
// and a real Player, reached through PlayerTest.
#include <cstddef>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/app.hpp>

#include "player.hpp"

namespace media_player::gui {

struct PlayerTest {
    Player& p;

    // A few loop steps: update (layout, the resized signals) and a headless frame.
    static void pump(wb::App& app) {
        for (int i = 0; i < 3; ++i) app.iterate(false);
    }
    std::vector<float> columns() const {
        std::vector<float> w;
        for (std::size_t i = 0; i < p.table_->columnCount(); ++i) w.push_back(p.table_->displayedColumnWidth(i));
        return w;
    }
    float bodyWidth() const { return p.table_->body().bounds().w; }
    bool albumShown() const { return p.albumPage_->visible(); }
    std::size_t shownAlbum() const { return p.shownAlbum_; }
    std::size_t albums() const { return p.library_.size(); }
    // As the sidebar's Recently played buttons do: pick the album, then show the library view.
    void selectAlbum(std::size_t album) { p.selectAlbum(album, false); }
    void showPage(Page page) { p.showPage(page, false); }
    const wb::GridView& grid() const { return *p.grid_; }
    float minCell() const { return p.minCell(); }
};

}  // namespace media_player::gui

using namespace media_player::gui;

TEST_CASE("an album picked while its page is hidden has its columns fitted when the page shows") {
    wb::App app{wb::AppOptions{.title = "media player test", .size = kWideSize, .headless = true}};
    Options o;
    o.exitAfter = true;  // no real-time playback driver
    Player player(app, o);
    PlayerTest t{player};
    PlayerTest::pump(app);
    REQUIRE(t.albumShown());
    const std::vector<float> opening = t.columns();
    const float body = t.bodyWidth();
    REQUIRE(body > 0);

    // An album whose columns, picked with its page showing, differ from the opening album's.
    std::size_t other = kOpeningAlbum;
    std::vector<float> wanted;
    for (std::size_t a = 0; a < t.albums() && other == kOpeningAlbum; ++a) {
        if (a == kOpeningAlbum) continue;
        t.selectAlbum(a);
        PlayerTest::pump(app);
        if (t.columns() != opening) {
            other = a;
            wanted = t.columns();
        }
    }
    REQUIRE(other != kOpeningAlbum);
    t.selectAlbum(kOpeningAlbum);
    PlayerTest::pump(app);
    REQUIRE(t.columns() == opening);

    // Now Playing hides the album page; the album is picked then, and the library view shown again.
    t.showPage(Page::NowPlaying);
    PlayerTest::pump(app);
    REQUIRE_FALSE(t.albumShown());
    t.selectAlbum(other);
    CHECK(t.shownAlbum() == other);
    t.showPage(Page::Library);
    PlayerTest::pump(app);
    REQUIRE(t.albumShown());
    // The page shows at the width it had, so no size change refits the table: the new album's
    // rows must have (FitContent refits on the model's reset).
    REQUIRE(t.bodyWidth() == doctest::Approx(body));
    CHECK(t.columns() == wanted);
}

TEST_CASE("the album grid's cells are at least its widest title and fill its row") {
    wb::App app{wb::AppOptions{.title = "media player test", .size = kWideSize, .headless = true}};
    Options o;
    o.exitAfter = true;
    Player player(app, o);
    PlayerTest t{player};
    PlayerTest::pump(app);
    const wb::GridView& grid = t.grid();
    REQUIRE(grid.columns() > 1);
    // The minimum is the measured widest title (never under kMinCell).
    CHECK(grid.minCellWidth() == t.minCell());
    CHECK(t.minCell() >= media_player::kMinCell);
    const wb::Insets pad = grid.style().padding;
    const float inner = grid.contentViewportSize().w - pad.left - pad.right;
    const auto columns = static_cast<float>(grid.columns());
    const float gap = grid.cellSpacing();
    CHECK(gap == media_player::kWideCellGap);
    CHECK(grid.cellBox().w >= t.minCell());
    CHECK(columns * grid.cellBox().w + (columns - 1) * gap == doctest::Approx(inner).epsilon(0.001));
    CHECK((columns + 1) * t.minCell() + columns * gap > inner);
    // Square art under one line of title: taller than wide.
    CHECK(grid.cellBox().h > grid.cellBox().w);
}
