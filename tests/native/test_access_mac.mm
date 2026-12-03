// The macOS NSAccessibility bridge (access_mac.mm): the elements of a real NSWindow's content view
// that the Platform's own accessibility source attaches to, called in-process as VoiceOver would
// call them. The window is never ordered front and no run loop is spun: each step is the host's
// poll and update. macOS only (CI's macos job); compiled with -fobjc-arc.
//
// No `using namespace wb`: MacTypes.h (through AppKit) has global Rect, Size and Point. Objective-C
// pointers are compared inside double parentheses (doctest would try to print them).

// AssertMacros (through Foundation) would otherwise define check, verify and require as macros.
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0

#include <TargetConditionals.h>

#if TARGET_OS_OSX

#include <doctest/doctest.h>

#include <memory>
#include <string_view>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map_desktop.hpp"
#include "native_detail.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <objc/runtime.h>

static_assert(__cplusplus > 202002L, "test_access_mac.mm must build as C++23 or later");

namespace nd = wb::native::detail;

// A host view whose class has an accessibilityChildren of its own (the wrap replaces it and
// restores it at detach); it counts the calls that reach it, which the wrap forwards only for an
// untagged (unattached) view.
@interface WBTestHostView : NSView
@end

static int gHostChildrenCalls = 0;

@implementation WBTestHostView
- (NSArray*)accessibilityChildren {
  ++gHostChildrenCalls;
  return [super accessibilityChildren];
}
@end

// A host view class that only inherits accessibilityChildren, as SDL's content view does (the wrap
// is added to it and stays, forwarding).
@interface WBTestPlainView : NSView
@end

@implementation WBTestPlainView
@end

// A flipped host view (y down).
@interface WBTestFlippedView : NSView
@end

@implementation WBTestFlippedView
- (BOOL)isFlipped {
  return YES;
}
@end

namespace {

template <class T>
T& at(T& w, float left, float top) {
  w.layout().offsets = {left, top, 0, 0};
  return w;
}

NSString* ns(std::string_view ascii) {
  return [[NSString alloc] initWithBytes:ascii.data() length:ascii.size() encoding:NSUTF8StringEncoding];
}

bool voiceOverRunning() { return NSWorkspace.sharedWorkspace.voiceOverEnabled ? true : false; }

// The Platform (with its own NSAccessibility source) attached to a borderless NSWindow's content
// view, 400 x 300 points at (100, 100), never shown.
struct Rig {
  wb::Context ctx;
  wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
  wb::Canvas& canvas = win.root().add<wb::Canvas>();
  std::unique_ptr<wb::native::Platform> platform = std::make_unique<wb::native::Platform>(ctx);
  NSWindow* window = nil;
  NSView* view = nil;
  bool attached = false;

  explicit Rig(Class viewClass = [WBTestHostView class]) {
    (void)[NSApplication sharedApplication];
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 400, 300)
                                         styleMask:NSWindowStyleMaskBorderless
                                           backing:NSBackingStoreBuffered
                                             defer:YES];
    window.releasedWhenClosed = NO;
    view = [[viewClass alloc] initWithFrame:NSMakeRect(0, 0, 400, 300)];
    window.contentView = view;
    REQUIRE(platform->accessibility() != nullptr);
    ctx.setAccessibilityBridge(platform->accessibility());
    platform->attach(win, wb::native::NativeWindow{wb::native::HandleKind::Cocoa, (__bridge void*)view, nullptr});
    attached = true;
  }
  ~Rig() {
    if (attached && platform) platform->detach(win);
    ctx.setAccessibilityBridge(nullptr);
  }
  Rig(const Rig&) = delete;
  Rig& operator=(const Rig&) = delete;

  // One host loop turn.
  void frame() {
    if (platform) platform->poll();
    ctx.update(0);
    ctx.render();
  }
  // VoiceOver asks the view for its children; the tree is published by the frame after.
  void activate() {
    (void)[view accessibilityChildren];
    frame();
    frame();
    REQUIRE(ctx.screenReaderActive());
    REQUIRE(ctx.accessibilityTree() != nullptr);
  }
  // The view's elements (its accessibilityChildren).
  NSArray* elements() { return [view accessibilityChildren]; }
  NSAccessibilityElement* element(NSUInteger i) {
    NSArray* all = elements();
    REQUIRE(i < all.count);
    id e = all[i];
    REQUIRE([e isKindOfClass:[NSAccessibilityElement class]]);
    return (NSAccessibilityElement*)e;
  }
};

