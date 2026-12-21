// Platform::setOrientation on iOS. Compiled with -fobjc-arc. SDL's view controller answers UIKit's
// supportedInterfaceOrientations from SDL_HINT_ORIENTATIONS, read at each call, but nothing in SDL
// tells UIKit to ask again after the hint changed. wb::App sets the hint, then this does.
//
// Threads: the main thread, which is the host thread on iOS. The view is held weakly.
#include <TargetConditionals.h>

#include <map>
#include <memory>

#import <UIKit/UIKit.h>

#include "native_detail.hpp"

static_assert(__cplusplus > 202002L, "orientation_ios.mm must build as C++23 or later");

namespace wb::native::detail {
namespace {

class IosOrientation final : public Source {
public:
  void attach(WindowId window, const NativeWindow& nw) override {
    if (nw.kind == HandleKind::UIKit && nw.handle) views_[window] = (__bridge UIView*)nw.handle;
  }
  void detach(WindowId window) override { views_.erase(window); }

  bool setOrientation(ScreenOrientation) override {
    bool asked = false;
    for (const auto& entry : views_) {
      UIView* view = entry.second;
      UIViewController* controller = view.window.rootViewController;
      if (!controller) continue;
      if (@available(iOS 16.0, *)) {
        [controller setNeedsUpdateOfSupportedInterfaceOrientations];
      } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [UIViewController attemptRotationToDeviceOrientation];
#pragma clang diagnostic pop
      }
      asked = true;
    }
    return asked;
  }

private:
  std::map<WindowId, __weak UIView*> views_;
};

}  // namespace

std::unique_ptr<Source> makeOrientationSource() { return std::make_unique<IosOrientation>(); }

}  // namespace wb::native::detail
