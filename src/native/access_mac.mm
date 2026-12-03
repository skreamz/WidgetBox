// VoiceOver on macOS (Layer 4f): makeMacAccessOut, the macOS half of the native accessibility
// source (access_source.hpp). Compiled with -fobjc-arc; CMake defines WB_NATIVE_MAC_ACCESS with it,
// so access_source.cpp picks it and native.cpp leaves out its stand-in of accessElementsForTesting.
// Kept thin: the roles are macRole (access_map_desktop.hpp), the value text, the press action and
// the point rect the pure helpers of access_map.hpp, all tested on Linux.
//
// - Elements: each attached window's NSView gets accessibilityChildren set to one
//   WBMacAccessElement (an NSAccessibilityElement) per child of the window's root node. The tree is
//   hierarchical: an element's accessibilityChildren are the elements of its node's children, its
//   accessibilityParent the element of its node's parent, or the view for a child of the root. An
//   element holds its window id, its AccessNodeId and a weak WBMacAccessOwner, and each getter
//   reads the live tree (Context::accessibilityTree()->node) when asked: role and subrole from
//   macRole, label = name, help = description, value = iosValueText (a checkable's 0, 1 or 2 for
//   mixed), min and max from floatSafeRange(range), enabled, focused (the tree's focus), selected,
//   expanded, and the frame in screen points. With no tree, no attached window or no node, every
//   getter answers nil (NO, NSZeroRect).
// - The elements are cached per attached window (a std::map keyed by AccessNodeId: the id has
//   padding, so an NSValue key would compare garbage) and reused while their node stays, so
//   VoiceOver keeps its place. A TreeChanged (or ScreenChanged) rebuilds the window's cache from
//   its tree and sets the view's accessibilityChildren again; an element whose node went is
//   dropped from the cache and, if VoiceOver still holds it, answers nil.
// - Frames: the node rect (layout units) times Context::userScale() is the view's points (window
//   units are points on macOS, as on iOS: iosPointRect); y is flipped within the view's bounds
//   unless the view isFlipped (SDL's is not), then convertRect:toView:nil and
//   convertRectToScreen: give screen points.
// - Actions call Context::requestAccessibilityAction on this (the host, main) thread and return its
//   result; the action runs in the next update(). accessibilityPerformPress: iosActivateAction;
//   accessibilityPerformIncrement and accessibilityPerformDecrement; accessibilityPerformShowMenu:
//   ShowMenu; accessibilityPerformCancel: Dismiss; setAccessibilityFocused:YES: Focus;
//   setAccessibilityExpanded:: Expand or Collapse; setAccessibilityValue: with an NSString: SetText.
//   isAccessibilitySelectorAllowed: answers those from the node's actions.
// - Notifications (NSAccessibilityPostNotification) after each flush: FocusChanged ->
//   FocusedUIElementChanged on the new element; TreeChanged -> LayoutChanged on the view;
//   ScreenChanged -> LayoutChanged on the view with NSAccessibilityUIElementsKey (the window's
//   top-level elements); ValueChanged -> ValueChanged and NodeChanged -> TitleChanged on the
//   element, when VoiceOver may know it (it is cached); Announcement -> AnnouncementRequested on
//   NSApp with the text and a priority (High when assertive, else Medium). macOS has no live
//   regions, so a live node's announcements are kept.
//
// The reader (Global Constraints: no tree and no per-frame work without one):
// - NSWorkspace's voiceOverEnabled (10.13+), observed with KVO and read by refresh(); its value is
//   posted at construction.
// - Or the first accessibilityChildren query of an attached view (an assistive client walking the
//   window). There is no notification for that, so the getter is wrapped: the attached view's
//   class ([view class]) gets an accessibilityChildren that marks the reader active when the view
//   carries this bridge's tag (an associated object), then calls the class's own implementation.
//   The class is wrapped once, however many of its views are attached, and the wrap is undone
//   when the last of them is detached. The wrap is class-wide: every view of that class (all of
//   SDL's content views, in an SDL app) runs it, and an untagged view only pays one
//   objc_getAssociatedObject. When the class had an implementation of its own it is restored
//   exactly (unless someone replaced ours meanwhile: then ours stays, forwarding). When it only
//   inherited one, ours was added to it, and the Objective-C runtime cannot remove a method: it
//   stays, forwarding to the superclass's current implementation, and is re-armed by the next
//   attach.
// - The first query answers with what the view holds then (no tree: no elements, the root only);
//   the poll after it applies the reader, the update builds the tree, and its flush publishes the
//   elements and posts LayoutChanged.
// - What clears it: the flag turning false (seen by KVO or refresh). Until then a query-activated
//   reader stays active.
//
// Threads: the main thread only, which is the host thread on macOS. VoiceOver asks the elements
// from the main run loop, between the App's iterations. A KVO change delivered elsewhere is sent
// to the main queue. Text reaches NSString through UTF-16 (utf16Of): UTF-8 conversion gives nil on
// invalid input. The role strings are ASCII literals, converted with their length.
//
// Ownership (ARC): MacAccessOut holds the State (C++) and the WBMacAccessOwner, which points at
// the State; elements, view tags and the KVO observer hold the owner weakly; the State holds the
// views weakly and the cached elements strongly. Detach erases the window (its elements resolve
// nothing), clears the view's accessibilityChildren and tag, and unwraps the class; destruction
// detaches every window, removes the KVO observer and shuts the owner down (alive = NO, no State),
// so an element VoiceOver still holds answers nil.
//
// Limits: hit testing (accessibilityHitTest: on the view) and the text attributes (selected range,
// character counts) are not provided: VoiceOver reaches the elements by navigation, and a text
// field's value is read and set whole.