IMP childrenImp(Class cls) {
  return method_getImplementation(class_getInstanceMethod(cls, @selector(accessibilityChildren)));
}

}  // namespace

TEST_CASE("macOS: macRole's names are AppKit's constants") {
  auto check = [](wb::AccessRole role, NSString* expectedRole, NSString* expectedSubrole, bool password = false) {
    wb::AccessNode n;
    n.info.role = role;
    n.info.states.password = password;
    const nd::MacRole r = nd::macRole(n);
    CHECK([ns(r.role) isEqualToString:expectedRole]);
    if (expectedSubrole) CHECK([ns(r.subrole) isEqualToString:expectedSubrole]);
    else CHECK(r.subrole.empty());
  };
  check(wb::AccessRole::Group, NSAccessibilityGroupRole, nil);
  check(wb::AccessRole::Text, NSAccessibilityStaticTextRole, nil);
  check(wb::AccessRole::Button, NSAccessibilityButtonRole, nil);
  check(wb::AccessRole::Checkbox, NSAccessibilityCheckBoxRole, nil);
  check(wb::AccessRole::Radio, NSAccessibilityRadioButtonRole, nil);
  check(wb::AccessRole::Slider, NSAccessibilitySliderRole, nil);
  check(wb::AccessRole::SpinButton, NSAccessibilityIncrementorRole, nil);
  check(wb::AccessRole::ProgressBar, NSAccessibilityProgressIndicatorRole, nil);
  check(wb::AccessRole::TextField, NSAccessibilityTextFieldRole, nil);
  check(wb::AccessRole::TextField, NSAccessibilityTextFieldRole, NSAccessibilitySecureTextFieldSubrole, true);
  check(wb::AccessRole::TextArea, NSAccessibilityTextAreaRole, nil);
  check(wb::AccessRole::ComboBox, NSAccessibilityPopUpButtonRole, nil);
  check(wb::AccessRole::List, NSAccessibilityListRole, nil);
  check(wb::AccessRole::Tree, NSAccessibilityOutlineRole, nil);
  check(wb::AccessRole::TreeItem, NSAccessibilityRowRole, NSAccessibilityOutlineRowSubrole);
  check(wb::AccessRole::Table, NSAccessibilityTableRole, nil);
  check(wb::AccessRole::Row, NSAccessibilityRowRole, NSAccessibilityTableRowSubrole);
  check(wb::AccessRole::Cell, NSAccessibilityCellRole, nil);
  check(wb::AccessRole::ColumnHeader, NSAccessibilityButtonRole, NSAccessibilitySortButtonSubrole);
  check(wb::AccessRole::TabList, NSAccessibilityTabGroupRole, nil);
  check(wb::AccessRole::Menu, NSAccessibilityMenuRole, nil);
  check(wb::AccessRole::MenuBar, NSAccessibilityMenuBarRole, nil);
  check(wb::AccessRole::MenuItem, NSAccessibilityMenuItemRole, nil);
  check(wb::AccessRole::Toolbar, NSAccessibilityToolbarRole, nil);
  check(wb::AccessRole::Splitter, NSAccessibilitySplitterRole, nil);
  check(wb::AccessRole::Image, NSAccessibilityImageRole, nil);
  check(wb::AccessRole::Dialog, NSAccessibilityGroupRole, NSAccessibilityDialogSubrole);
  check(wb::AccessRole::ScrollArea, NSAccessibilityScrollAreaRole, nil);
  check(wb::AccessRole::Tooltip, NSAccessibilityHelpTagRole, nil);
}

