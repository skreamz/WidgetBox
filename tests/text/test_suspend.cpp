#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

using wb::TestAccess;
using wb::test::registeredTextures;

namespace {

// A one-page atlas that a Label overflows, painted, then suspended. While suspended the label
// changes text and two frames are painted by hand (render() and prepareFrame() do nothing while
// suspended): each fonts().beginFrame() evicts the pages the previous paint grew, so atlas
// pages are destroyed, created and updated while the renderer sees none of it. The tests
// REQUIRE that this happened (evictions, pagesCreated, pagesDestroyed), so they never pass
// vacuously.
struct EvictedWhileSuspended {
  wb::test::RecordingRenderer r;
  wb::Context ctx;
  wb::Window* w = nullptr;
  int evictions = 0;            // beginFrame calls that dropped pages while suspended
  bool pagesCreated = false;    // a page id that did not exist at suspend exists at resume
  bool pagesDestroyed = false;  // a page id that existed at suspend is gone at resume
  EvictedWhileSuspended() {
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx, {.pageSize = 32, .maxPages = 1});
    w = &ctx.createWindow({.size{400, 100}});
    auto& label = w->root().add<wb::Label>("WidgetBox");
    ctx.update(0);
    ctx.render();
    ctx.suspend();
    const std::vector<wb::TextureId> atSuspend(fs.pages().begin(), fs.pages().end());
    label.setText("Quizzical jumbo");
    ctx.update(0);
    for (int frame = 0; frame < 2; ++frame) {
      const std::size_t before = fs.pageCount();
      ctx.fonts().beginFrame();
      if (fs.pageCount() < before) ++evictions;
      ctx.paintWindow(*w);
    }
    const std::vector<wb::TextureId> atResume(fs.pages().begin(), fs.pages().end());
    const auto absent = [](const std::vector<wb::TextureId>& from, const std::vector<wb::TextureId>& in) {
      return std::ranges::any_of(from, [&](wb::TextureId id) { return std::ranges::find(in, id) == in.end(); });
    };
    pagesCreated = absent(atResume, atSuspend);
    pagesDestroyed = absent(atSuspend, atResume);
    ctx.resume();
  }
  void requireEvicted() const {
    REQUIRE(evictions >= 1);
    REQUIRE(pagesCreated);
    REQUIRE(pagesDestroyed);
  }
};

}  // namespace

TEST_CASE("eviction while suspended leaves every texture live after resume") {
  EvictedWhileSuspended s;
  s.requireEvicted();
  // Every registry id is in the renderer with the registry's pixels, and nothing else is.
  CHECK(s.r.textures.size() == registeredTextures(s.ctx));
  for (const auto& [id, tex] : s.r.textures) {
    CAPTURE(static_cast<std::uint32_t>(id));
    CHECK(tex.pixels == TestAccess::texturePixels(s.ctx, id));
  }
}

TEST_CASE("every texture a draw list references after an eviction is live in the renderer") {
  EvictedWhileSuspended s;
  s.requireEvicted();
  s.ctx.render();
  REQUIRE(!s.r.renderCalls.empty());
  REQUIRE(!s.r.renderCalls.back().empty());
  const wb::DrawList& dl = s.r.renderCalls.back()[0].drawList;
  REQUIRE(!dl.commands.empty());
  for (const auto& c : dl.commands) {
    CAPTURE(static_cast<std::uint32_t>(c.texture));
    CHECK(s.r.textures.contains(c.texture));
  }
}