// AssertMacros (through Foundation) would otherwise define check, verify and require as macros.
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0

#include <TargetConditionals.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The core headers before Foundation and AppKit.
#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>

#include "access_map.hpp"
#include "access_map_desktop.hpp"
#include "access_source.hpp"
#include "native_detail.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <objc/runtime.h>

static_assert(__cplusplus > 202002L, "access_mac.mm must build as C++23 or later");
static_assert(sizeof(unichar) == sizeof(char16_t), "NSString characters are UTF-16 code units");

@class WBMacAccessElement;
@class WBMacAccessOwner;

namespace wb::native::detail::mac {

// One attached window.
struct View {
  __weak NSView* view = nil;
  // The class whose accessibilityChildren was wrapped at attach (unwrapped at detach). Classes
  // are never deallocated.
  __unsafe_unretained Class wrapped = Nil;
  std::map<AccessNodeId, WBMacAccessElement*> elements;  // by node, reused across rebuilds
  NSArray* top = nil;  // the view's accessibilityChildren: the root's children's elements
};

// What the elements reach the Context through. Main thread only.
struct State {
  Context* ctx = nullptr;  // set by each flush; the Platform goes before its Context
  std::shared_ptr<Shared> shared;
  __weak WBMacAccessOwner* owner = nil;
  std::map<WindowId, View> views;
  bool flag = false;     // NSWorkspace.voiceOverEnabled, as last read
  bool queried = false;  // an attached view's children were asked for while the flag was off
  bool settingChildren = false;  // inside our own setAccessibilityChildren: (not a query)

  void readerFlag(bool on) {
    // Turning false clears a query-activated reader too.
    if (!on && flag) queried = false;
    flag = on;
    shared->postScreenReader(flag || queried);
  }
  void viewQueried() {
    if (settingChildren || flag || queried) return;
    queried = true;
    shared->postScreenReader(true);
  }
};

}  // namespace wb::native::detail::mac