TEST_CASE("macOS: no tree until the view's children are asked for") {
  if (voiceOverRunning()) {
    MESSAGE("VoiceOver is on: the reader is active from the start, so there is no query to wait for");
    return;
  }
  Rig r;
  r.canvas.add<wb::Button>("OK");
  r.frame();
  CHECK(r.ctx.accessibilityTree() == nullptr);
  CHECK_FALSE(r.ctx.screenReaderActive());
  r.frame();
  CHECK(r.ctx.accessibilityTree() == nullptr);

  // The first query answers with the root only: no elements yet. The wrap answers an attached
  // view itself: the class's own implementation is not called.
  const int before = gHostChildrenCalls;
  CHECK([r.view accessibilityChildren].count == 0);
  CHECK(gHostChildrenCalls == before);
  CHECK(r.ctx.accessibilityTree() == nullptr);
  r.frame();
  CHECK(r.ctx.screenReaderActive());
  REQUIRE(r.ctx.accessibilityTree() != nullptr);

  NSArray* children = r.elements();
  REQUIRE(children.count == 1);
  NSAccessibilityElement* ok = r.element(0);
  CHECK([[ok accessibilityRole] isEqualToString:NSAccessibilityButtonRole]);
  CHECK([[ok accessibilityLabel] isEqualToString:@"OK"]);
  // The view is ignored: the parent is its unignored ancestor.
  CHECK(([ok accessibilityParent] == NSAccessibilityUnignoredAncestor(r.view)));
  CHECK(([ok accessibilityWindow] == r.window));
  CHECK([ok isAccessibilityElement]);
  CHECK([ok isAccessibilityEnabled]);
  // The same element again (cached), with no children of its own.
  CHECK((r.element(0) == ok));
  CHECK([ok accessibilityChildren].count == 0);

  // The test hook reads the same children.
  const nd::AccessElementsProbe probe = nd::accessElementsForTesting((__bridge void*)r.view, "OK");
  CHECK(probe.count == 1);
  CHECK(probe.firstLabel == "OK");
  CHECK(probe.hasLabel);
}

TEST_CASE("macOS: press, increment and values") {
  Rig r;
  auto& okButton = r.canvas.add<wb::Button>("OK");
  int clicks = 0;
  okButton.clicked.connect([&] { ++clicks; });
  auto& loud = at(r.canvas.add<wb::Checkbox>("Loud"), 0, 40);
  auto& slider = at(r.canvas.add<wb::Slider>(0.0f, 10.0f, 5.0f), 0, 80);
  slider.setStep(1.0f);
  r.activate();

  REQUIRE(r.elements().count == 3);
  NSAccessibilityElement* ok = r.element(0);
  NSAccessibilityElement* box = r.element(1);
  NSAccessibilityElement* sl = r.element(2);
  CHECK([[box accessibilityRole] isEqualToString:NSAccessibilityCheckBoxRole]);
  CHECK([[sl accessibilityRole] isEqualToString:NSAccessibilitySliderRole]);

  // Press queues the click; the next update runs it, once.
  CHECK([ok isAccessibilitySelectorAllowed:@selector(accessibilityPerformPress)]);
  CHECK_FALSE([ok isAccessibilitySelectorAllowed:@selector(accessibilityPerformIncrement)]);
  CHECK([ok accessibilityPerformPress]);
  CHECK(clicks == 0);
  r.frame();
  CHECK(clicks == 1);
  r.frame();
  CHECK(clicks == 1);

  // A checkbox's value is 0 or 1.
  CHECK([[box accessibilityValue] isEqual:@0]);
  CHECK([box accessibilityPerformPress]);
  r.frame();
  r.frame();
  CHECK(loud.checked());
  CHECK([[box accessibilityValue] isEqual:@1]);

  // The slider: its number (the text as the value description), range, and two increments that
  // run at the next update.
  id value = [sl accessibilityValue];
  REQUIRE([value isKindOfClass:[NSNumber class]]);
  CHECK([(NSNumber*)value doubleValue] == doctest::Approx(5.0));
  CHECK([[sl accessibilityValueDescription] doubleValue] == doctest::Approx(5.0));
  CHECK([[sl accessibilityMinValue] doubleValue] == doctest::Approx(0.0));
  CHECK([[sl accessibilityMaxValue] doubleValue] == doctest::Approx(10.0));
  CHECK([sl isAccessibilitySelectorAllowed:@selector(accessibilityPerformIncrement)]);
  CHECK([sl isAccessibilitySelectorAllowed:@selector(accessibilityPerformDecrement)]);
  CHECK([sl accessibilityPerformIncrement]);
  CHECK([sl accessibilityPerformIncrement]);
  CHECK(slider.value() == doctest::Approx(5.0f));
  r.frame();
  CHECK(slider.value() == doctest::Approx(7.0f));
  value = [sl accessibilityValue];
  REQUIRE([value isKindOfClass:[NSNumber class]]);
  CHECK([(NSNumber*)value doubleValue] == doctest::Approx(7.0));
  CHECK([[sl accessibilityValueDescription] doubleValue] == doctest::Approx(7.0));
  // A button has no value description.
  CHECK(([ok accessibilityValueDescription] == nil));
  // No menu and no dismiss here.
  CHECK_FALSE([sl isAccessibilitySelectorAllowed:@selector(accessibilityPerformShowMenu)]);
  CHECK_FALSE([sl accessibilityPerformShowMenu]);
  CHECK_FALSE([ok accessibilityPerformCancel]);
}

