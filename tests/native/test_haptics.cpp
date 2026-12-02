// Haptics in widgetbox::native: the pure mappings and the coalescing front (haptics.cpp).
#include <doctest/doctest.h>

#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/native.hpp>

#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;

TEST_CASE("androidHapticConstant maps every kind at API 26 and 30") {
  // CLOCK_TICK 4, VIRTUAL_KEY 1, LONG_PRESS 0, REJECT 17 (API 30+).
  CHECK(androidHapticConstant(HapticFeedback::Selection, 26) == 4);
  CHECK(androidHapticConstant(HapticFeedback::Light, 26) == 1);
  CHECK(androidHapticConstant(HapticFeedback::Medium, 26) == 0);
  CHECK(androidHapticConstant(HapticFeedback::Heavy, 26) == 0);
  CHECK(androidHapticConstant(HapticFeedback::Heavy, 29) == 0);
  CHECK(androidHapticConstant(HapticFeedback::Selection, 30) == 4);
  CHECK(androidHapticConstant(HapticFeedback::Light, 30) == 1);
  CHECK(androidHapticConstant(HapticFeedback::Medium, 30) == 0);
  CHECK(androidHapticConstant(HapticFeedback::Heavy, 30) == 17);
  CHECK(androidHapticConstant(HapticFeedback::Heavy, 35) == 17);
}

TEST_CASE("appleHaptic maps every kind") {
  CHECK(appleHaptic(HapticFeedback::Selection) == AppleHaptic::Selection);
  CHECK(appleHaptic(HapticFeedback::Light) == AppleHaptic::ImpactLight);
  CHECK(appleHaptic(HapticFeedback::Medium) == AppleHaptic::ImpactMedium);
  CHECK(appleHaptic(HapticFeedback::Heavy) == AppleHaptic::ImpactHeavy);
}

TEST_CASE("haptics coalesce to one per kind per frame and drop while suspended") {
  using H = HapticFeedback;
  Context ctx;
  Platform p(ctx);
  std::vector<H> sent;
  nd::PlatformAccess::setHapticSink(p, [&](H f) { sent.push_back(f); });
  HapticsBackend& h = p.haptics();
  CHECK(&h == &p.haptics());

  // No window attached: dropped.
  h.perform(H::Medium);
  p.poll();
  CHECK(sent.empty());

  Window& w = ctx.createWindow({});
  p.attach(w, {HandleKind::X11, nullptr, nullptr});
  int wakes = 0;
  p.setWake([&] { ++wakes; });

  // Recorded, not sent, until poll; one wake for the batch.
  h.perform(H::Heavy);
  h.perform(H::Selection);
  h.perform(H::Selection);
  h.perform(H::Light);
  h.perform(H::Heavy);
  h.perform(H::Medium);
  h.perform(H::Selection);
  CHECK(sent.empty());
  CHECK(wakes == 1);
  CHECK(p.poll());
  CHECK(sent == std::vector<H>{H::Selection, H::Light, H::Medium, H::Heavy});
  sent.clear();
  CHECK_FALSE(p.poll());
  CHECK(sent.empty());

  // The next frame's requests wake again and are sent at the next poll.
  h.perform(H::Light);
  CHECK(wakes == 2);
  p.poll();
  CHECK(sent == std::vector<H>{H::Light});
  sent.clear();

  // Pending when the Context suspends: cleared, never sent, also not after resume.
  h.perform(H::Medium);
  ctx.suspend();
  p.poll();
  CHECK(sent.empty());
  ctx.resume();
  p.poll();
  CHECK(sent.empty());

  // Performed while suspended: dropped.
  ctx.suspend();
  h.perform(H::Heavy);
  ctx.resume();
  p.poll();
  CHECK(sent.empty());

  // Pending when the last window detaches: dropped.
  h.perform(H::Selection);
  p.detach(w);
  p.poll();
  CHECK(sent.empty());
  p.setWake(nullptr);
}
