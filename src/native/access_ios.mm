// VoiceOver on iOS (Layer 4e): makeIosAccessOut, the iOS half of the native accessibility source
// (access_source.hpp). Compiled with -fobjc-arc; CMake defines WB_NATIVE_IOS_ACCESS_ELEMENTS with
// it, so access_source.cpp leaves out its ignoring stand-in. Kept thin: the element order, the
// action and rect mappings and the flush plan are the pure helpers of access_map.hpp, tested on
// Linux.
//
// - Elements: each attached window's SDL view (viewOfWindow: the UIWindow's rootViewController's
//   view) gets accessibilityElements set to one WBAccessElement per node of iosElementOrder (the
//   window's nodes in reading order, flattened; collapsed containers contribute none). An element
//   holds its AccessNodeId and a weak back-pointer to the bridge object; its getters read the live
//   tree (Context::accessibilityTree()->node) each time they are asked: label = name, value =
//   value (a Switch without one, on iOS 17 and later: "1" or "0"), hint = iosHintText, traits
//   from iosTraits (toggleButton only on iOS 17 and later), frame from the node rect (iosPointRect, then
//   UIAccessibilityConvertFrameToScreenCoordinates). With no tree (the reader went off, or the
//   Platform went) they read nothing.
// - Rebuilt on a TreeChanged or ScreenChanged (iosFlushPlan); an element whose node is still there
//   is kept (VoiceOver keeps its place), the others are dropped. ScreenChanged posts
//   UIAccessibilityScreenChangedNotification, otherwise a TreeChanged posts
//   UIAccessibilityLayoutChangedNotification; an Announcement posts
//   UIAccessibilityAnnouncementNotification.
// - Actions go through Context::requestAccessibilityAction and return its result: activate
//   (Activate, else Focus), increment, decrement, scroll (ScrollForward or ScrollBackward) and
//   escape (Dismiss), the last two at the element or its nearest ancestor with the action
//   (iosActionTarget); Expand, Collapse, ShowMenu, Refresh and Edit are custom actions ("Expand",
//   "Collapse", "Menu", "Refresh", "Edit"), the element's own and those of the collapsed
//   containers above it ("<name>: Menu", iosCustomActionTargets). An increment or decrement is recorded (IosAdjustments) and the
//   flush that reports the node's change announces its new value: the action runs in the next
//   update(), after VoiceOver read the old one. A text field's value is read; it is edited with
//   the normal keyboard once Activate focused it. Character navigation inside it (UITextInput) is
//   a 4e limit.
// - The reader: UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning(),
//   posted to Shared at construction and on their status notifications.
//
// Threads: the main thread only, which is the host thread on iOS. VoiceOver asks the elements from
// the main run loop, between the App's iterations (never inside Context::update). Text reaches
// NSString through UTF-16 (utf16Of), never through UTF-8, which gives nil on invalid input.
//
// Ownership (ARC): view -> accessibilityElements array -> elements (strong, UIKit's); an element
// holds its container (the view) and the bridge object weakly; IosAccessOut holds the bridge
// object and the elements (to reuse them) strongly and the views weakly. No cycle. ~IosAccessOut
// empties every view's array and clears the bridge object's Context, so an element VoiceOver
// still holds reads nothing.

// AssertMacros (through Foundation) would otherwise define check, verify and require as macros.
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0

#include <TargetConditionals.h>

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The core headers before Foundation and UIKit.
#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>

#include "access_map.hpp"
#include "access_source.hpp"
#include "native_detail.hpp"

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

static_assert(__cplusplus > 202002L, "access_ios.mm must build as C++23 or later");
static_assert(sizeof(unichar) == sizeof(char16_t), "NSString characters are UTF-16 code units");

