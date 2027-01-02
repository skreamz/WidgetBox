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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map_desktop.hpp"
#include "marked_strings.hpp"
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

// A node with a fixed size, role, name, value, selection and actions; its children are placed by
// their offsets (a Canvas). Records the arguments of the SetSelection it performs.
struct Probe : wb::Canvas {
  wb::AccessRole accessRole = wb::AccessRole::Group;
  std::string accessName, text;
  int selStart = -1, selEnd = -1;
  wb::AccessActions accessActions;
  wb::Size sz{40, 10};
  int selections = 0;
  wb::AccessArgs lastArgs;
  wb::AccessStates states;
  Probe(wb::AccessRole r, std::string n, wb::Size s) : accessRole(r), accessName(std::move(n)), sz(s) {}
  wb::Size measure(wb::Size) override { return sz; }
  void setStates(wb::AccessStates s) {
    states = s;
    invalidatePaint();
  }

protected:
  void describeAccessibility(wb::AccessInfo& out) const override {
    out.role = accessRole;
    out.name = accessName;
    out.value = text;
    out.selectionStart = selStart;
    out.selectionEnd = selEnd;
    out.actions = accessActions;
    out.states = states;
  }
  bool performAccessibilityAction(wb::AccessAction action, const wb::AccessArgs& args) override {
    if (action != wb::AccessAction::SetSelection) return wb::Canvas::performAccessibilityAction(action, args);
    ++selections;
    lastArgs = args;
    return true;
  }
};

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
  // NSAccessibilitySwitchSubrole's value, written out: the constant is macOS 10.15 and later.
  check(wb::AccessRole::Switch, NSAccessibilityCheckBoxRole, @"AXSwitch");
  check(wb::AccessRole::Link, NSAccessibilityLinkRole, nil);
  // AXHeading written out: AppKit had no constant for it for most of its life.
  check(wb::AccessRole::Heading, @"AXHeading", nil);
}