namespace {

namespace nd = wb::native::detail;

char kViewTagKey;        // the associated object marking an attached view (its address)
char kVoiceOverContext;  // the KVO context of the voiceOverEnabled observation (its address)

// The NSString of UTF-8 text, through UTF-16 (an invalid byte becomes U+FFFD).
NSString* nsString(std::string_view utf8) {
  const std::u16string u = nd::utf16Of(utf8);
  return [[NSString alloc] initWithCharacters:reinterpret_cast<const unichar*>(u.data()) length:u.size()];
}

// The UTF-8 text of an NSString (nil: empty).
std::string utf8String(NSString* s) {
  if (!s) return {};
  std::u16string u(static_cast<std::size_t>(s.length), u'\0');
  if (!u.empty()) [s getCharacters:reinterpret_cast<unichar*>(u.data()) range:NSMakeRange(0, s.length)];
  return nd::utf8Of(u);
}

// An ASCII literal (macRole's) as an NSString, by its length (not NUL-terminated); empty: nil.
NSString* literalString(std::string_view ascii) {
  if (ascii.empty()) return nil;
  return [[NSString alloc] initWithBytes:ascii.data() length:ascii.size() encoding:NSUTF8StringEncoding];
}

bool voiceOverEnabled() { return NSWorkspace.sharedWorkspace.voiceOverEnabled ? true : false; }

}  // namespace

// The State's face to the Objective-C side. liveState is null once the out is gone.
@interface WBMacAccessOwner : NSObject
- (instancetype)initWithState:(wb::native::detail::mac::State*)state;
- (wb::native::detail::mac::State*)liveState;
- (void)shutDown;
- (void)viewQueried;
- (void)voiceOverChanged;
@end

@implementation WBMacAccessOwner {
  wb::native::detail::mac::State* _state;
  BOOL _alive;
}

- (instancetype)initWithState:(wb::native::detail::mac::State*)state {
  self = [super init];
  if (self) {
    _state = state;
    _alive = YES;
  }
  return self;
}

- (wb::native::detail::mac::State*)liveState {
  return _alive ? _state : nullptr;
}

- (void)shutDown {
  _alive = NO;
  _state = nullptr;
}

- (void)viewQueried {
  if (wb::native::detail::mac::State* s = [self liveState]) s->viewQueried();
}

- (void)voiceOverChanged {
  if (wb::native::detail::mac::State* s = [self liveState]) s->readerFlag(voiceOverEnabled());
}

@end

// The associated object on an attached view: whose view it is.
@interface WBMacViewTag : NSObject
@property(nonatomic, weak) WBMacAccessOwner* owner;
@end

@implementation WBMacViewTag
@end

// Observes NSWorkspace's voiceOverEnabled (KVO) for the owner.
@interface WBVoiceOverObserver : NSObject
@property(nonatomic, weak) WBMacAccessOwner* owner;
@end

@implementation WBVoiceOverObserver

- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
  if (context != &kVoiceOverContext) {
    [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
    return;
  }
  __weak WBMacAccessOwner* weakOwner = self.owner;
  void (^apply)(void) = ^{
    [weakOwner voiceOverChanged];
  };
  if (NSThread.isMainThread) apply();
  else dispatch_async(dispatch_get_main_queue(), apply);
}

@end

@interface WBMacAccessElement : NSAccessibilityElement
- (instancetype)initWithOwner:(WBMacAccessOwner*)owner window:(wb::WindowId)window node:(wb::AccessNodeId)node;
@end