namespace {

// The NSString of UTF-8 text, through UTF-16 (an invalid byte becomes U+FFFD).
NSString* nsString(std::string_view utf8) {
  const std::u16string u = wb::native::detail::utf16Of(utf8);
  return [[NSString alloc] initWithCharacters:reinterpret_cast<const unichar*>(u.data()) length:u.size()];
}

// The UTF-8 text of an NSString (nil: empty).
std::string utf8String(NSString* s) {
  if (!s) return {};
  std::u16string u(static_cast<std::size_t>(s.length), u'\0');
  if (!u.empty()) [s getCharacters:reinterpret_cast<unichar*>(u.data()) range:NSMakeRange(0, s.length)];
  return wb::native::detail::utf8Of(u);
}

// Whether the system has UIAccessibilityTraitToggleButton (iOS 17 and later), which a Switch's
// toggleButton trait maps to.
bool hasToggleTrait() {
  if (@available(iOS 17.0, *)) return true;
  return false;
}

UIAccessibilityTraits traitsOf(const wb::native::detail::IosTraits& t) {
  UIAccessibilityTraits out = UIAccessibilityTraitNone;
  if (t.button) out |= UIAccessibilityTraitButton;
  if (t.adjustable) out |= UIAccessibilityTraitAdjustable;
  if (t.selected) out |= UIAccessibilityTraitSelected;
  if (t.notEnabled) out |= UIAccessibilityTraitNotEnabled;
  if (t.staticText) out |= UIAccessibilityTraitStaticText;
  if (t.image) out |= UIAccessibilityTraitImage;
  if (t.updatesFrequently) out |= UIAccessibilityTraitUpdatesFrequently;
  if (t.tabBar) out |= UIAccessibilityTraitTabBar;
  if (t.header) out |= UIAccessibilityTraitHeader;
  if (t.link) out |= UIAccessibilityTraitLink;
  if (t.keyboardKey) out |= UIAccessibilityTraitKeyboardKey;
  // A switch: VoiceOver reads its state from the value ("1" or "0", as UISwitch gives), not
  // from selected. Before iOS 17 it stays a button that is selected while on.
  if (t.toggleButton) {
    if (@available(iOS 17.0, *)) {
      out |= UIAccessibilityTraitToggleButton;
      out &= ~UIAccessibilityTraitSelected;
    }
  }
  return out;
}

bool readerRunning() { return UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning(); }

}  // namespace

// What the elements reach the Context through. ctx is null until the first flush and again once
// the IosAccessOut is gone. adjustments: the nodes VoiceOver just incremented or decremented,
// whose new value the flush that reports it speaks (IosAdjustments).
@interface WBAccessBridge : NSObject
@property(nonatomic, assign) wb::Context* ctx;
- (wb::native::detail::IosAdjustments*)adjustments;
@end

@implementation WBAccessBridge {
  wb::native::detail::IosAdjustments _adjustments;
}
- (wb::native::detail::IosAdjustments*)adjustments {
  return &_adjustments;
}
@end

@interface WBAccessElement : UIAccessibilityElement
- (void)wbSetBridge:(WBAccessBridge*)bridge node:(wb::AccessNodeId)node;
@end

@implementation WBAccessElement {
  __weak WBAccessBridge* _bridge;
  wb::AccessNodeId _node;
  // What the element was when it was made or VoiceOver last read its label or value. Its actions go
  // there: the row at _node may be another one by then.
  wb::detail::AccessBinding _binding;
}

- (void)wbSetBridge:(WBAccessBridge*)bridge node:(wb::AccessNodeId)node {
  _bridge = bridge;
  _node = node;
  [self wbBind];
}

- (wb::Context*)wbContext {
  WBAccessBridge* bridge = _bridge;
  return bridge ? bridge.ctx : nullptr;
}

// The live tree's node, or null (no tree, or the node went). Valid until the next flush: read it
// at once.
- (const wb::AccessNode*)wbNode {
  wb::Context* ctx = [self wbContext];
  wb::AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr;
  return tree ? tree->node(_node) : nullptr;
}

// The action at what the element stands for (its binding).
- (BOOL)wbRequest:(wb::AccessAction)action {
  wb::Context* ctx = [self wbContext];
  return ctx && _binding.request(*ctx, action) ? YES : NO;
}

// The action at this element or its nearest ancestor that has it.
- (BOOL)wbRequestUp:(wb::AccessAction)action {
  wb::Context* ctx = [self wbContext];
  return ctx && wb::native::detail::requestElementUp(*ctx, _binding, action) ? YES : NO;
}

// The element stands for what its node is now: when it is made, and when VoiceOver reads its label or
// value.
- (void)wbBind {
  if (wb::Context* ctx = [self wbContext]) _binding.bind(*ctx, _node);
}

- (BOOL)isAccessibilityElement {
  return YES;
}

- (NSString*)accessibilityLabel {
  [self wbBind];
  const wb::AccessNode* n = [self wbNode];
  return n && !n->info.name.empty() ? nsString(n->info.name) : nil;
}

- (NSString*)accessibilityValue {
  [self wbBind];
  wb::Context* ctx = [self wbContext];
  const wb::AccessNode* n = [self wbNode];
  if (!ctx || !n) return nil;
  // A switch with the toggle trait and no value text: "1" while on, "0" while off.
  if (n->info.value.empty() && hasToggleTrait() && wb::native::detail::iosTraits(n->info).toggleButton)
    return n->info.states.checked ? @"1" : @"0";
  // The value text, else a range-only node's percentage.
  const std::string text = wb::native::detail::iosValueText(n->info, ctx->strings());
  return text.empty() ? nil : nsString(text);
}