TEST_CASE("macOS: frames are screen points") {
  // The pixel density does not enter: window units are points. userScale does.
  auto expectFrame = [](Class viewClass) {
    Rig r(viewClass);
    r.win.setDpiScale(2.0f);
    r.ctx.setUserScale(1.25f);
    auto& go = at(r.canvas.add<wb::Button>("Go"), 10, 20);
    go.layout().preferred = wb::Size{40, 8};
    r.activate();

    NSAccessibilityElement* e = r.element(0);
    const NSRect frame = [e accessibilityFrame];
    CHECK(frame.size.width == doctest::Approx(50.0));
    CHECK(frame.size.height == doctest::Approx(10.0));
    // Layout {10, 20, 40, 8} x 1.25 is {12.5, 25, 50, 10} from the view's top left: y-up in an
    // unflipped view, then through the window to the screen.
    const NSRect bounds = r.view.bounds;
    const CGFloat y = [r.view isFlipped] ? 25.0 : bounds.size.height - 25.0 - 10.0;
    const NSRect expected =
        [r.window convertRectToScreen:[r.view convertRect:NSMakeRect(12.5, y, 50, 10) toView:nil]];
    CHECK(frame.origin.x == doctest::Approx(expected.origin.x));
    CHECK(frame.origin.y == doctest::Approx(expected.origin.y));
    // The borderless window's content is its frame: x is the window's screen x + 12.5.
    CHECK(frame.origin.x == doctest::Approx(r.window.frame.origin.x + 12.5));
    if (![r.view isFlipped]) CHECK(frame.origin.y == doctest::Approx(r.window.frame.origin.y + 265.0));
  };
  SUBCASE("unflipped view") { expectFrame([WBTestPlainView class]); }
  SUBCASE("flipped view") { expectFrame([WBTestFlippedView class]); }
}

TEST_CASE("macOS: hit tests and the focused element") {
  Rig r;
  auto& go = at(r.canvas.add<wb::Button>("Go"), 10, 20);
  go.layout().preferred = wb::Size{40, 8};
  auto& field = at(r.canvas.add<wb::TextField>("text"), 10, 60);
  field.layout().preferred = wb::Size{100, 20};
  r.activate();
  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* button = r.element(0);
  NSAccessibilityElement* fieldElement = r.element(1);

  // The button's screen centre hits the button, from the view and from the element itself.
  const NSRect frame = [button accessibilityFrame];
  REQUIRE_FALSE(NSIsEmptyRect(frame));
  const NSPoint centre = NSMakePoint(NSMidX(frame), NSMidY(frame));
  CHECK(([r.view accessibilityHitTest:centre] == button));
  CHECK(([button accessibilityHitTest:centre] == button));
  // A point on no node (the root only) is not an element of ours.
  const NSRect windowFrame = r.window.frame;
  const NSPoint empty = NSMakePoint(windowFrame.origin.x + 390, windowFrame.origin.y + 10);
  CHECK(([r.view accessibilityHitTest:empty] != button));
  CHECK(([r.view accessibilityHitTest:empty] != fieldElement));

  // Focusing the field (the Focus action, run at the next update) makes it the view's focused
  // element.
  REQUIRE([fieldElement isAccessibilitySelectorAllowed:@selector(setAccessibilityFocused:)]);
  [fieldElement setAccessibilityFocused:YES];
  r.frame();
  r.frame();
  CHECK([fieldElement isAccessibilityFocused]);
  CHECK(([r.view accessibilityFocusedUIElement] == fieldElement));
  CHECK(([fieldElement accessibilityFocusedUIElement] == fieldElement));
  CHECK(([button accessibilityFocusedUIElement] == button));
}