namespace wb::native::detail::mac {

// What an element's getter reads, resolved on each call: all set, or node null (answer nil).
struct Live {
  State* state = nullptr;
  View* view = nullptr;
  NSView* host = nil;
  Context* ctx = nullptr;
  AccessTree* tree = nullptr;
  const AccessNode* node = nullptr;  // valid until the next flush: read it at once
};

namespace {

// The window's element for a node: the cached one, else a new one (cached).
WBMacAccessElement* elementFor(State& s, WindowId w, View& v, AccessNodeId nodeId) {
  if (auto it = v.elements.find(nodeId); it != v.elements.end()) return it->second;
  WBMacAccessOwner* owner = s.owner;
  WBMacAccessElement* e = [[WBMacAccessElement alloc] initWithOwner:owner window:w node:nodeId];
  v.elements.emplace(nodeId, e);
  return e;
}

Live resolve(WBMacAccessOwner* owner, WindowId w, AccessNodeId nodeId) {
  Live out;
  State* s = owner ? [owner liveState] : nullptr;
  if (!s || !s->ctx) return out;
  const auto it = s->views.find(w);
  if (it == s->views.end()) return out;
  NSView* host = it->second.view;
  AccessTree* tree = s->ctx->accessibilityTree();
  if (!host || !tree) return out;
  const AccessNode* n = tree->node(nodeId);
  if (!n) return out;
  out.state = s;
  out.view = &it->second;
  out.host = host;
  out.ctx = s->ctx;
  out.tree = tree;
  out.node = n;
  return out;
}

// Requests the action at the node; whether the Context queued it.
bool request(const Live& l, AccessAction action, AccessArgs args = {}) {
  if (!l.node) return false;
  const AccessNodeId target = l.node->id;
  return l.ctx->requestAccessibilityAction(target, action, std::move(args));
}

// ---- The class wrap of accessibilityChildren ----

using ChildrenImp = NSArray* (*)(id, SEL);

// One wrapped class. Made on its first wrap and never freed: its IMP may be installed for good
// (see the top of this file).
struct ClassWrap {
  IMP wrapper = nullptr;   // ours
  IMP original = nullptr;  // own: the class's implementation we replaced
  bool added = false;      // the class only inherited one: ours was added, it forwards to the super
  bool installed = false;  // ours is in the class's method (or in a chain someone built on it)
  int views = 0;           // attached views of the class
};

std::map<const void*, ClassWrap*>& classWraps() {
  static auto* wraps = new std::map<const void*, ClassWrap*>();
  return *wraps;
}

// A query of `view`'s children: a tagged (attached) view's marks the reader active.
void childrenQueried(id view) {
  if (!NSThread.isMainThread) return;
  WBMacViewTag* tag = objc_getAssociatedObject(view, &kViewTagKey);
  if (!tag) return;
  [tag.owner viewQueried];
}

void wrapClass(Class cls) {
  const SEL sel = @selector(accessibilityChildren);
  ClassWrap*& slot = classWraps()[(__bridge const void*)cls];
  if (!slot) {
    ClassWrap* wrap = new ClassWrap();
    slot = wrap;
    Class superclass = class_getSuperclass(cls);
    wrap->wrapper = imp_implementationWithBlock(^NSArray*(id view) {
      childrenQueried(view);
      IMP next = wrap->added ? (superclass ? class_getMethodImplementation(superclass, sel) : nullptr) : wrap->original;
      return next ? reinterpret_cast<ChildrenImp>(next)(view, sel) : nil;
    });
    Method inherited = class_getInstanceMethod(cls, sel);
    if (!inherited) return;  // not an NSView: nothing to wrap (attach takes NSViews only)
    if (class_addMethod(cls, sel, wrap->wrapper, method_getTypeEncoding(inherited))) {
      wrap->added = true;
    } else {
      wrap->original = method_setImplementation(class_getInstanceMethod(cls, sel), wrap->wrapper);
    }
    wrap->installed = true;
  } else if (!slot->installed) {
    if (Method own = class_getInstanceMethod(cls, sel)) {
      slot->original = method_setImplementation(own, slot->wrapper);
      slot->installed = true;
    }
  }
  ++slot->views;
}

void unwrapClass(Class cls) {
  const auto it = classWraps().find((__bridge const void*)cls);
  if (it == classWraps().end()) return;
  ClassWrap* wrap = it->second;
  if (wrap->views > 0) --wrap->views;
  if (wrap->views > 0 || wrap->added || !wrap->installed) return;
  Method own = class_getInstanceMethod(cls, @selector(accessibilityChildren));
  // Restored only while ours is the method's: an implementation someone set over ours calls ours,
  // which keeps forwarding to the original.
  if (own && method_getImplementation(own) == wrap->wrapper) {
    method_setImplementation(own, wrap->original);
    wrap->installed = false;
  }
}

}  // namespace
}  // namespace wb::native::detail::mac

@implementation WBMacAccessElement {
  __weak WBMacAccessOwner* _owner;
  wb::WindowId _window;
  wb::AccessNodeId _node;
}

- (instancetype)initWithOwner:(WBMacAccessOwner*)owner window:(wb::WindowId)window node:(wb::AccessNodeId)node {
  self = [super init];
  if (self) {
    _owner = owner;
    _window = window;
    _node = node;
  }
  return self;
}

