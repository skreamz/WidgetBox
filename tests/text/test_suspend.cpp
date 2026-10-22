#include <doctest/doctest.h>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

using wb::TestAccess;
using wb::test::registeredTextures;

namespace {

// A one-page atlas that a Label overflows, painted, then suspended. While suspended the label
// changes text and two frames are painted by hand (render() and prepareFrame() do nothing while
// suspended): each fonts().beginFrame() evicts the pages the previous paint grew, so atlas
// pages are destroyed, created and updated while the renderer sees none of it.
struct EvictedWhileSuspended {
  wb::test::RecordingRenderer r;
  wb::Context ctx;
  wb::Window* w = nullptr;
  EvictedWhileSuspended() {
    ctx.setRenderer(&r);
    wb::text::install(ctx, {.pageSize = 32, .maxPages = 1});
    w = &ctx.createWindow({.size{400, 100}});
    auto& label = w->root().add<wb::Label>("WidgetBox");
    ctx.update(0);
    ctx.render();
    ctx.suspend();
    label.setText("Quizzical jumbo");
    ctx.update(0);
    for (int frame = 0; frame < 2; ++frame) {
      ctx.fonts().beginFrame();
      ctx.paintWindow(*w);
    }
    ctx.resume();
  }
};

}  // namespace

TEST_CASE("eviction while suspended leaves every texture live after resume") {
  EvictedWhileSuspended s;
  // Every registry id is in the renderer with the registry's pixels, and nothing else is.
  CHECK(s.r.textures.size() == registeredTextures(s.ctx));
  for (const auto& [id, tex] : s.r.textures) {
    CAPTURE(static_cast<std::uint32_t>(id));
    CHECK(tex.pixels == TestAccess::texturePixels(s.ctx, id));
  }
}

TEST_CASE("every texture a draw list references after an eviction is live in the renderer") {
  EvictedWhileSuspended s;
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
