// Haptics: the pure mappings every platform file uses and the coalescing front of
// Platform::haptics(). No OS call here.
#include <widgetbox/native.hpp>

#include <cstddef>
#include <functional>

#include <widgetbox/context.hpp>

#include "native_detail.hpp"

namespace wb::native {

int androidHapticConstant(HapticFeedback f, int sdkInt) {
  // android.view.HapticFeedbackConstants.
  constexpr int kLongPress = 0, kVirtualKey = 1, kClockTick = 4, kReject = 17;
  switch (f) {
    case HapticFeedback::Selection: return kClockTick;
    case HapticFeedback::Light: return kVirtualKey;
    case HapticFeedback::Medium: return kLongPress;
    case HapticFeedback::Heavy: return sdkInt >= 30 ? kReject : kLongPress;
  }
  return kLongPress;
}

AppleHaptic appleHaptic(HapticFeedback f) {
  switch (f) {
    case HapticFeedback::Selection: return AppleHaptic::Selection;
    case HapticFeedback::Light: return AppleHaptic::ImpactLight;
    case HapticFeedback::Medium: return AppleHaptic::ImpactMedium;
    case HapticFeedback::Heavy: return AppleHaptic::ImpactHeavy;
  }
  return AppleHaptic::ImpactMedium;
}

namespace detail {

void HapticsFront::perform(HapticFeedback f) {
  const auto i = static_cast<std::size_t>(f);
  if (i >= 4 || ctx_.suspended() || !shared_.hasWindows()) return;
  if (pending_[i]) return;  // already due this iteration
  pending_[i] = true;
  shared_.wakeHost();
}

bool HapticsFront::flush(const std::function<void(HapticFeedback)>& send) {
  const bool drop = ctx_.suspended() || !shared_.hasWindows();
  bool sent = false;
  for (std::size_t i = 0; i < 4; ++i) {
    if (!pending_[i]) continue;
    pending_[i] = false;
    if (drop) continue;
    send(static_cast<HapticFeedback>(i));
    sent = true;
  }
  return sent;
}

}  // namespace detail
}  // namespace wb::native