- (wb::native::detail::mac::Live)wbLive {
  return wb::native::detail::mac::resolve(_owner, _window, _node);
}

// The element of another node of this element's window (its parent, a child).
- (id)wbElementFor:(const wb::native::detail::mac::Live&)live node:(wb::AccessNodeId)node {
  return wb::native::detail::mac::elementFor(*live.state, _window, *live.view, node);
}

// ---- Getters ----

- (BOOL)isAccessibilityElement {
  return [self wbLive].node ? YES : NO;
}

- (NSString*)accessibilityRole {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node ? literalString(wb::native::detail::macRole(*l.node).role) : nil;
}

- (NSString*)accessibilitySubrole {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node ? literalString(wb::native::detail::macRole(*l.node).subrole) : nil;
}

- (NSString*)accessibilityRoleDescription {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const wb::native::detail::MacRole r = wb::native::detail::macRole(*l.node);
  NSString* role = literalString(r.role);
  return role ? NSAccessibilityRoleDescription(role, literalString(r.subrole)) : nil;
}

- (NSString*)accessibilityLabel {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && !l.node->info.name.empty() ? nsString(l.node->info.name) : nil;
}

- (NSString*)accessibilityHelp {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && !l.node->info.description.empty() ? nsString(l.node->info.description) : nil;
}

- (id)accessibilityValue {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const wb::AccessStates& st = l.node->info.states;
  // A checkbox's AXValue: 0 off, 1 on, 2 mixed.
  if (st.checkable) return @(st.mixed ? 2 : st.checked ? 1 : 0);
  const std::string text = wb::native::detail::iosValueText(l.node->info);
  return text.empty() ? nil : nsString(text);
}

- (id)accessibilityMinValue {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node || !l.node->info.range) return nil;
  return @(wb::native::detail::floatSafeRange(*l.node->info.range).min);
}

- (id)accessibilityMaxValue {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node || !l.node->info.range) return nil;
  return @(wb::native::detail::floatSafeRange(*l.node->info.range).max);
}

- (NSArray*)accessibilityChildren {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  // A copy: creating elements touches no tree, but the list is read once, here.
  const std::vector<wb::AccessNodeId> kids = l.node->children;
  NSMutableArray* out = [NSMutableArray arrayWithCapacity:kids.size()];
  for (const wb::AccessNodeId& c : kids) [out addObject:[self wbElementFor:l node:c]];
  return out;
}

- (id)accessibilityParent {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const wb::AccessNodeId parent = l.node->parent;
  const wb::AccessNode* root = l.tree->root(_window);
  if (parent == wb::AccessNodeId{} || (root && parent == root->id)) return l.host;
  return [self wbElementFor:l node:parent];
}

- (id)accessibilityWindow {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node ? l.host.window : nil;
}

- (id)accessibilityTopLevelUIElement {
  return [self accessibilityWindow];
}

- (BOOL)isAccessibilityEnabled {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && !l.node->info.states.disabled ? YES : NO;
}

- (BOOL)isAccessibilityFocused {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return NO;
  const std::optional<wb::AccessNodeId> focus = l.tree->focus();
  return focus && *focus == _node ? YES : NO;
}

- (BOOL)isAccessibilitySelected {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && l.node->info.states.selected ? YES : NO;
}

- (BOOL)isAccessibilityExpanded {
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && l.node->info.states.expanded ? YES : NO;
}

// Screen points: the node rect times userScale is the view's points, y-up unless the view is
// flipped, then through the window to the screen.
- (NSRect)accessibilityFrame {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return NSZeroRect;
  NSWindow* window = l.host.window;
  if (!window) return NSZeroRect;
  const wb::Rect r = wb::native::detail::iosPointRect(l.node->rect, l.ctx->userScale());
  if (r.w <= 0 || r.h <= 0) return NSZeroRect;
  const NSRect bounds = l.host.bounds;
  const CGFloat x = bounds.origin.x + r.x;
  const CGFloat y = [l.host isFlipped] ? bounds.origin.y + r.y : bounds.origin.y + bounds.size.height - r.y - r.h;
  const NSRect inView = NSMakeRect(x, y, r.w, r.h);
  return [window convertRectToScreen:[l.host convertRect:inView toView:nil]];
}

