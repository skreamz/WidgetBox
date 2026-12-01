// System settings on macOS (reduced motion) and iOS (reduced motion and Dynamic Type), observed
// through notifications, plus viewOfWindow. Compiled with -fobjc-arc. The observers are added on
// construction and removed in the destructor; a block already running posts into Shared, which it
// keeps alive.
#include <TargetConditionals.h>

#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#import <Foundation/Foundation.h>
#if TARGET_OS_IOS || TARGET_OS_TV
#import <UIKit/UIKit.h>
#define WB_NATIVE_UIKIT 1
#else
#import <AppKit/AppKit.h>
#define WB_NATIVE_UIKIT 0
#endif

#include "native_detail.hpp"

static_assert(__cplusplus > 202002L, "settings_apple.mm must build as C++23 or later");

namespace wb::native {

void* viewOfWindow(HandleKind kind, void* window) {
  if (!window) return nullptr;
#if WB_NATIVE_UIKIT
  if (kind == HandleKind::UIKit) {
    UIWindow* w = (__bridge UIWindow*)window;
    return (__bridge void*)w.rootViewController.view;
  }
  if (kind == HandleKind::Cocoa) return nullptr;
#else
  if (kind == HandleKind::Cocoa) {
    NSWindow* w = (__bridge NSWindow*)window;
    return (__bridge void*)w.contentView;
  }
  if (kind == HandleKind::UIKit) return nullptr;
#endif
  return window;
}

namespace detail {
namespace {

class AppleSettings final : public Source {
public:
  explicit AppleSettings(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {
    std::shared_ptr<Shared> s = shared_;
#if WB_NATIVE_UIKIT
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    center_ = center;
    observers_.push_back([center addObserverForName:UIAccessibilityReduceMotionStatusDidChangeNotification
                                             object:nil
                                              queue:NSOperationQueue.mainQueue
                                         usingBlock:^(NSNotification*) {
                                           s->postReducedMotion(UIAccessibilityIsReduceMotionEnabled());
                                         }]);
    observers_.push_back([center addObserverForName:UIContentSizeCategoryDidChangeNotification
                                             object:nil
                                              queue:NSOperationQueue.mainQueue
                                         usingBlock:^(NSNotification*) {
                                           s->postTextScale(readTextScale());
                                         }]);
#else
    NSNotificationCenter* center = NSWorkspace.sharedWorkspace.notificationCenter;
    center_ = center;
    observers_.push_back([center addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                                             object:nil
                                              queue:NSOperationQueue.mainQueue
                                         usingBlock:^(NSNotification*) {
                                           s->postReducedMotion(
                                               NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
                                         }]);
#endif
  }

  ~AppleSettings() override {
    for (id observer : observers_) [center_ removeObserver:observer];
  }

  AppleSettings(const AppleSettings&) = delete;
  AppleSettings& operator=(const AppleSettings&) = delete;

  void refresh() override {
#if WB_NATIVE_UIKIT
    shared_->postReducedMotion(UIAccessibilityIsReduceMotionEnabled());
    shared_->postTextScale(readTextScale());
#else
    shared_->postReducedMotion(NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
    // macOS has no system text size: the factor stays 1.
#endif
  }

private:
#if WB_NATIVE_UIKIT
  // Main thread (refresh on the host thread, which is the main thread on iOS, or the observer).
  static float readTextScale() {
    NSString* category = UIApplication.sharedApplication.preferredContentSizeCategory;
    const char* utf8 = category.UTF8String;
    return textScaleFromContentSizeCategory(utf8 ? std::string_view(utf8) : std::string_view());
  }
#endif

  std::shared_ptr<Shared> shared_;
  NSNotificationCenter* center_ = nil;
  std::vector<id> observers_;
};

}  // namespace

std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared> shared) {
  return std::make_unique<AppleSettings>(std::move(shared));
}

}  // namespace detail
}  // namespace wb::native
