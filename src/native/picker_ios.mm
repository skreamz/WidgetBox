// The document picker on iOS (showDocumentPicker, see native.hpp). Compiled with -fobjc-arc.
// UIDocumentPickerViewController, opening in place (asCopy:NO): files of the request's types, or
// one folder for Save and SelectFolder. One picker at a time.
//
// Threads: main thread only (UIKit), which is the host thread on iOS. The delegate's callbacks
// run there too; `done` is called from them, or from cancelDocumentPickerForTesting.
//
// Security scope: each picked URL gets startAccessingSecurityScopedResource and is kept in a
// process-lifetime list; access is never stopped, so plain file I/O on its path (and, for a
// folder, inside it) keeps working until the process exits. Each pick adds to the list.
#include <TargetConditionals.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "native_detail.hpp"

static_assert(__cplusplus > 202002L, "picker_ios.mm must build as C++23 or later");

namespace wb::native::detail {
namespace {

// Answers the showing picker (if `self` is still its delegate) and forgets it. Defined below.
void answerPicker(id delegate, bool accepted, NSArray<NSURL*>* urls);

}  // namespace
}  // namespace wb::native::detail

// The picker holds its delegate weakly: the state below keeps it.
@interface WBDocumentPickerDelegate : NSObject <UIDocumentPickerDelegate>
@end

@implementation WBDocumentPickerDelegate
- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
  (void)controller;
  wb::native::detail::answerPicker(self, true, urls);
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
  (void)controller;
  wb::native::detail::answerPicker(self, false, nil);
}
@end

namespace wb::native::detail {
namespace {

using Done = std::function<void(bool, std::vector<std::string>)>;

// Main thread only. Allocated once and never destroyed (no exit-time destructor).
struct PickerState {
  UIDocumentPickerViewController* picker = nil;  // the picker showing, or nil
  WBDocumentPickerDelegate* delegate = nil;
  Done done;
  NSMutableArray<NSURL*>* accessed = nil;  // every URL whose scoped access was started
};

PickerState& state() {
  static PickerState* s = new PickerState;
  return *s;
}

void answerPicker(id delegate, bool accepted, NSArray<NSURL*>* urls) {
  PickerState& s = state();
  if (!s.delegate || s.delegate != delegate) return;  // answered already (exactly once)
  Done done = std::move(s.done);
  s.done = nullptr;
  s.picker = nil;
  s.delegate = nil;
  std::vector<std::string> paths;
  if (accepted) {
    for (NSURL* url in urls) {
      if ([url startAccessingSecurityScopedResource]) {
        if (!s.accessed) s.accessed = [NSMutableArray array];
        [s.accessed addObject:url];
      }
      if (const char* path = url.path.UTF8String) paths.emplace_back(path);
    }
  }
  if (done) done(accepted, std::move(paths));
}

}  // namespace

void cancelDocumentPickerForTesting() {
  PickerState& s = state();
  if (!s.picker) return;
  // A programmatic dismiss calls no delegate method: answer as the user's Cancel does.
  [s.picker dismissViewControllerAnimated:YES completion:nil];
  answerPicker(s.delegate, false, nil);
}

}  // namespace wb::native::detail

namespace wb::native {

bool showDocumentPicker(void* uiView, const PickerRequest& r,
                        std::function<void(bool accepted, std::vector<std::string> paths)> done) {
  detail::PickerState& s = detail::state();
  if (!uiView || ![NSThread isMainThread]) return false;
  // A picker no longer presented was dismissed without a delegate call (by something other than
  // its own buttons): answer it as a cancel, then present the new one.
  if (s.picker && s.picker.presentingViewController == nil) detail::answerPicker(s.delegate, false, nil);
  if (s.picker) return false;
  UIView* view = (__bridge UIView*)uiView;
  UIViewController* top = view.window.rootViewController;
  while (top.presentedViewController) top = top.presentedViewController;
  if (!top || top.isBeingDismissed) return false;

  const bool folder = r.mode == FileDialogMode::Save || r.mode == FileDialogMode::SelectFolder;
  NSMutableArray<UTType*>* types = [NSMutableArray array];
  if (folder) {
    [types addObject:UTTypeFolder];
  } else {
    for (const std::string& ext : r.extensions) {
      NSString* name = [NSString stringWithUTF8String:ext.c_str()];
      // An unknown extension gives a dynamic "dyn." type; UTTypeItem only when UTType answers nil.
      UTType* type = name ? [UTType typeWithFilenameExtension:name] : nil;
      [types addObject:type ? type : UTTypeItem];
    }
    if (types.count == 0) [types addObject:UTTypeItem];
  }
  UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                                                     asCopy:NO];
  picker.allowsMultipleSelection = !folder && r.many;
  // No interactive dismissal (a swipe down, or a tap outside an iPad form sheet): it may not reach
  // documentPickerWasCancelled:, which would leave `done` unanswered and every later request
  // declined. The picker's own Cancel button answers.
  picker.modalInPresentation = YES;
  WBDocumentPickerDelegate* delegate = [[WBDocumentPickerDelegate alloc] init];
  picker.delegate = delegate;
  s.picker = picker;
  s.delegate = delegate;
  s.done = std::move(done);
  [top presentViewController:picker animated:YES completion:nil];
  return true;
}

}  // namespace wb::native