// ---- Actions ----

- (BOOL)wbRequest:(wb::AccessAction)action {
  return wb::native::detail::mac::request([self wbLive], action) ? YES : NO;
}

- (BOOL)accessibilityPerformPress {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return NO;
  const std::optional<wb::AccessAction> action = wb::native::detail::iosActivateAction(l.node->info.actions);
  return action && wb::native::detail::mac::request(l, *action) ? YES : NO;
}

- (BOOL)accessibilityPerformIncrement {
  return [self wbRequest:wb::AccessAction::Increment];
}

- (BOOL)accessibilityPerformDecrement {
  return [self wbRequest:wb::AccessAction::Decrement];
}

- (BOOL)accessibilityPerformShowMenu {
  return [self wbRequest:wb::AccessAction::ShowMenu];
}

- (BOOL)accessibilityPerformCancel {
  return [self wbRequest:wb::AccessAction::Dismiss];
}

- (void)setAccessibilityFocused:(BOOL)focused {
  if (focused) [self wbRequest:wb::AccessAction::Focus];
}

- (void)setAccessibilityExpanded:(BOOL)expanded {
  [self wbRequest:expanded ? wb::AccessAction::Expand : wb::AccessAction::Collapse];
}

- (void)setAccessibilityValue:(id)value {
  if (![value isKindOfClass:[NSString class]]) return;
  wb::AccessArgs args;
  args.text = utf8String((NSString*)value);
  wb::native::detail::mac::request([self wbLive], wb::AccessAction::SetText, std::move(args));
}

- (BOOL)isAccessibilitySelectorAllowed:(SEL)selector {
  std::optional<wb::AccessAction> action, other;
  bool press = false;
  if (selector == @selector(accessibilityPerformPress)) press = true;
  else if (selector == @selector(accessibilityPerformIncrement)) action = wb::AccessAction::Increment;
  else if (selector == @selector(accessibilityPerformDecrement)) action = wb::AccessAction::Decrement;
  else if (selector == @selector(accessibilityPerformShowMenu)) action = wb::AccessAction::ShowMenu;
  else if (selector == @selector(accessibilityPerformCancel)) action = wb::AccessAction::Dismiss;
  else if (selector == @selector(setAccessibilityFocused:)) action = wb::AccessAction::Focus;
  else if (selector == @selector(setAccessibilityValue:)) action = wb::AccessAction::SetText;
  else if (selector == @selector(setAccessibilityExpanded:)) {
    action = wb::AccessAction::Expand;
    other = wb::AccessAction::Collapse;
  } else {
    return [super isAccessibilitySelectorAllowed:selector];
  }
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return NO;
  const wb::AccessActions& actions = l.node->info.actions;
  if (press) return wb::native::detail::iosActivateAction(actions) ? YES : NO;
  return actions.has(*action) || (other && actions.has(*other)) ? YES : NO;
}

@end

namespace wb::native::detail {
namespace {

class MacAccessOut final : public AccessOut {
public:
  explicit MacAccessOut(std::shared_ptr<Shared> shared)
      : state_(std::make_unique<mac::State>()), owner_([[WBMacAccessOwner alloc] initWithState:state_.get()]),
        observer_([WBVoiceOverObserver new]) {
    state_->shared = std::move(shared);
    state_->owner = owner_;
    observer_.owner = owner_;
    [NSWorkspace.sharedWorkspace addObserver:observer_
                                  forKeyPath:@"voiceOverEnabled"
                                     options:0
                                     context:&kVoiceOverContext];
    state_->readerFlag(voiceOverEnabled());
  }

  ~MacAccessOut() override {
    [NSWorkspace.sharedWorkspace removeObserver:observer_ forKeyPath:@"voiceOverEnabled" context:&kVoiceOverContext];
    while (!state_->views.empty()) detach(state_->views.begin()->first);
    [owner_ shutDown];
  }

  MacAccessOut(const MacAccessOut&) = delete;
  MacAccessOut& operator=(const MacAccessOut&) = delete;