- (NSString*)accessibilityHint {
  wb::Context* ctx = [self wbContext];
  const wb::AccessNode* n = [self wbNode];
  if (!ctx || !n) return nil;
  // The description, ", invalid" for a node that holds a value it cannot accept, and the max length.
  const std::string text = wb::native::detail::iosHintText(n->info, ctx->strings());
  return text.empty() ? nil : nsString(text);
}

- (UIAccessibilityTraits)accessibilityTraits {
  const wb::AccessNode* n = [self wbNode];
  return n ? traitsOf(wb::native::detail::iosTraits(n->info)) : UIAccessibilityTraitNone;
}

- (CGRect)accessibilityFrame {
  wb::Context* ctx = [self wbContext];
  const wb::AccessNode* n = [self wbNode];
  id container = self.accessibilityContainer;
  if (!ctx || !n || ![container isKindOfClass:[UIView class]]) return CGRectZero;
  const wb::Rect r = wb::native::detail::iosPointRect(n->rect, ctx->userScale());
  return UIAccessibilityConvertFrameToScreenCoordinates(CGRectMake(r.x, r.y, r.w, r.h), (UIView*)container);
}

- (BOOL)accessibilityActivate {
  wb::Context* ctx = [self wbContext];
  if (!ctx || !ctx->accessibilityTree()) return NO;
  // NO makes VoiceOver tap at the element's place, where another row may be when its own is gone.
  return wb::native::detail::pressElement(*ctx, _binding) != wb::native::detail::ElementPress::NoAction ? YES : NO;
}

// Increment or Decrement. The action runs in the next update(), after VoiceOver has read the
// old value, so the node is recorded and that update's flush speaks the new one.
- (void)wbAdjust:(wb::AccessAction)action {
  WBAccessBridge* bridge = _bridge;
  wb::Context* ctx = bridge ? bridge.ctx : nullptr;
  if (!ctx || ![self wbRequest:action]) return;
  const std::optional<wb::AccessNodeId> node = _binding.node(*ctx);
  if (node) [bridge adjustments]->adjusted(*node, ctx->time());
}

- (void)accessibilityIncrement {
  [self wbAdjust:wb::AccessAction::Increment];
}

- (void)accessibilityDecrement {
  [self wbAdjust:wb::AccessAction::Decrement];
}

- (BOOL)accessibilityScroll:(UIAccessibilityScrollDirection)direction {
  wb::Context* ctx = [self wbContext];
  return ctx && wb::native::detail::scrollElement(*ctx, _binding, static_cast<int>(direction)) ? YES : NO;
}

- (BOOL)accessibilityPerformEscape {
  return [self wbRequestUp:wb::AccessAction::Dismiss];
}

// The Expand, Collapse, Menu, Refresh and Edit of what the element stands for, and those of the
// collapsed containers above it (which are no elements), each sent to what has it (elementActions).
- (NSArray<UIAccessibilityCustomAction*>*)accessibilityCustomActions {
  wb::Context* ctx = [self wbContext];
  if (!ctx) return nil;
  const std::vector<wb::native::detail::ElementAction> custom = wb::native::detail::elementActions(*ctx, _binding);
  if (custom.empty()) return nil;
  NSMutableArray<UIAccessibilityCustomAction*>* out = [NSMutableArray arrayWithCapacity:custom.size()];
  __weak WBAccessElement* weakSelf = self;
  for (const wb::native::detail::ElementAction& c : custom) {
    const wb::AccessAction action = c.action;
    const wb::detail::AccessBinding target = c.target;
    [out addObject:[[UIAccessibilityCustomAction alloc]
                       initWithName:nsString(c.name)
                      actionHandler:^BOOL(UIAccessibilityCustomAction*) {
                        WBAccessElement* element = weakSelf;
                        wb::Context* now = element ? [element wbContext] : nullptr;
                        return now && target.request(*now, action) ? YES : NO;
                      }]];
  }
  return out;
}

@end

namespace wb::native::detail {
namespace {

class IosAccessOut final : public AccessOut {
public:
  explicit IosAccessOut(std::shared_ptr<Shared> shared) : shared_(std::move(shared)), bridge_([WBAccessBridge new]) {
    std::shared_ptr<Shared> s = shared_;
    s->postScreenReader(readerRunning());
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    for (NSNotificationName name in
         @[ UIAccessibilityVoiceOverStatusDidChangeNotification, UIAccessibilitySwitchControlStatusDidChangeNotification ])
      observers_.push_back([center addObserverForName:name
                                               object:nil
                                                queue:NSOperationQueue.mainQueue
                                           usingBlock:^(NSNotification*) {
                                             s->postScreenReader(readerRunning());
                                           }]);
  }