TEST_CASE("macOS: a fresh Platform posts no initial reader state") {
  if (voiceOverRunning()) {
    MESSAGE("VoiceOver is on: the bridge posts the reader at construction");
    return;
  }
  wb::Context ctx;
  wb::native::Platform platform(ctx);
  REQUIRE(platform.accessibility() != nullptr);
  // Nothing pending: the first poll reports no change, and leaves a host-set reader state alone.
  ctx.setScreenReaderActive(true);
  CHECK_FALSE(platform.poll());
  CHECK(ctx.screenReaderActive());
  // Nor does the host's startup refresh() and poll(): the flag still reads off, so nothing is
  // posted (the poll may apply the settings only).
  platform.refresh();
  platform.poll();
  CHECK(ctx.screenReaderActive());
  platform.refresh();
  CHECK_FALSE(platform.poll());
  CHECK(ctx.screenReaderActive());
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

TEST_CASE("macOS: Refresh and Edit are custom actions, in that order") {
  struct Actor : Probe {
    using Probe::Probe;
    std::vector<wb::AccessAction> done;

  protected:
    bool performAccessibilityAction(wb::AccessAction action, const wb::AccessArgs&) override {
      done.push_back(action);
      return true;
    }
  };
  Rig r;
  auto& both = r.canvas.add<Actor>(wb::AccessRole::Group, "Both", wb::Size{40, 10});
  both.accessActions.add(wb::AccessAction::Edit);
  both.accessActions.add(wb::AccessAction::Refresh);
  auto& edit = at(r.canvas.add<Actor>(wb::AccessRole::Group, "Edit only", wb::Size{40, 10}), 0, 40);
  edit.accessActions.add(wb::AccessAction::Edit);
  auto& none = at(r.canvas.add<Actor>(wb::AccessRole::Group, "None", wb::Size{40, 10}), 0, 80);
  none.accessActions.add(wb::AccessAction::Focus);
  r.activate();

  REQUIRE(r.elements().count == 3);
  NSArray<NSAccessibilityCustomAction*>* two = [r.element(0) accessibilityCustomActions];
  REQUIRE(two.count == 2);
  CHECK([two[0].name isEqualToString:@"Refresh"]);
  CHECK([two[1].name isEqualToString:@"Edit"]);
  NSArray<NSAccessibilityCustomAction*>* one = [r.element(1) accessibilityCustomActions];
  REQUIRE(one.count == 1);
  CHECK([one[0].name isEqualToString:@"Edit"]);
  CHECK(([r.element(2) accessibilityCustomActions] == nil));

  // Each runs its own action, at the next update.
  CHECK(two[1].handler());
  CHECK(two[0].handler());
  CHECK(both.done.empty());
  r.frame();
  CHECK((both.done == std::vector<wb::AccessAction>{wb::AccessAction::Edit, wb::AccessAction::Refresh}));
  CHECK(edit.done.empty());
}

TEST_CASE("macOS: the custom actions are named in the app's language") {
  Rig r;
  auto& both = r.canvas.add<Probe>(wb::AccessRole::Group, "Both", wb::Size{40, 10});
  both.accessActions.add(wb::AccessAction::Edit);
  both.accessActions.add(wb::AccessAction::Refresh);
  r.activate();
  REQUIRE(r.elements().count == 1);
  NSAccessibilityElement* element = r.element(0);
  r.ctx.setStrings(markedStrings());
  r.frame();
  // The same element, asked again.
  CHECK((r.element(0) == element));
  NSArray<NSAccessibilityCustomAction*>* named = [element accessibilityCustomActions];
  REQUIRE(named.count == 2);
  CHECK([named[0].name isEqualToString:@"<Refresh>"]);
  CHECK([named[1].name isEqualToString:@"<Edit>"]);
}

TEST_CASE("macOS: the title element is the label's") {
  Rig r;
  auto& slider = r.canvas.add<wb::Slider>(0.0f, 10.0f, 5.0f);
  auto& label = at(r.canvas.add<wb::Label>("Volume"), 0, 40);
  wb::Window& other = r.ctx.createWindow({.title = "Other", .size{200, 100}});
  auto& away = other.root().add<wb::Label>("Elsewhere");
  slider.setLabeledBy(&label);
  r.activate();

  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* sl = r.element(0);
  NSAccessibilityElement* text = r.element(1);
  CHECK([[sl accessibilityLabel] isEqualToString:@"Volume"]);
  CHECK(([sl accessibilityTitleUIElement] == text));
  CHECK(([text accessibilityTitleUIElement] == nil));

  // A heading, whose value is its level and not its text: the name only.
  label.setAccessibleHeading(2);
  r.frame();
  CHECK([[sl accessibilityLabel] isEqualToString:@"Volume"]);
  CHECK(([sl accessibilityTitleUIElement] == nil));
  label.setAccessibleHeading(0);
  r.frame();
  CHECK(([sl accessibilityTitleUIElement] == text));

  // A label with no node, in another window, or that is the window's root: the name only.
  label.setAccessibilityHidden(true);
  r.frame();
  CHECK([[sl accessibilityLabel] isEqualToString:@"Volume"]);
  CHECK(([sl accessibilityTitleUIElement] == nil));
  slider.setLabeledBy(&away);
  r.frame();
  CHECK([[sl accessibilityLabel] isEqualToString:@"Elsewhere"]);
  CHECK(([sl accessibilityTitleUIElement] == nil));
  r.win.root().setLabel("Everything");
  slider.setLabeledBy(&r.win.root());
  r.frame();
  CHECK([[sl accessibilityLabel] isEqualToString:@"Everything"]);
  CHECK(([sl accessibilityTitleUIElement] == nil));
}

TEST_CASE("macOS: a heading's value is its level, a link is pressed") {
  Rig r;
  auto& heading = r.canvas.add<wb::Label>("Sound");
  heading.setAccessibleHeading(2);
  auto& link = at(r.canvas.add<wb::Button>("Read more"), 0, 40);
  link.setAccessibleRole(wb::AccessRole::Link);
  int clicks = 0;
  link.onClick([&] { ++clicks; });
  r.activate();

  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* h = r.element(0);
  CHECK([[h accessibilityRole] isEqualToString:@"AXHeading"]);
  CHECK([[h accessibilityLabel] isEqualToString:@"Sound"]);
  CHECK([[h accessibilityValue] isEqual:@2]);
  NSAccessibilityElement* l = r.element(1);
  CHECK([[l accessibilityRole] isEqualToString:NSAccessibilityLinkRole]);
  CHECK(([l accessibilityValue] == nil));
  CHECK([l accessibilityPerformPress]);
  r.frame();
  CHECK(clicks == 1);
  // No level: no value.
  heading.setAccessibleHeading(0);
  heading.setAccessibleRole(wb::AccessRole::Heading);
  r.frame();
  CHECK(([h accessibilityValue] == nil));
}

TEST_CASE("macOS: checked and expanded state changes reach the elements") {
  Rig r;
  auto& box = r.canvas.add<wb::Checkbox>("Loud");
  auto& section = at(r.canvas.add<Probe>(wb::AccessRole::TreeItem, "Section", wb::Size{40, 10}), 0, 40);
  wb::AccessStates folded;
  folded.expandable = true;
  section.setStates(folded);
  r.activate();

  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* b = r.element(0);
  NSAccessibilityElement* s = r.element(1);
  CHECK([[b accessibilityValue] isEqual:@0]);
  CHECK_FALSE([s isAccessibilityExpanded]);
  // Each is a NodeChanged (ValueChanged on the checkbox, RowExpanded on the section, both without
  // a TitleChanged); the elements read the new states and keep their names.
  box.setIndeterminate(true);
  wb::AccessStates open = folded;
  open.expanded = true;
  section.setStates(open);
  r.frame();
  CHECK([[b accessibilityValue] isEqual:@2]);
  CHECK([s isAccessibilityExpanded]);
  CHECK([[s accessibilityLabel] isEqualToString:@"Section"]);
  // AXInvalid (the older attribute methods): "false", then "true" with the reason as the help.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  CHECK([[b accessibilityAttributeNames] containsObject:@"AXInvalid"]);
  CHECK([[b accessibilityAttributeValue:@"AXInvalid"] isEqual:@"false"]);
  box.setInvalidReason("Required");
  r.frame();
  CHECK([[b accessibilityAttributeValue:@"AXInvalid"] isEqual:@"true"]);
  CHECK([[b accessibilityHelp] isEqualToString:@"Required"]);
#pragma clang diagnostic pop
  // Collapsing again: RowCollapsed.
  section.setStates(folded);
  box.setChecked(true);
  r.frame();
  CHECK_FALSE([s isAccessibilityExpanded]);
  CHECK([[b accessibilityValue] isEqual:@1]);
  CHECK(r.elements().count == 2);
}

TEST_CASE("macOS: a field's help ends with its max length") {
  Rig r;
  auto& field = r.canvas.add<wb::TextField>();
  field.setLabel("Nickname");
  field.setMaxLength(12);
  r.activate();
  NSAccessibilityElement* e = r.element(0);
  CHECK([[e accessibilityHelp] isEqualToString:@"At most 12 characters"]);
  field.setAccessibleDescription("Shown to your friends");
  r.frame();
  CHECK([[e accessibilityHelp] isEqualToString:@"Shown to your friends, At most 12 characters"]);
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
  // userScale 1.25 and a button nested in a panel: the hit test takes the point back to layout
  // units and answers the deepest node, in a y-up and a y-down view alike.
  auto expectHits = [](Class viewClass) {
    Rig r(viewClass);
    r.ctx.setUserScale(1.25f);
    auto& panel = at(r.canvas.add<Probe>(wb::AccessRole::Group, "Panel", wb::Size{200, 100}), 10, 20);
    auto& go = at(panel.add<wb::Button>("Go"), 30, 40);
    go.layout().preferred = wb::Size{40, 8};
    auto& field = at(r.canvas.add<wb::TextField>("text"), 10, 160);
    field.layout().preferred = wb::Size{100, 20};
    r.activate();
    REQUIRE(r.elements().count == 2);
    NSAccessibilityElement* panelElement = r.element(0);
    NSAccessibilityElement* fieldElement = r.element(1);
    NSArray* inside = [panelElement accessibilityChildren];
    REQUIRE(inside.count == 1);
    REQUIRE([inside[0] isKindOfClass:[NSAccessibilityElement class]]);
    NSAccessibilityElement* button = (NSAccessibilityElement*)inside[0];
    CHECK([[button accessibilityLabel] isEqualToString:@"Go"]);

    // The button's frame: layout {40, 60, 40, 8} x 1.25 from the view's top left.
    const NSRect frame = [button accessibilityFrame];
    REQUIRE_FALSE(NSIsEmptyRect(frame));
    CHECK(frame.size.width == doctest::Approx(50.0));
    CHECK(frame.size.height == doctest::Approx(10.0));
    CHECK(frame.origin.x == doctest::Approx(r.window.frame.origin.x + 50.0));

    // Its screen centre hits the button (the deepest node), from the view, from the panel and
    // from the button itself.
    const NSPoint centre = NSMakePoint(NSMidX(frame), NSMidY(frame));
    CHECK(([r.view accessibilityHitTest:centre] == button));
    CHECK(([panelElement accessibilityHitTest:centre] == button));
    CHECK(([button accessibilityHitTest:centre] == button));
    // Inside the panel but off the button: the panel. Layout (20, 30) is at 1.25 x that from the
    // view's top left (y-down; y-up in an unflipped view).
    const NSRect panelFrame = [panelElement accessibilityFrame];
    REQUIRE_FALSE(NSIsEmptyRect(panelFrame));
    const NSRect bounds = r.view.bounds;
    const CGFloat offY = [r.view isFlipped] ? 37.5 : bounds.size.height - 37.5;
    const NSPoint offButton =
        [r.window convertRectToScreen:[r.view convertRect:NSMakeRect(25.0, offY, 0, 0) toView:nil]].origin;
    CHECK(([r.view accessibilityHitTest:offButton] == panelElement));
    CHECK(([panelElement accessibilityHitTest:offButton] == panelElement));
    // A point on no node (the root only) is not an element of ours.
    const NSRect windowFrame = r.window.frame;
    const NSPoint empty = NSMakePoint(windowFrame.origin.x + 390, windowFrame.origin.y + 10);
    CHECK(([r.view accessibilityHitTest:empty] != button));
    CHECK(([r.view accessibilityHitTest:empty] != panelElement));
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
    CHECK(([panelElement accessibilityFocusedUIElement] == panelElement));
    CHECK(([button accessibilityFocusedUIElement] == button));
  };
  SUBCASE("unflipped view") { expectHits([WBTestPlainView class]); }
  SUBCASE("flipped view") { expectHits([WBTestFlippedView class]); }
}

TEST_CASE("macOS text: ranges are UTF-16 over non-ASCII") {
  // "a" U+00E9 U+1F600 "b": byte offsets 0 1 3 7 8; UTF-16 0 1 2 4 5.
  Rig r;
  auto& field = r.canvas.add<wb::TextField>("a\xC3\xA9\xF0\x9F\x98\x80" "b");
  field.setSelection(7, 7);
  at(r.canvas.add<wb::Button>("OK"), 0, 40);
  r.activate();
  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* e = r.element(0);
  NSAccessibilityElement* ok = r.element(1);
  CHECK([[e accessibilityRole] isEqualToString:NSAccessibilityTextFieldRole]);

  const NSRange caret = [e accessibilitySelectedTextRange];
  CHECK(caret.location == 4);
  CHECK(caret.length == 0);
  CHECK([e accessibilityNumberOfCharacters] == 5);
  CHECK([[e accessibilitySelectedText] length] == 0);
  CHECK([e accessibilityInsertionPointLineNumber] == 0);
  const NSRange visible = [e accessibilityVisibleCharacterRange];
  CHECK(visible.location == 0);
  CHECK(visible.length == 5);

  // {2, 2} is the emoji's surrogate pair.
  NSString* emoji = [e accessibilityStringForRange:NSMakeRange(2, 2)];
  REQUIRE((emoji != nil));
  CHECK(emoji.length == 2);
  unichar units[2] = {0, 0};
  [emoji getCharacters:units range:NSMakeRange(0, 2)];
  CHECK(units[0] == 0xD83D);
  CHECK(units[1] == 0xDE00);
  // Clamped to the value: from 4 on is "b"; from past the end, nothing.
  CHECK([[e accessibilityStringForRange:NSMakeRange(4, 100)] isEqualToString:@"b"]);
  CHECK([[e accessibilityStringForRange:NSMakeRange(100, 3)] length] == 0);
  CHECK([[e accessibilityStringForRange:NSMakeRange(0, 1)] isEqualToString:@"a"]);
  // One line: every index is on line 0, and line 0 is all of it.
  CHECK([e accessibilityLineForIndex:3] == 0);
  CHECK([e accessibilityLineForIndex:100] == 0);
  const NSRange line0 = [e accessibilityRangeForLine:0];
  CHECK(line0.location == 0);
  CHECK(line0.length == 5);
  // The frame of a range is the element's.
  const NSRect whole = [e accessibilityFrame];
  const NSRect part = [e accessibilityFrameForRange:NSMakeRange(1, 1)];
  CHECK(part.origin.x == doctest::Approx(whole.origin.x));
  CHECK(part.size.width == doctest::Approx(whole.size.width));

  // Setting the range {1, 1} (the U+00E9) selects bytes {1, 3}, at the next update.
  REQUIRE([e isAccessibilitySelectorAllowed:@selector(setAccessibilitySelectedTextRange:)]);
  CHECK([e isAccessibilitySelectorAllowed:@selector(accessibilityNumberOfCharacters)]);
  CHECK([e isAccessibilitySelectorAllowed:@selector(accessibilityStringForRange:)]);
  [e setAccessibilitySelectedTextRange:NSMakeRange(1, 1)];
  CHECK(field.caret() == 7);
  r.frame();
  CHECK(field.anchor() == 1);
  CHECK(field.caret() == 3);
  r.frame();
  const NSRange selected = [e accessibilitySelectedTextRange];
  CHECK(selected.location == 1);
  CHECK(selected.length == 1);
  CHECK([[e accessibilitySelectedText] length] == 1);

  // setAccessibilityValue: is SetText.
  REQUIRE([e isAccessibilitySelectorAllowed:@selector(setAccessibilityValue:)]);
  [e setAccessibilityValue:@"xyz"];
  r.frame();
  CHECK(field.text() == "xyz");
  r.frame();
  CHECK([e accessibilityNumberOfCharacters] == 3);

  // A button has no text attributes.
  CHECK_FALSE([ok isAccessibilitySelectorAllowed:@selector(accessibilityNumberOfCharacters)]);
  CHECK_FALSE([ok isAccessibilitySelectorAllowed:@selector(accessibilitySelectedTextRange)]);
  CHECK_FALSE([ok isAccessibilitySelectorAllowed:@selector(setAccessibilitySelectedTextRange:)]);
  CHECK([ok accessibilityNumberOfCharacters] == 0);
  CHECK(([ok accessibilityStringForRange:NSMakeRange(0, 1)] == nil));
}

TEST_CASE("macOS text: lines and a read-only text area") {
  Rig r;
  // Lines "ab\n", "cd\n" and "ef": UTF-16 = bytes here. The caret at byte 4 (line 1).
  auto& area = r.canvas.add<Probe>(wb::AccessRole::TextArea, "Notes", wb::Size{100, 40});
  area.text = "ab\ncd\nef";
  area.selStart = 4;
  area.selEnd = 4;
  // Ends with '\n', the caret after it: on the empty line 1.
  auto& tail = at(r.canvas.add<Probe>(wb::AccessRole::TextArea, "Tail", wb::Size{100, 40}), 0, 50);
  tail.text = "ab\n";
  tail.selStart = 3;
  tail.selEnd = 3;
  tail.accessActions.add(wb::AccessAction::SetSelection);
  r.activate();
  REQUIRE(r.elements().count == 2);
  NSAccessibilityElement* e = r.element(0);
  NSAccessibilityElement* t = r.element(1);
  CHECK([[e accessibilityRole] isEqualToString:NSAccessibilityTextAreaRole]);

  CHECK([e accessibilityInsertionPointLineNumber] == 1);
  CHECK([e accessibilityLineForIndex:0] == 0);
  CHECK([e accessibilityLineForIndex:2] == 0);  // the '\n' ends line 0
  CHECK([e accessibilityLineForIndex:3] == 1);
  CHECK([e accessibilityLineForIndex:7] == 2);
  CHECK([e accessibilityLineForIndex:8] == 2);
  CHECK([e accessibilityLineForIndex:-5] == 0);
  const NSRange l1 = [e accessibilityRangeForLine:1];
  CHECK(l1.location == 3);
  CHECK(l1.length == 3);
  const NSRange l2 = [e accessibilityRangeForLine:2];
  CHECK(l2.location == 6);
  CHECK(l2.length == 2);
  // Past the last line: an empty range at the end.
  const NSRange l9 = [e accessibilityRangeForLine:9];
  CHECK(l9.location == 8);
  CHECK(l9.length == 0);
  // No SetSelection or SetText: the setters are not allowed, and setting does nothing.
  CHECK([e isAccessibilitySelectorAllowed:@selector(accessibilityRangeForLine:)]);
  CHECK_FALSE([e isAccessibilitySelectorAllowed:@selector(setAccessibilitySelectedTextRange:)]);
  CHECK_FALSE([e isAccessibilitySelectorAllowed:@selector(setAccessibilityValue:)]);
  [e setAccessibilitySelectedTextRange:NSMakeRange(0, 2)];
  r.frame();
  CHECK(area.selections == 0);

  CHECK([t accessibilityInsertionPointLineNumber] == 1);
  CHECK([t accessibilityLineForIndex:3] == 1);
  const NSRange empty = [t accessibilityRangeForLine:1];
  CHECK(empty.location == 3);
  CHECK(empty.length == 0);
  const NSRange t0 = [t accessibilityRangeForLine:0];
  CHECK(t0.location == 0);
  CHECK(t0.length == 3);
  // A range past the value is clamped: {2, 50} selects bytes {2, 3}.
  REQUIRE([t isAccessibilitySelectorAllowed:@selector(setAccessibilitySelectedTextRange:)]);
  [t setAccessibilitySelectedTextRange:NSMakeRange(2, 50)];
  r.frame();
  CHECK(tail.selections == 1);
  CHECK(tail.lastArgs.selectionStart == 2);
  CHECK(tail.lastArgs.selectionEnd == 3);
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