  void accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) override {
    state_->ctx = &ctx;
    using Kind = AccessEvent::Kind;
    // The windows to rebuild, and those whose modal state changed.
    std::vector<WindowId> rebuilt, screens;
    bool all = false;
    for (const AccessEvent& e : events) {
      if (e.kind != Kind::TreeChanged && e.kind != Kind::ScreenChanged) continue;
      if (!state_->views.contains(e.window)) {
        // Not an attached window (a world screen's, whose nodes hang under an OS window's root):
        // every view, cheaply right.
        all = true;
        continue;
      }
      if (std::find(rebuilt.begin(), rebuilt.end(), e.window) == rebuilt.end()) rebuilt.push_back(e.window);
      if (e.kind == Kind::ScreenChanged && std::find(screens.begin(), screens.end(), e.window) == screens.end())
        screens.push_back(e.window);
    }
    if (all) {
      rebuilt.clear();
      for (const auto& entry : state_->views) rebuilt.push_back(entry.first);
    }
    for (const WindowId w : rebuilt) {
      const auto it = state_->views.find(w);
      if (it == state_->views.end()) continue;
      mac::View& v = it->second;
      rebuild(tree, w, v);
      NSView* host = v.view;
      if (!host) continue;
      if (std::find(screens.begin(), screens.end(), w) != screens.end())
        NSAccessibilityPostNotificationWithUserInfo(host, NSAccessibilityLayoutChangedNotification,
                                                    @{NSAccessibilityUIElementsKey : v.top ? v.top : @[]});
      else
        NSAccessibilityPostNotification(host, NSAccessibilityLayoutChangedNotification);
    }
    for (const AccessEvent& e : events) {
      switch (e.kind) {
        case Kind::FocusChanged:
          if (WBMacAccessElement* element = elementOf(tree, e, true))
            NSAccessibilityPostNotification(element, NSAccessibilityFocusedUIElementChangedNotification);
          break;
        case Kind::ValueChanged:
          if (WBMacAccessElement* element = elementOf(tree, e, false))
            NSAccessibilityPostNotification(element, NSAccessibilityValueChangedNotification);
          break;
        case Kind::NodeChanged:
          if (WBMacAccessElement* element = elementOf(tree, e, false))
            NSAccessibilityPostNotification(element, NSAccessibilityTitleChangedNotification);
          break;
        case Kind::Announcement: announce(e); break;
        case Kind::TreeChanged:
        case Kind::ScreenChanged: break;  // above
      }
    }
  }