TEST_CASE("macOS: an element of a removed node answers nil") {
  Rig r;
  auto& okButton = r.canvas.add<wb::Button>("OK");
  int clicks = 0;
  okButton.clicked.connect([&] { ++clicks; });
  r.canvas.add<wb::Button>("Cancel");
  r.activate();

  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* ok = r.element(0);
  CHECK([[ok accessibilityLabel] isEqualToString:@"OK"]);
  okButton.remove(wb::Transition::Immediate);
  r.frame();
  r.frame();

  // VoiceOver still holds it: every getter answers nil, every action NO.
  CHECK(([ok accessibilityLabel] == nil));
  CHECK(([ok accessibilityRole] == nil));
  CHECK(([ok accessibilityValue] == nil));
  CHECK(([ok accessibilityParent] == nil));
  CHECK(([ok accessibilityChildren] == nil));
  CHECK_FALSE([ok isAccessibilityElement]);
  CHECK(NSIsEmptyRect([ok accessibilityFrame]));
  CHECK_FALSE([ok accessibilityPerformPress]);
  CHECK_FALSE([ok isAccessibilitySelectorAllowed:@selector(accessibilityPerformPress)]);
  r.frame();
  CHECK(clicks == 0);
  // The rebuild dropped it: the view holds Cancel only.
  REQUIRE(r.elements().count == 1);
  CHECK([[r.element(0) accessibilityLabel] isEqualToString:@"Cancel"]);
}

TEST_CASE("macOS: detach clears the view's children") {
  const IMP own = childrenImp([WBTestHostView class]);
  Rig r;
  // Wrapped while attached.
  CHECK((childrenImp([WBTestHostView class]) != own));
  auto& okButton = r.canvas.add<wb::Button>("OK");
  int clicks = 0;
  okButton.clicked.connect([&] { ++clicks; });
  r.activate();
  NSAccessibilityElement* ok = r.element(0);
  CHECK([[ok accessibilityLabel] isEqualToString:@"OK"]);

  r.platform->detach(r.win);
  r.attached = false;
  // Untagged now: the query reaches the class's own implementation, which is back.
  const int before = gHostChildrenCalls;
  CHECK([r.view accessibilityChildren].count == 0);
  CHECK(gHostChildrenCalls == before + 1);
  CHECK((childrenImp([WBTestHostView class]) == own));
  // The element VoiceOver holds answers nothing and does nothing.
  CHECK(([ok accessibilityLabel] == nil));
  CHECK(NSIsEmptyRect([ok accessibilityFrame]));
  CHECK_FALSE([ok accessibilityPerformPress]);
  r.frame();
  CHECK(clicks == 0);
}

TEST_CASE("macOS: an element outlives its Platform") {
  Rig r;
  r.canvas.add<wb::Button>("OK");
  r.activate();
  NSAccessibilityElement* ok = r.element(0);
  CHECK([[ok accessibilityLabel] isEqualToString:@"OK"]);

  r.ctx.setAccessibilityBridge(nullptr);
  r.platform.reset();
  CHECK([r.view accessibilityChildren].count == 0);
  CHECK(([ok accessibilityLabel] == nil));
  CHECK(([ok accessibilityParent] == nil));
  CHECK_FALSE([ok accessibilityPerformPress]);
  r.frame();
}

#endif  // TARGET_OS_OSX
