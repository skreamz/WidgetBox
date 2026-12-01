// The keyboard rectangle on iOS. Compiled with -fobjc-arc. attach(UIKit) observes the keyboard's
// frame changes for the attached view: the end frame (screen coordinates) is converted into the
// view (through its window scene's screen) and clipped to its bounds (keyboardRectInBounds: none
// for a keyboard that does not reach the view's bottom edge), in points, which are platform logical
// units on iOS; UIKeyboardWillHideNotification posts none. detach and the destructor remove the
// observers.
//
// Threads: UIKit posts keyboard notifications on the main thread, which is the host thread on
// iOS. The observers use no queue, so their blocks run synchronously inside the post, and none
// runs after detach removed it. The view is held weakly: a view gone before detach posts nothing.
#include <TargetConditionals.h>

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "native_detail.hpp"

static_assert(__cplusplus > 202002L, "keyboard_ios.mm must build as C++23 or later");

namespace wb::native::detail {
namespace {

Rect rectOf(CGRect r) {
  return Rect{static_cast<float>(r.origin.x), static_cast<float>(r.origin.y), static_cast<float>(r.size.width),
              static_cast<float>(r.size.height)};
}

// The keyboard's end frame in `view`'s bounds, or none when it covers nothing of the view, does
// not reach its bottom edge (a floating iPad keyboard), or the view has no window scene.
std::optional<Rect> keyboardIn(UIView* view, NSNotification* note) {
  UIScreen* screen = view.window.windowScene.screen;
  NSValue* end = note.userInfo[UIKeyboardFrameEndUserInfoKey];
  if (!screen || !end) return std::nullopt;
  const CGRect inView = [view convertRect:end.CGRectValue fromCoordinateSpace:screen.coordinateSpace];
  return keyboardRectInBounds(rectOf(inView), rectOf(view.bounds));
}

class IosKeyboard final : public Source {
public:
  explicit IosKeyboard(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}

  ~IosKeyboard() override {
    for (const auto& entry : observers_) removeAll(entry.second);
  }

  IosKeyboard(const IosKeyboard&) = delete;
  IosKeyboard& operator=(const IosKeyboard&) = delete;

  void attach(WindowId window, const NativeWindow& nw) override {
    if (nw.kind != HandleKind::UIKit || !nw.handle) return;
    detach(window);
    UIView* view = (__bridge UIView*)nw.handle;
    __weak UIView* weakView = view;
    std::shared_ptr<Shared> s = shared_;
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    std::vector<id>& observers = observers_[window];
    observers.push_back([center addObserverForName:UIKeyboardWillChangeFrameNotification
                                            object:nil
                                             queue:nil
                                        usingBlock:^(NSNotification* note) {
                                          UIView* v = weakView;
                                          if (v) s->postKeyboardRect(window, keyboardIn(v, note));
                                        }]);
    observers.push_back([center addObserverForName:UIKeyboardWillHideNotification
                                            object:nil
                                             queue:nil
                                        usingBlock:^(NSNotification*) {
                                          s->postKeyboardRect(window, std::nullopt);
                                        }]);
  }

  void detach(WindowId window) override {
    auto it = observers_.find(window);
    if (it == observers_.end()) return;
    removeAll(it->second);
    observers_.erase(it);
  }

private:
  static void removeAll(const std::vector<id>& observers) {
    for (id observer : observers) [NSNotificationCenter.defaultCenter removeObserver:observer];
  }

  std::shared_ptr<Shared> shared_;
  std::map<WindowId, std::vector<id>> observers_;
};

}  // namespace

std::unique_ptr<Source> makeKeyboardSource(std::shared_ptr<Shared> shared) {
  return std::make_unique<IosKeyboard>(std::move(shared));
}

}  // namespace wb::native::detail