  void attach(WindowId w, const NativeWindow& nw) override {
    if (nw.kind != HandleKind::Cocoa || !nw.handle) return;
    detach(w);
    NSView* host = (__bridge NSView*)nw.handle;
    mac::View& v = state_->views[w];
    v.view = host;
    v.wrapped = [host class];
    mac::wrapClass(v.wrapped);
    WBMacViewTag* tag = [WBMacViewTag new];
    tag.owner = owner_;
    objc_setAssociatedObject(host, &kViewTagKey, tag, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    // Attached while a tree is up: its elements now (the next TreeChanged may be far off).
    // Otherwise none: the first query answers with the root only.
    Context* ctx = state_->ctx;
    if (AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr) {
      rebuild(*tree, w, v);
    } else {
      v.top = @[];
      setChildren(host, v.top);
    }
  }

  void detach(WindowId w) override {
    const auto it = state_->views.find(w);
    if (it == state_->views.end()) return;
    NSView* host = it->second.view;
    Class cls = it->second.wrapped;
    // Erased first: from here on the window's elements resolve nothing.
    state_->views.erase(it);
    if (host) {
      setChildren(host, nil);
      WBMacViewTag* tag = objc_getAssociatedObject(host, &kViewTagKey);
      if (tag && tag.owner == owner_)
        objc_setAssociatedObject(host, &kViewTagKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (cls) mac::unwrapClass(cls);
  }

  void refresh() override { state_->readerFlag(voiceOverEnabled()); }

private:
  // Sets the view's accessibilityChildren without counting as a query.
  void setChildren(NSView* host, NSArray* children) {
    state_->settingChildren = true;
    host.accessibilityChildren = children;
    state_->settingChildren = false;
  }

  // The window's cache from its tree: every node under the root keeps its element (or gets one);
  // the others are dropped. The view's children are the root's children's elements.
  void rebuild(AccessTree& tree, WindowId w, mac::View& v) {
    NSView* host = v.view;
    if (!host) {
      v.elements.clear();
      v.top = nil;
      return;
    }
    std::map<AccessNodeId, WBMacAccessElement*> next;
    NSMutableArray* top = [NSMutableArray array];
    // Adds the node's element to next (reused, else new); false when it was there already.
    auto keep = [&](AccessNodeId nodeId) -> WBMacAccessElement* {
      if (next.contains(nodeId)) return nil;
      WBMacAccessElement* e = nil;
      if (auto found = v.elements.find(nodeId); found != v.elements.end()) e = found->second;
      else e = [[WBMacAccessElement alloc] initWithOwner:owner_ window:w node:nodeId];
      next.emplace(nodeId, e);
      return e;
    };
    std::vector<AccessNodeId> pending;
    if (const AccessNode* root = tree.root(w)) {
      const std::vector<AccessNodeId>& rootChildren = root->children;
      for (const AccessNodeId& c : rootChildren)
        if (WBMacAccessElement* e = keep(c)) {
          [top addObject:e];
          pending.push_back(c);
        }
    }
    while (!pending.empty()) {
      const AccessNodeId cur = pending.back();
      pending.pop_back();
      const AccessNode* n = tree.node(cur);
      if (!n) continue;
      const std::vector<AccessNodeId>& kids = n->children;
      for (const AccessNodeId& c : kids)
        if (keep(c)) pending.push_back(c);
    }
    v.elements = std::move(next);
    v.top = top;
    setChildren(host, top);
  }

  // The element of a node event's node in the attached window that holds it (the node's window,
  // else the event's), created when `create`, else only one VoiceOver may know (cached). Null for
  // no node, a window's root, or no attached window.
  WBMacAccessElement* elementOf(AccessTree& tree, const AccessEvent& e, bool create) {
    if (e.node == AccessNodeId{}) return nil;
    const AccessNode* n = tree.node(e.node);
    if (!n) return nil;
    WindowId w = n->window;
    auto it = state_->views.find(w);
    if (it == state_->views.end()) {
      w = e.window;
      it = state_->views.find(w);
    }
    if (it == state_->views.end() || !it->second.view) return nil;
    const AccessNode* root = tree.root(w);
    if (root && root->id == e.node) return nil;
    mac::View& v = it->second;
    if (create) return mac::elementFor(*state_, w, v, e.node);
    const auto found = v.elements.find(e.node);
    return found != v.elements.end() ? found->second : nil;
  }

  static void announce(const AccessEvent& e) {
    id app = NSApp;
    if (!app || e.text.empty()) return;
    const NSAccessibilityPriorityLevel priority =
        e.live == AccessLive::Assertive ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium;
    NSAccessibilityPostNotificationWithUserInfo(
        app, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey : nsString(e.text), NSAccessibilityPriorityKey : @(priority)});
  }

  std::unique_ptr<mac::State> state_;
  WBMacAccessOwner* owner_;
  WBVoiceOverObserver* observer_;
};

}  // namespace

std::shared_ptr<AccessOut> makeMacAccessOut(std::shared_ptr<Shared> shared) {
  return std::make_shared<MacAccessOut>(std::move(shared));
}

AccessElementsProbe accessElementsForTesting(void* view, std::string_view label) {
  AccessElementsProbe probe;
  if (!view || !NSThread.isMainThread) return probe;
  NSView* v = (__bridge NSView*)view;
  NSArray* elements = v.accessibilityChildren;
  probe.count = static_cast<int>(elements.count);
  for (NSUInteger i = 0; i < elements.count; ++i) {
    id element = elements[i];
    if (![element respondsToSelector:@selector(accessibilityLabel)]) continue;
    const std::string text = utf8String([element accessibilityLabel]);
    if (i == 0) probe.firstLabel = text;
    if (text == label) probe.hasLabel = true;
  }
  return probe;
}

}  // namespace wb::native::detail
