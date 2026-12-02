// Haptics on iOS (UIFeedbackGenerator) and macOS (NSHapticFeedbackManager). Compiled with
// -fobjc-arc. The mapping is appleHaptic (haptics.cpp); poll() calls haptic on the host thread,
// which is the main thread on both.
#include <TargetConditionals.h>

#include <memory>

#import <Foundation/Foundation.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#elif TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif

#include "native_detail.hpp"

static_assert(__cplusplus > 202002L, "haptics_apple.mm must build as C++23 or later");

namespace wb::native::detail {
namespace {

class AppleHapticsSource final : public Source {
public:
  void haptic(HapticFeedback f) override {
    const AppleHaptic h = appleHaptic(f);
#if TARGET_OS_IOS
    // Created on first use and kept; prepared again after each use, so the next one is prompt.
    if (h == AppleHaptic::Selection) {
      if (!selection_) selection_ = [[UISelectionFeedbackGenerator alloc] init];
      [selection_ selectionChanged];
      [selection_ prepare];
      return;
    }
    const int i = h == AppleHaptic::ImpactLight ? 0 : h == AppleHaptic::ImpactMedium ? 1 : 2;
    if (!impacts_[i]) {
      const UIImpactFeedbackStyle style = i == 0   ? UIImpactFeedbackStyleLight
                                          : i == 1 ? UIImpactFeedbackStyleMedium
                                                   : UIImpactFeedbackStyleHeavy;
      impacts_[i] = [[UIImpactFeedbackGenerator alloc] initWithStyle:style];
    }
    [impacts_[i] impactOccurred];
    [impacts_[i] prepare];
#elif TARGET_OS_OSX
    // A Mac without a Force Touch trackpad ignores it.
    const NSHapticFeedbackPattern pattern =
        h == AppleHaptic::Selection ? NSHapticFeedbackPatternAlignment : NSHapticFeedbackPatternGeneric;
    [[NSHapticFeedbackManager defaultPerformer] performFeedbackPattern:pattern
                                                       performanceTime:NSHapticFeedbackPerformanceTimeNow];
#else
    (void)h;
#endif
  }

private:
#if TARGET_OS_IOS
  UISelectionFeedbackGenerator* selection_ = nil;
  UIImpactFeedbackGenerator* impacts_[3] = {nil, nil, nil};
#endif
};

}  // namespace

std::unique_ptr<Source> makeHapticsSource() { return std::make_unique<AppleHapticsSource>(); }

}  // namespace wb::native::detail