  ~IosAccessOut() override {
    for (id observer : observers_) [NSNotificationCenter.defaultCenter removeObserver:observer];
    bridge_.ctx = nullptr;
    for (auto& entry : views_) clear(entry.second);
  }

  IosAccessOut(const IosAccessOut&) = delete;
  IosAccessOut& operator=(const IosAccessOut&) = delete;

  void accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) override {
    bridge_.ctx = &ctx;
    const IosFlushPlan plan = iosFlushPlan(events, [bridge_ adjustments], ctx.time());
    for (WindowId w : plan.rebuild) {
      auto it = views_.find(w);
      if (it != views_.end()) {
        rebuild(tree, w, it->second);
      } else {
        // Not an attached window (a world screen's, whose nodes hang under an OS window's root):
        // every view, cheaply right.
        for (auto& entry : views_) rebuild(tree, entry.first, entry.second);
      }
    }
    if (plan.screenChanged) UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, nil);
    else if (plan.layoutChanged) UIAccessibilityPostNotification(UIAccessibilityLayoutChangedNotification, nil);
    for (std::size_t i : plan.announcements)
      UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, nsString(events[i].text));
    // An adjusted node's new value, as an announcement of the value alone (what a UISlider
    // speaks). LayoutChanged with the element would re-read its label, traits and hint too, and
    // is not re-spoken for the element VoiceOver is already on.
    for (const AccessNodeId& node : plan.speakValues)
      if (const AccessNode* n = tree.node(node)) {
        const std::string text = iosValueText(n->info, ctx.strings());
        if (!text.empty()) UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, nsString(text));
      }
  }

  void attach(WindowId w, const NativeWindow& nw) override {
    if (nw.kind != HandleKind::UIKit || !nw.handle) return;
    detach(w);
    View& v = views_[w];
    v.host = (__bridge UIView*)nw.handle;
    // Attached while a tree is up: its elements now (the next TreeChanged may be far off).
    Context* ctx = bridge_.ctx;
    if (AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr) rebuild(*tree, w, v);
  }

  void detach(WindowId w) override {
    auto it = views_.find(w);
    if (it == views_.end()) return;
    clear(it->second);
    views_.erase(it);
  }

private:
  struct View {
    __weak UIView* host = nil;
    std::map<AccessNodeId, WBAccessElement*> elements;  // the view's elements by node, reused
  };

  void rebuild(AccessTree& tree, WindowId w, View& v) {
    UIView* view = v.host;
    if (!view) {
      v.elements.clear();
      return;
    }
    const std::vector<AccessNodeId> order = iosElementOrder(tree, w);
    std::map<AccessNodeId, WBAccessElement*> next;
    NSMutableArray<WBAccessElement*>* array = [NSMutableArray arrayWithCapacity:order.size()];
    for (const AccessNodeId& node : order) {
      WBAccessElement* element = nil;
      if (auto found = v.elements.find(node); found != v.elements.end()) {
        element = found->second;
      } else {
        element = [[WBAccessElement alloc] initWithAccessibilityContainer:view];
        [element wbSetBridge:bridge_ node:node];
      }
      if (next.emplace(node, element).second) [array addObject:element];
    }
    v.elements = std::move(next);
    view.accessibilityElements = array;
  }

  static void clear(View& v) {
    UIView* view = v.host;
    if (view) view.accessibilityElements = nil;
    v.elements.clear();
  }

  std::shared_ptr<Shared> shared_;
  WBAccessBridge* bridge_;
  std::map<WindowId, View> views_;
  std::vector<id> observers_;
};

}  // namespace

std::shared_ptr<AccessOut> makeIosAccessOut(std::shared_ptr<Shared> shared) {
  return std::make_shared<IosAccessOut>(std::move(shared));
}

AccessElementsProbe accessElementsForTesting(void* view, std::string_view label) {
  AccessElementsProbe probe;
  if (!view || ![NSThread isMainThread]) return probe;
  UIView* v = (__bridge UIView*)view;
  NSArray* elements = v.accessibilityElements;
  probe.count = static_cast<int>(elements.count);
  for (NSUInteger i = 0; i < elements.count; ++i) {
    id element = elements[i];
    const std::string text = utf8String([element accessibilityLabel]);
    if (i == 0) probe.firstLabel = text;
    if (text == label) probe.hasLabel = true;
  }
  return probe;
}

}  // namespace wb::native::detail
