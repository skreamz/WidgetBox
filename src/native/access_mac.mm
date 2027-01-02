// VoiceOver on macOS (Layer 4f): makeMacAccessOut, the macOS half of the native accessibility
// source (access_source.hpp). Compiled with -fobjc-arc; CMake defines WB_NATIVE_MAC_ACCESS with it,
// so access_source.cpp picks it and native.cpp leaves out its stand-in of accessElementsForTesting.
// Kept thin: the roles are macRole (access_map_desktop.hpp), the value text, the press action and
// the point rect the pure helpers of access_map.hpp, all tested on Linux.
//
// - Elements: each attached window's NSView answers accessibilityChildren with one
//   WBMacAccessElement (an NSAccessibilityElement) per child of the window's root node. The tree is
//   hierarchical: an element's accessibilityChildren are the elements of its node's children, its
//   accessibilityParent the element of its node's parent, or, for a child of the root, the view's
//   unignored ancestor (NSAccessibilityUnignoredAncestor: a plain NSView is ignored, so the
//   window). An element holds its window id, its AccessNodeId and a weak WBMacAccessOwner, and each
//   getter reads the live tree (Context::accessibilityTree()->node) when asked: role and subrole
//   from macRole, label = name, help = descriptionText; value: a Heading's level (headingLevel), a
//   checkable's 0, 1 or 2 (mixed), a range node's number (floatSafeRange(range).now, its value
//   text as accessibilityValueDescription), else iosValueText; min and max from the range;
//   enabled, focused (the tree's focus), selected, expanded, and the frame in screen points. With
//   no tree, no attached window or no node, every getter answers nil (NO, NSZeroRect).
// - The view's own answers: accessibilityChildren, accessibilityHitTest: and
//   accessibilityFocusedUIElement of an attached view come from this bridge (see the class wrap
//   below), not from NSView's storage: the children are the array held by the view's tag (an
//   associated object); a hit test is the screen point taken back through the frame path to
//   layout units, then AccessTree::hitTest (the innermost node; the root means none: the view's
//   own answer); the focused element is that of the tree's focus when it is in the view's window.
//   setAccessibilityChildren: is called with the same array too, a harmless fallback. An element
//   answers accessibilityHitTest: and accessibilityFocusedUIElement with its deepest descendant
//   that is hit or focused, else itself.
// - The elements are cached per attached window (a std::map keyed by AccessNodeId: the id has
//   padding, so an NSValue key would compare garbage) and reused while their node stays, so
//   VoiceOver keeps its place. A TreeChanged (or ScreenChanged) rebuilds the window's cache from
//   its tree and the view's children; an element whose node went is dropped from the cache and,
//   if VoiceOver still holds it, answers nil.
// - Frames: the node rect (layout units) times Context::userScale() is the view's points (window
//   units are points on macOS, as on iOS: iosPointRect); y is flipped within the view's bounds
//   unless the view isFlipped (SDL's is not), then convertRect:toView:nil and
//   convertRectToScreen: give screen points.
// - Actions call Context::requestAccessibilityAction on this (the host, main) thread and return its
//   result; the action runs in the next update(). accessibilityPerformPress: iosActivateAction;
//   accessibilityPerformIncrement and accessibilityPerformDecrement; accessibilityPerformShowMenu:
//   ShowMenu; accessibilityPerformCancel: Dismiss; setAccessibilityFocused:YES: Focus;
//   setAccessibilityExpanded:: Expand or Collapse; setAccessibilityValue: with an NSString: SetText;
//   setAccessibilitySelectedTextRange: (a text node's): SetSelection in bytes.
//   isAccessibilitySelectorAllowed: answers those from the node's actions.
// - Text (TextField, TextArea and SpinButton nodes): the character count, the selected range and
//   text, the insertion point's line, the visible range (all of it), the string of a range, the
//   line of an index and the range of a line ('\n'-terminated Line units of access_text), and the
//   frame of a range (the element's: no per-character rects reach the tree). Ranges are UTF-16
//   offsets into the value, converted from and to the selection's UTF-8 bytes by utf16Offset and
//   utf8Offset without a UTF-16 copy; a range past the value is clamped to it. Other elements
//   answer 0, empty ranges and nil, and isAccessibilitySelectorAllowed: hides the text getters
//   from them.
// - Notifications (NSAccessibilityPostNotification) after each flush: FocusChanged ->
//   FocusedUIElementChanged on the new element; TreeChanged -> LayoutChanged on the view;
//   ScreenChanged -> LayoutChanged on the view with NSAccessibilityUIElementsKey (the window's
//   top-level elements); ValueChanged -> ValueChanged on the element, and NodeChanged ->
//   TitleChanged when the name differs from the last one the element saw (a rect-only change posts
//   nothing; ValueChanged too when the name is the value, editableValue), ValueChanged when the
//   text to edit (AccessInfo::editText) differs from the last one the element saw or a
//   checkable's checked or mixed state differs, and RowExpanded or
//   RowCollapsed when an expandable's expanded state does, all only for an element VoiceOver may
//   know (cached). For a text node, either event
//   also posts SelectedTextChanged when the selection moved, and a NodeChanged posts ValueChanged
//   when the value differs, both against what the element last showed (kept per node on this
//   thread; dropped with the node, at detach, and when the reader goes inactive, so a new reader
//   never compares against stale state); Announcement ->
//   AnnouncementRequested on NSApp with the text and a priority (High when assertive, else
//   Medium). macOS has no live regions, so a live node's announcements are kept.
//
// The reader (Global Constraints: no tree and no per-frame work without one):
// - NSWorkspace's voiceOverEnabled (10.13+), observed with KVO and read by refresh(). At
//   construction it is recorded and posted only when on, and refresh() and KVO post the effective
//   state only when it differs from the last one posted: an initial "off" is never posted, so a
//   fresh Platform's refresh() and poll() do not override a reader state the host set itself, as
//   on Windows and Linux.
// - Or the first accessibilityChildren query of an attached view (an assistive client walking the
//   window). There is no notification for that, so the getter is wrapped (below).
// - The first query answers with the view's children then (no tree: none, the root only); the
//   poll after it applies the reader, the update builds the tree, and its flush publishes the
//   elements and posts LayoutChanged.
// - What clears it: the flag going from true to false (seen by KVO or refresh). Until then a
//   query-activated reader stays active.
// - A known cost (controller ruling): ANY accessibility client's first children query activates
//   the reader, not only VoiceOver's: a window manager, a password manager or an automation tool
//   walking the window turns the tree on, and it stays on until the VoiceOver flag next goes from
//   true to false. Windows behaves the same (any WM_GETOBJECT for the UIA root).
//
// The class wrap. accessibilityChildren, accessibilityHitTest: and accessibilityFocusedUIElement
// are replaced on the attached view's class ([view class]): for a view carrying this bridge's live
// tag they answer as above (accessibilityChildren also marks the reader); for any other view, or
// off the main thread, they call the class's own implementation. The class is wrapped once,
// however many of its views are attached, and the wrap is undone when the last of them is
// detached. The wrap is class-wide: every view of that class (all of SDL's content views, in an
// SDL app) runs it, and an untagged view only pays one objc_getAssociatedObject. A method the class
// implemented itself is restored exactly (unless someone replaced ours meanwhile: then ours stays,
// forwarding). A method it only inherited was added to it, and the Objective-C runtime cannot
// remove a method: ours stays, forwarding to the superclass's current implementation, and is
// re-armed by the next attach.
//
// Threads: the main thread only, which is the host thread on macOS. VoiceOver asks the elements
// from the main run loop, between the App's iterations. A KVO change delivered elsewhere is sent
// to the main queue. Text reaches NSString through UTF-16 (utf16Of): UTF-8 conversion gives nil on
// invalid input. The role strings are ASCII literals, converted with their length.
//
// Ownership (ARC): MacAccessOut holds the State (C++) and the WBMacAccessOwner, which points at
// the State; elements, view tags and the KVO observer hold the owner weakly; the State holds the
// views weakly and their tags and cached elements strongly. Detach erases the window (its
// elements resolve nothing), clears the view's children, removes the tag and unwraps the class;
// destruction detaches every window, removes the KVO observer and shuts the owner down
// (alive = NO, no State), so an element VoiceOver still holds answers nil.
//
// Limits: no per-character frames (accessibilityFrameForRange: is the element's frame) and no
// attributed strings.

// AssertMacros (through Foundation) would otherwise define check, verify and require as macros.
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0

#include <TargetConditionals.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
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
#include "access_text.hpp"
#include "native_detail.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <objc/runtime.h>

static_assert(__cplusplus > 202002L, "access_mac.mm must build as C++23 or later");
static_assert(sizeof(unichar) == sizeof(char16_t), "NSString characters are UTF-16 code units");

@class WBMacAccessElement;
@class WBMacAccessOwner;
@class WBMacViewTag;

namespace wb::native::detail::mac {

// What VoiceOver last saw of a text node (SelectedTextChanged and ValueChanged compare it): the
// selection's byte offsets and a key of the value (its stamp, else a hash of its bytes).
struct TextSeen {
  int selectionStart = -1, selectionEnd = -1;
  std::uint64_t valueKey = 0;
};

// One attached window.
struct View {
  __weak NSView* view = nil;
  WBMacViewTag* tag = nil;  // the view's associated tag (also held by the view)
  // The class wrapped at attach (unwrapped at detach). Classes are never deallocated.
  __unsafe_unretained Class wrapped = Nil;
  std::map<AccessNodeId, WBMacAccessElement*> elements;  // by node, reused across rebuilds
  NSArray* top = nil;  // the view's children: the root's children's elements
  // By text node; dropped with the node (rebuild), the window (detach) and the reader (readerFlag).
  std::map<AccessNodeId, TextSeen> textSeen;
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
  bool posted = false;  // the reader state last posted (none yet counts as off)

  // Posts the effective reader state when it differs from the last posted: never an initial
  // "off", which Shared would report as a change and so override a reader state the host set.
  void post(bool on) {
    if (on == posted) return;
    posted = on;
    shared->postScreenReader(on);
  }
  void readerFlag(bool on) {
    // Turning false clears a query-activated reader too.
    if (!on && flag) queried = false;
    flag = on;
    post(flag || queried);
    // No reader: no events reach the views, so what was seen goes stale. The next reader starts
    // afresh.
    if (!flag && !queried)
      for (auto& entry : views) entry.second.textSeen.clear();
  }
  void viewQueried() {
    if (settingChildren || flag || queried) return;
    queried = true;
    post(true);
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

- (void)voiceOverChanged {
  if (wb::native::detail::mac::State* s = [self liveState]) s->readerFlag(voiceOverEnabled());
}

@end

// The associated object on an attached view: whose view it is, for which window, and the
// children the view answers with.
@interface WBMacViewTag : NSObject
@property(nonatomic, weak) WBMacAccessOwner* owner;
@property(nonatomic, assign) wb::WindowId window;
@property(nonatomic, strong) NSArray* children;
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
// Records `name` as the one VoiceOver last saw; whether it differs from the previous record (the
// first record does not count as a change).
- (BOOL)wbNameChanged:(const std::string&)name;
// Records `text` (AccessInfo::editText) as the one VoiceOver last saw; whether it differs from the
// previous record, as wbNameChanged:.
- (BOOL)wbEditTextChanged:(const std::optional<std::string>&)text;
// Records `states` as the ones VoiceOver last saw; sets *toggle when the checked or mixed state
// differs from the previous record and *expanded when the expanded state does (the first record
// changes nothing). Either pointer may be null.
- (void)wbStatesChanged:(const wb::AccessStates&)states toggle:(BOOL*)toggle expanded:(BOOL*)expanded;
// The element stands for what its node is now (its actions go there): when it is made, and when
// VoiceOver reads its label or value.
- (void)wbBind;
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

// A new element for a node, with the node's current name and states recorded (TitleChanged,
// ValueChanged and RowExpanded compare), bound to what the node is.
WBMacAccessElement* newElement(WBMacAccessOwner* owner, WindowId w, AccessNodeId nodeId, AccessTree* tree) {
  WBMacAccessElement* e = [[WBMacAccessElement alloc] initWithOwner:owner window:w node:nodeId];
  if (const AccessNode* n = tree ? tree->node(nodeId) : nullptr) {
    [e wbNameChanged:n->info.name];
    [e wbEditTextChanged:n->info.editText];
    [e wbStatesChanged:n->info.states toggle:nullptr expanded:nullptr];
    [e wbBind];
  }
  return e;
}

// The window's element for a node: the cached one, else a new one (cached).
WBMacAccessElement* elementFor(State& s, WindowId w, View& v, AccessNodeId nodeId) {
  if (auto it = v.elements.find(nodeId); it != v.elements.end()) return it->second;
  WBMacAccessOwner* owner = s.owner;
  WBMacAccessElement* e = newElement(owner, w, nodeId, s.ctx ? s.ctx->accessibilityTree() : nullptr);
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

// The Context while the window is attached and there is a tree, else null. An element's actions need no
// node: the row it stands for may have another number now.
Context* liveContext(WBMacAccessOwner* owner, WindowId w) {
  State* s = owner ? [owner liveState] : nullptr;
  if (!s || !s->ctx || !s->ctx->accessibilityTree()) return nullptr;
  const auto it = s->views.find(w);
  return it != s->views.end() && it->second.view ? s->ctx : nullptr;
}

// Whether `node` is `ancestor` or under it.
bool within(AccessTree& tree, AccessNodeId node, AccessNodeId ancestor) {
  // Bounded: a malformed parent chain that loops ends the walk.
  constexpr int kMaxDepth = 1 << 16;
  const AccessNode* n = tree.node(node);
  for (int depth = 0; n && depth < kMaxDepth; ++depth) {
    if (n->id == ancestor) return true;
    if (n->parent == AccessNodeId{}) return false;
    n = tree.node(n->parent);
  }
  return false;
}

// The innermost node of window w at a screen point (the frame path backwards: screen, window,
// view, y-down, layout units), or none. May be the window's root.
std::optional<AccessNodeId> hitNode(Context& ctx, AccessTree& tree, WindowId w, NSView* host, NSPoint screen) {
  NSWindow* window = host.window;
  if (!window) return std::nullopt;
  const NSPoint inWindow = [window convertPointFromScreen:screen];
  const NSPoint inView = [host convertPoint:inWindow fromView:nil];
  const NSRect bounds = host.bounds;
  const CGFloat x = inView.x - bounds.origin.x;
  const CGFloat yDown = [host isFlipped] ? inView.y - bounds.origin.y : bounds.origin.y + bounds.size.height - inView.y;
  const float us = ctx.userScale();
  const double s = std::isfinite(us) && us > 0 ? static_cast<double>(us) : 1.0;
  const double lx = static_cast<double>(x) / s, ly = static_cast<double>(yDown) / s;
  if (!std::isfinite(lx) || !std::isfinite(ly)) return std::nullopt;
  return tree.hitTest(w, Vec2{static_cast<float>(lx), static_cast<float>(ly)});
}

// ---- Text: the attributes of TextField, TextArea and SpinButton nodes ----
// NSRange values are UTF-16 offsets into the node's value (info.value, which the selection's byte
// offsets index); utf16Offset and utf8Offset convert, without a UTF-16 copy. An NSRange past the
// value is clamped to it; one that ends inside a surrogate pair ends before the pair.

bool isTextNode(const AccessNode& n) {
  const AccessRole r = n.info.role;
  return r == AccessRole::TextField || r == AccessRole::TextArea || r == AccessRole::SpinButton;
}

// The node of a resolved element when it is a text node, else null.
const AccessNode* textOf(const Live& l) { return l.node && isTextNode(*l.node) ? l.node : nullptr; }

// The value's size as an int (the offset helpers take ints).
int sizeOf(std::string_view v) {
  return v.size() < static_cast<std::size_t>(std::numeric_limits<int>::max())
             ? static_cast<int>(v.size())
             : std::numeric_limits<int>::max();
}

// The value's length in UTF-16 units (NSString's length of it).
int utf16Length(std::string_view v) { return utf16Offset(v, sizeOf(v)); }

// The [start, end) bytes of an NSRange of UTF-16 units, clamped to the value.
ByteRange bytesOf(std::string_view v, NSRange range) {
  const NSUInteger n = static_cast<NSUInteger>(utf16Length(v));
  const NSUInteger loc = std::min(range.location, n);
  const NSUInteger len = std::min(range.length, n - loc);
  return {utf8Offset(v, static_cast<int>(loc)), utf8Offset(v, static_cast<int>(loc + len))};
}

// The NSRange of UTF-16 units of [start, end) bytes.
NSRange rangeOf(std::string_view v, ByteRange bytes) {
  const int start = utf16Offset(v, bytes.start), end = utf16Offset(v, bytes.end);
  return NSMakeRange(static_cast<NSUInteger>(start), static_cast<NSUInteger>(end > start ? end - start : 0));
}

// The selection's bytes, ordered and clamped; none (an end < 0) is a caret at the end.
ByteRange selectionOf(const AccessInfo& info) {
  const int size = sizeOf(info.value);
  int a = info.selectionStart < 0 ? size : std::min(info.selectionStart, size);
  int b = info.selectionEnd < 0 ? size : std::min(info.selectionEnd, size);
  if (a > b) std::swap(a, b);
  return {a, b};
}

// The caret's byte (the selection's end, which moves; none: the end).
int caretOf(const AccessInfo& info) {
  const int size = sizeOf(info.value);
  return info.selectionEnd < 0 ? size : std::min(info.selectionEnd, size);
}

// The UTF-8 bytes of [start, end) as an NSString.
NSString* stringOf(std::string_view v, ByteRange bytes) {
  return nsString(v.substr(static_cast<std::size_t>(bytes.start), static_cast<std::size_t>(bytes.end - bytes.start)));
}

// Lines are Line units (access_text: up to and including the next '\n'). The caret after a final
// '\n' is on the empty line after it, as in an NSTextView.
bool endsWithNewline(std::string_view v) { return !v.empty() && v.back() == '\n'; }

// The number of Line units (the empty line after a final '\n' not counted).
int lineUnits(std::string_view v) {
  int at = 0;
  return moveByUnits(v, at, TextUnit::Line, std::numeric_limits<int>::max());
}

// The line (from 0) holding a byte.
int lineOfByte(std::string_view v, int byte) {
  const int size = sizeOf(v);
  const int b = std::clamp(byte, 0, size);
  if (b == size && endsWithNewline(v)) return lineUnits(v);
  int at = unitAt(v, b, TextUnit::Line).start;
  return moveByUnits(v, at, TextUnit::Line, std::numeric_limits<int>::min());
}

// The bytes of a line (its '\n' included), or none past the last line.
std::optional<ByteRange> lineBytes(std::string_view v, NSInteger line) {
  if (line < 0 || line > std::numeric_limits<int>::max()) return std::nullopt;
  const int target = static_cast<int>(line);
  int at = 0;
  if (moveByUnits(v, at, TextUnit::Line, target) < target) return std::nullopt;
  const int size = sizeOf(v);
  if (at < size) return unitAt(v, at, TextUnit::Line);
  // At the end: line 0 of an empty value, or the empty line after a final '\n'.
  if (size == 0 || endsWithNewline(v)) return ByteRange{size, size};
  return std::nullopt;
}

// A text getter: allowed (isAccessibilitySelectorAllowed:) on text nodes only, so other elements
// do not show text attributes.
bool isTextGetter(SEL selector) {
  return selector == @selector(accessibilityNumberOfCharacters) ||
         selector == @selector(accessibilitySelectedTextRange) || selector == @selector(accessibilitySelectedText) ||
         selector == @selector(accessibilityInsertionPointLineNumber) ||
         selector == @selector(accessibilityVisibleCharacterRange) ||
         selector == @selector(accessibilityStringForRange:) || selector == @selector(accessibilityLineForIndex:) ||
         selector == @selector(accessibilityRangeForLine:) || selector == @selector(accessibilityFrameForRange:);
}

std::uint64_t valueKeyOf(const AccessInfo& info) {
  if (info.valueRevision != 0) return info.valueRevision;
  return static_cast<std::uint64_t>(std::hash<std::string_view>{}(info.value));
}

// ---- The view's answers (the class wrap calls these first) ----

// The attached window a tagged view belongs to, on the main thread, while its bridge lives.
struct Tagged {
  State* state = nullptr;
  WindowId window{};
  View* view = nullptr;
  WBMacViewTag* tag = nil;
};

Tagged taggedOf(id host) {
  Tagged out;
  if (!NSThread.isMainThread) return out;
  WBMacViewTag* tag = objc_getAssociatedObject(host, &kViewTagKey);
  WBMacAccessOwner* owner = tag.owner;
  State* s = owner ? [owner liveState] : nullptr;
  if (!s) return out;
  const auto it = s->views.find(tag.window);
  if (it == s->views.end() || it->second.tag != tag) return out;
  out.state = s;
  out.window = tag.window;
  out.view = &it->second;
  out.tag = tag;
  return out;
}

// A tagged view's children (and the reader marked), else nil: the class's own answer.
NSArray* taggedChildren(id host) {
  const Tagged t = taggedOf(host);
  if (!t.state) return nil;
  t.state->viewQueried();
  NSArray* children = t.tag.children;
  return children ? children : @[];
}

// The element of an attached node that is not the window's root, else nil.
id elementOfNode(const Tagged& t, AccessTree& tree, std::optional<AccessNodeId> node) {
  if (!node) return nil;
  const AccessNode* root = tree.root(t.window);
  if (root && root->id == *node) return nil;
  return elementFor(*t.state, t.window, *t.view, *node);
}

// A tagged view's hit test: the element of the innermost node at the point, else nil.
id taggedHitTest(id host, NSPoint screen) {
  const Tagged t = taggedOf(host);
  Context* ctx = t.state ? t.state->ctx : nullptr;
  AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr;
  NSView* view = t.view ? t.view->view : nil;
  if (!tree || !view) return nil;
  return elementOfNode(t, *tree, hitNode(*ctx, *tree, t.window, view, screen));
}

// A tagged view's focused element: the tree's focus when it is in the view's window, else nil.
id taggedFocus(id host) {
  const Tagged t = taggedOf(host);
  Context* ctx = t.state ? t.state->ctx : nullptr;
  AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr;
  if (!tree) return nil;
  const std::optional<AccessNodeId> focus = tree->focus();
  const AccessNode* n = focus ? tree->node(*focus) : nullptr;
  if (!n || n->window != t.window) return nil;
  return elementOfNode(t, *tree, focus);
}

// ---- The class wrap ----

using ChildrenImp = NSArray* (*)(id, SEL);
using HitTestImp = id (*)(id, SEL, NSPoint);
using FocusImp = id (*)(id, SEL);

// One wrapped method of a class.
struct MethodWrap {
  SEL sel = nullptr;
  IMP wrapper = nullptr;   // ours
  IMP original = nullptr;  // own: the class's implementation we replaced
  bool added = false;      // the class only inherited one: ours was added, it forwards to the super
  bool installed = false;  // ours is in the class's method (or in a chain someone built on it)
};

// One wrapped class. Made on its first wrap and never freed: its IMPs may stay installed for good
// (see the top of this file).
struct ClassWrap {
  __unsafe_unretained Class superclass = Nil;
  MethodWrap children, hitTest, focus;
  int views = 0;  // attached views of the class
};

std::map<const void*, ClassWrap*>& classWraps() {
  static auto* wraps = new std::map<const void*, ClassWrap*>();
  return *wraps;
}

// The implementation ours forwards to: the superclass's current one, or the replaced one.
IMP nextOf(const ClassWrap& c, const MethodWrap& m) {
  if (!m.added) return m.original;
  return c.superclass ? class_getMethodImplementation(c.superclass, m.sel) : nullptr;
}

void install(Class cls, MethodWrap& m) {
  if (m.installed) return;
  Method current = class_getInstanceMethod(cls, m.sel);
  if (!current) return;  // not an NSView: nothing to wrap (attach takes NSViews only)
  if (class_addMethod(cls, m.sel, m.wrapper, method_getTypeEncoding(current))) {
    m.added = true;
  } else {
    m.original = method_setImplementation(class_getInstanceMethod(cls, m.sel), m.wrapper);
  }
  m.installed = true;
}

void restore(Class cls, MethodWrap& m) {
  if (m.added || !m.installed) return;
  Method own = class_getInstanceMethod(cls, m.sel);
  // Restored only while ours is the method's: an implementation someone set over ours calls ours,
  // which keeps forwarding to the original.
  if (own && method_getImplementation(own) == m.wrapper) {
    method_setImplementation(own, m.original);
    m.installed = false;
  }
}

void wrapClass(Class cls) {
  ClassWrap*& slot = classWraps()[(__bridge const void*)cls];
  if (!slot) {
    ClassWrap* wrap = new ClassWrap();
    slot = wrap;
    wrap->superclass = class_getSuperclass(cls);
    wrap->children.sel = @selector(accessibilityChildren);
    wrap->children.wrapper = imp_implementationWithBlock(^NSArray*(id host) {
      if (NSArray* mine = taggedChildren(host)) return mine;
      IMP next = nextOf(*wrap, wrap->children);
      return next ? reinterpret_cast<ChildrenImp>(next)(host, wrap->children.sel) : nil;
    });
    wrap->hitTest.sel = @selector(accessibilityHitTest:);
    wrap->hitTest.wrapper = imp_implementationWithBlock(^id(id host, NSPoint point) {
      if (id mine = taggedHitTest(host, point)) return mine;
      IMP next = nextOf(*wrap, wrap->hitTest);
      return next ? reinterpret_cast<HitTestImp>(next)(host, wrap->hitTest.sel, point) : nil;
    });
    wrap->focus.sel = @selector(accessibilityFocusedUIElement);
    wrap->focus.wrapper = imp_implementationWithBlock(^id(id host) {
      if (id mine = taggedFocus(host)) return mine;
      IMP next = nextOf(*wrap, wrap->focus);
      return next ? reinterpret_cast<FocusImp>(next)(host, wrap->focus.sel) : nil;
    });
  }
  install(cls, slot->children);
  install(cls, slot->hitTest);
  install(cls, slot->focus);
  ++slot->views;
}

void unwrapClass(Class cls) {
  const auto it = classWraps().find((__bridge const void*)cls);
  if (it == classWraps().end()) return;
  ClassWrap* wrap = it->second;
  if (wrap->views > 0) --wrap->views;
  if (wrap->views > 0) return;
  restore(cls, wrap->children);
  restore(cls, wrap->hitTest);
  restore(cls, wrap->focus);
}

}  // namespace
}  // namespace wb::native::detail::mac

@implementation WBMacAccessElement {
  __weak WBMacAccessOwner* _owner;
  wb::WindowId _window;
  wb::AccessNodeId _node;
  std::string _seenName;  // the name VoiceOver last saw (wbNameChanged:)
  BOOL _named;
  std::optional<std::string> _seenEditText;  // the text to edit VoiceOver last saw (wbEditTextChanged:)
  BOOL _edited;
  wb::AccessStates _seenStates;  // the states VoiceOver last saw (wbStatesChanged:)
  BOOL _stated;
  // What the element was when it was made or VoiceOver last read its label or value (wbBind). Its
  // actions go there: the row at _node may be another one by then.
  wb::detail::AccessBinding _binding;
}

- (instancetype)initWithOwner:(WBMacAccessOwner*)owner window:(wb::WindowId)window node:(wb::AccessNodeId)node {
  self = [super init];
  if (self) {
    _owner = owner;
    _window = window;
    _node = node;
    _named = NO;
    _edited = NO;
    _stated = NO;
  }
  return self;
}

- (void)wbBind {
  if (wb::Context* ctx = wb::native::detail::mac::liveContext(_owner, _window)) _binding.bind(*ctx, _node);
}

- (BOOL)wbNameChanged:(const std::string&)name {
  const BOOL changed = _named && _seenName != name ? YES : NO;
  _seenName = name;
  _named = YES;
  return changed;
}

- (BOOL)wbEditTextChanged:(const std::optional<std::string>&)text {
  const BOOL changed = _edited && _seenEditText != text ? YES : NO;
  _seenEditText = text;
  _edited = YES;
  return changed;
}

- (void)wbStatesChanged:(const wb::AccessStates&)states toggle:(BOOL*)toggle expanded:(BOOL*)expanded {
  if (toggle)
    *toggle = _stated && (_seenStates.checked != states.checked || _seenStates.mixed != states.mixed) ? YES : NO;
  if (expanded) *expanded = _stated && _seenStates.expanded != states.expanded ? YES : NO;
  _seenStates = states;
  _stated = YES;
}

- (wb::native::detail::mac::Live)wbLive {
  return wb::native::detail::mac::resolve(_owner, _window, _node);
}

// The element of another node of this element's window (its parent, a child, a descendant).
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
  [self wbBind];
  const wb::native::detail::mac::Live l = [self wbLive];
  return l.node && !l.node->info.name.empty() ? nsString(l.node->info.name) : nil;
}

- (NSString*)accessibilityHelp {
  const wb::native::detail::mac::Live l = [self wbLive];
  const std::string text = l.node ? wb::native::detail::descriptionText(l.node->info, l.ctx->strings()) : std::string();
  return text.empty() ? nil : nsString(text);
}

// AXInvalid, "true" or "false" (as WebKit reports it): the NSAccessibility protocol has no
// property for it, so it goes through the older attribute methods, which AppKit still asks.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
- (NSArray*)accessibilityAttributeNames {
  NSArray* names = [super accessibilityAttributeNames];
  if (!names) return @[ @"AXInvalid" ];
  return [names containsObject:@"AXInvalid"] ? names : [names arrayByAddingObject:@"AXInvalid"];
}

- (id)accessibilityAttributeValue:(NSAccessibilityAttributeName)attribute {
  if ([attribute isEqualToString:@"AXInvalid"]) {
    const wb::native::detail::mac::Live l = [self wbLive];
    if (!l.node) return nil;
    return l.node->info.states.invalid ? @"true" : @"false";
  }
  return [super accessibilityAttributeValue:attribute];
}
#pragma clang diagnostic pop

- (id)accessibilityValue {
  [self wbBind];
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const wb::AccessInfo& info = l.node->info;
  // A heading's: its level, nil without one.
  if (info.role == wb::AccessRole::Heading) {
    const int level = wb::native::detail::headingLevel(info);
    return level > 0 ? @(level) : nil;
  }
  // A checkbox's AXValue: 0 off, 1 on, 2 mixed.
  if (info.states.checkable) return @(info.states.mixed ? 2 : info.states.checked ? 1 : 0);
  // A range node's: its number (the text is the value description).
  if (info.range) return @(wb::native::detail::floatSafeRange(*info.range).now);
  std::string text = wb::native::detail::iosValueText(info, l.ctx->strings());
  if (text.empty()) text = wb::native::detail::editableValue(info);
  // An empty text to edit is a value, under a name that is not empty ("(unnamed)").
  return text.empty() && !info.editText ? nil : nsString(text);
}

- (NSString*)accessibilityValueDescription {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node || !l.node->info.range || l.node->info.value.empty()) return nil;
  return nsString(l.node->info.value);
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
  // A plain NSView is ignored: its unignored ancestor (the window) is the parent AX sees.
  if (parent == wb::AccessNodeId{} || (root && parent == root->id)) return NSAccessibilityUnignoredAncestor(l.host);
  return [self wbElementFor:l node:parent];
}

// The label that names this element (setLabeledBy), nil when it has no element here: hidden, in
// another window, or the root. Nil for a heading too: a client reads a title element's value, and a
// heading's is its level (accessibilityLabel still has the text).
- (id)accessibilityTitleUIElement {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node || !l.node->info.labeledBy) return nil;
  const wb::AccessNodeId label = *l.node->info.labeledBy;
  const wb::AccessNode* root = l.tree->root(_window);
  if (!root || label == root->id || !wb::native::detail::mac::within(*l.tree, label, root->id)) return nil;
  const wb::AccessNode* named = l.tree->node(label);
  if (!named || named->info.role == wb::AccessRole::Heading) return nil;
  return [self wbElementFor:l node:label];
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

// The deepest descendant at the screen point, else this element.
- (id)accessibilityHitTest:(NSPoint)point {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const std::optional<wb::AccessNodeId> hit =
      wb::native::detail::mac::hitNode(*l.ctx, *l.tree, _window, l.host, point);
  if (hit && *hit != _node && wb::native::detail::mac::within(*l.tree, *hit, _node))
    return [self wbElementFor:l node:*hit];
  return self;
}

// The focused descendant, else this element.
- (id)accessibilityFocusedUIElement {
  const wb::native::detail::mac::Live l = [self wbLive];
  if (!l.node) return nil;
  const std::optional<wb::AccessNodeId> focus = l.tree->focus();
  if (focus && *focus != _node && wb::native::detail::mac::within(*l.tree, *focus, _node))
    return [self wbElementFor:l node:*focus];
  return self;
}

// ---- Text attributes (text nodes; see the text helpers): other elements answer 0, empty ranges
// and nil, and isAccessibilitySelectorAllowed: hides these from them ----

- (NSInteger)accessibilityNumberOfCharacters {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  return n ? wb::native::detail::mac::utf16Length(n->info.value) : 0;
}

- (NSRange)accessibilitySelectedTextRange {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return NSMakeRange(0, 0);
  return wb::native::detail::mac::rangeOf(n->info.value, wb::native::detail::mac::selectionOf(n->info));
}

- (NSString*)accessibilitySelectedText {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return nil;
  return wb::native::detail::mac::stringOf(n->info.value, wb::native::detail::mac::selectionOf(n->info));
}

- (NSInteger)accessibilityInsertionPointLineNumber {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return 0;
  return wb::native::detail::mac::lineOfByte(n->info.value, wb::native::detail::mac::caretOf(n->info));
}

// All of it: the node's rect is all there is (no per-character layout reaches the tree).
- (NSRange)accessibilityVisibleCharacterRange {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return NSMakeRange(0, 0);
  return NSMakeRange(0, static_cast<NSUInteger>(wb::native::detail::mac::utf16Length(n->info.value)));
}

// The UTF-8 bytes of the range (clamped to the value), as an NSString.
- (NSString*)accessibilityStringForRange:(NSRange)range {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return nil;
  const std::string_view v = n->info.value;
  return wb::native::detail::mac::stringOf(v, wb::native::detail::mac::bytesOf(v, range));
}

// The line holding a UTF-16 index (clamped to the value).
- (NSInteger)accessibilityLineForIndex:(NSInteger)index {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return 0;
  const std::string_view v = n->info.value;
  const NSInteger length = wb::native::detail::mac::utf16Length(v);
  const NSInteger at = std::clamp<NSInteger>(index, 0, length);
  return wb::native::detail::mac::lineOfByte(v, wb::native::detail::utf8Offset(v, static_cast<int>(at)));
}

// A line's UTF-16 range, its '\n' included. Past the last line: an empty range at the end;
// a negative line: an empty range at the start.
- (NSRange)accessibilityRangeForLine:(NSInteger)line {
  const wb::AccessNode* n = wb::native::detail::mac::textOf([self wbLive]);
  if (!n) return NSMakeRange(0, 0);
  const std::string_view v = n->info.value;
  if (const std::optional<wb::native::detail::ByteRange> bytes = wb::native::detail::mac::lineBytes(v, line))
    return wb::native::detail::mac::rangeOf(v, *bytes);
  if (line < 0) return NSMakeRange(0, 0);
  return NSMakeRange(static_cast<NSUInteger>(wb::native::detail::mac::utf16Length(v)), 0);
}

// The element's frame, whatever the range: no per-character rects reach the tree (the UIA
// bridge's RangeFromPoint and bounding rects make the same choice).
- (NSRect)accessibilityFrameForRange:(NSRange)range {
  (void)range;
  if (!wb::native::detail::mac::textOf([self wbLive])) return NSZeroRect;
  return [self accessibilityFrame];
}

// SetSelection in bytes: the range's start is the anchor, its end the caret.
- (void)setAccessibilitySelectedTextRange:(NSRange)range {
  const wb::native::detail::mac::Live l = [self wbLive];
  const wb::AccessNode* n = wb::native::detail::mac::textOf(l);
  if (!n) return;
  const wb::native::detail::ByteRange bytes = wb::native::detail::mac::bytesOf(n->info.value, range);
  wb::AccessArgs args;
  args.selectionStart = bytes.start;
  args.selectionEnd = bytes.end;
  [self wbRequest:wb::AccessAction::SetSelection args:std::move(args)];
}

// ---- Actions ----

- (BOOL)wbRequest:(wb::AccessAction)action args:(wb::AccessArgs)args {
  wb::Context* ctx = wb::native::detail::mac::liveContext(_owner, _window);
  return ctx && _binding.request(*ctx, action, std::move(args)) ? YES : NO;
}

- (BOOL)wbRequest:(wb::AccessAction)action {
  return [self wbRequest:action args:wb::AccessArgs{}];
}

- (BOOL)accessibilityPerformPress {
  wb::Context* ctx = wb::native::detail::mac::liveContext(_owner, _window);
  if (!ctx) return NO;
  return wb::native::detail::pressElement(*ctx, _binding) == wb::native::detail::ElementPress::Posted ? YES : NO;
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

// Refresh and Edit have no AppKit action: custom actions named "Refresh" and "Edit" in the app's
// language (VoiceOver's actions menu).
- (NSArray<NSAccessibilityCustomAction*>*)accessibilityCustomActions {
  wb::Context* ctx = wb::native::detail::mac::liveContext(_owner, _window);
  const std::optional<wb::AccessActions> actions = ctx ? _binding.actions(*ctx) : std::nullopt;
  if (!actions) return nil;
  struct Custom {
    wb::AccessAction action;
    wb::StringId name;
  };
  const Custom all[] = {{wb::AccessAction::Refresh, wb::StringId::AccessActionRefresh},
                        {wb::AccessAction::Edit, wb::StringId::AccessActionEdit}};
  NSMutableArray<NSAccessibilityCustomAction*>* out = [NSMutableArray array];
  __weak WBMacAccessElement* weakSelf = self;
  for (const Custom& c : all) {
    if (!actions->has(c.action)) continue;
    const wb::AccessAction action = c.action;
    [out addObject:[[NSAccessibilityCustomAction alloc] initWithName:nsString(ctx->strings().get(c.name))
                                                             handler:^BOOL {
                                                               WBMacAccessElement* element = weakSelf;
                                                               return element ? [element wbRequest:action] : NO;
                                                             }]];
  }
  return out.count > 0 ? out : nil;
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
  [self wbRequest:wb::AccessAction::SetText args:std::move(args)];
}

- (BOOL)isAccessibilitySelectorAllowed:(SEL)selector {
  if (wb::native::detail::mac::isTextGetter(selector))
    return wb::native::detail::mac::textOf([self wbLive]) ? YES : NO;
  std::optional<wb::AccessAction> action, other;
  bool press = false;
  if (selector == @selector(accessibilityPerformPress)) press = true;
  else if (selector == @selector(setAccessibilitySelectedTextRange:)) action = wb::AccessAction::SetSelection;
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
  // The actions of what the element stands for, which its setters and performers reach.
  wb::Context* ctx = wb::native::detail::mac::liveContext(_owner, _window);
  const std::optional<wb::AccessActions> actions = ctx ? _binding.actions(*ctx) : std::nullopt;
  if (!actions) return NO;
  if (press) return wb::native::detail::iosActivateAction(*actions) ? YES : NO;
  if (*action == wb::AccessAction::SetSelection && !wb::native::detail::mac::textOf([self wbLive])) return NO;
  return actions->has(*action) || (other && actions->has(*other)) ? YES : NO;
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
    // Recorded; posted only when on (no initial "off": see the top of this file).
    state_->flag = voiceOverEnabled();
    if (state_->flag) state_->post(true);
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
        case Kind::ValueChanged: {
          mac::View* v = nullptr;
          if (WBMacAccessElement* element = elementOf(tree, e, false, &v)) {
            NSAccessibilityPostNotification(element, NSAccessibilityValueChangedNotification);
            if (const AccessNode* n = tree.node(e.node)) {
              [element wbEditTextChanged:n->info.editText];
              textEvents(*n, *v, element, true);
            }
          }
          break;
        }
        case Kind::NodeChanged: {
          // Only a new name is a title change: a rect-only change posts nothing. A checkable's
          // checked or mixed state is its value; an expandable's expanded state is a row
          // expanding or collapsing.
          mac::View* v = nullptr;
          if (WBMacAccessElement* element = elementOf(tree, e, false, &v))
            if (const AccessNode* n = tree.node(e.node)) {
              const BOOL renamed = [element wbNameChanged:n->info.name];
              const BOOL edited = [element wbEditTextChanged:n->info.editText];
              if (renamed) NSAccessibilityPostNotification(element, NSAccessibilityTitleChangedNotification);
              // The value is the text to edit, or, without one, an editable row's or cell's name.
              if (edited || (renamed && !n->info.editText && n->info.value.empty() && !editableValue(n->info).empty()))
                NSAccessibilityPostNotification(element, NSAccessibilityValueChangedNotification);
              BOOL toggled = NO, unfolded = NO;
              [element wbStatesChanged:n->info.states toggle:&toggled expanded:&unfolded];
              if (toggled && n->info.states.checkable)
                NSAccessibilityPostNotification(element, NSAccessibilityValueChangedNotification);
              if (unfolded && n->info.states.expandable)
                NSAccessibilityPostNotification(element, n->info.states.expanded
                                                             ? NSAccessibilityRowExpandedNotification
                                                             : NSAccessibilityRowCollapsedNotification);
              textEvents(*n, *v, element, false);
            }
          break;
        }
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
    WBMacViewTag* tag = [WBMacViewTag new];
    tag.owner = owner_;
    tag.window = w;
    v.tag = tag;
    objc_setAssociatedObject(host, &kViewTagKey, tag, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    mac::wrapClass(v.wrapped);
    // Attached while a tree is up: its elements now (the next TreeChanged may be far off).
    // Otherwise none: the first query answers with the root only.
    Context* ctx = state_->ctx;
    if (AccessTree* tree = ctx ? ctx->accessibilityTree() : nullptr) {
      rebuild(*tree, w, v);
    } else {
      v.top = @[];
      setChildren(v, v.top);
    }
  }

  void detach(WindowId w) override {
    const auto it = state_->views.find(w);
    if (it == state_->views.end()) return;
    NSView* host = it->second.view;
    WBMacViewTag* tag = it->second.tag;
    Class cls = it->second.wrapped;
    // Erased first: from here on the window's elements and the view's tag resolve nothing.
    state_->views.erase(it);
    tag.children = nil;
    if (host) {
      state_->settingChildren = true;
      host.accessibilityChildren = nil;
      state_->settingChildren = false;
      if (objc_getAssociatedObject(host, &kViewTagKey) == tag)
        objc_setAssociatedObject(host, &kViewTagKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (cls) mac::unwrapClass(cls);
  }

  void refresh() override { state_->readerFlag(voiceOverEnabled()); }

private:
  // The view's children: the tag's array (what the wrap answers), and NSView's own property as a
  // fallback, set without counting as a query.
  void setChildren(mac::View& v, NSArray* children) {
    v.tag.children = children;
    NSView* host = v.view;
    if (!host) return;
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
      v.textSeen.clear();
      v.top = nil;
      v.tag.children = nil;
      return;
    }
    std::map<AccessNodeId, WBMacAccessElement*> next;
    NSMutableArray* top = [NSMutableArray array];
    // Adds the node's element to next (reused, else new); nil when it was there already.
    auto keep = [&](AccessNodeId nodeId) -> WBMacAccessElement* {
      if (next.contains(nodeId)) return nil;
      WBMacAccessElement* e = nil;
      if (auto found = v.elements.find(nodeId); found != v.elements.end()) e = found->second;
      else e = mac::newElement(owner_, w, nodeId, &tree);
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
    std::erase_if(v.textSeen, [&v](const auto& entry) { return !v.elements.contains(entry.first); });
    v.top = top;
    setChildren(v, top);
  }

  // The element of a node event's node in the attached window that holds it (the node's window,
  // else the event's), created when `create`, else only one VoiceOver may know (cached). Null for
  // no node, a window's root, or no attached window. `where`, when given, receives the window's
  // View with a non-null element.
  WBMacAccessElement* elementOf(AccessTree& tree, const AccessEvent& e, bool create, mac::View** where = nullptr) {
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
    if (where) *where = &v;
    if (create) return mac::elementFor(*state_, w, v, e.node);
    const auto found = v.elements.find(e.node);
    return found != v.elements.end() ? found->second : nil;
  }

  // A text node's events beyond the ValueChanged of a ValueChanged event, against what VoiceOver
  // last saw of it (View::textSeen, then updated):
  // - a NodeChanged (the whole node read again) whose value differs: ValueChanged (typing changes
  //   the value and the caret together, which is a NodeChanged);
  // - a selection that moved: SelectedTextChanged. The first one seen counts as moved when it
  //   has a selection and came with a NodeChanged.
  static void textEvents(const AccessNode& n, mac::View& v, WBMacAccessElement* element, bool valueEvent) {
    if (!mac::isTextNode(n)) return;
    const mac::TextSeen now{n.info.selectionStart, n.info.selectionEnd, mac::valueKeyOf(n.info)};
    const auto [it, fresh] = v.textSeen.try_emplace(n.id, now);
    const mac::TextSeen before = it->second;
    it->second = now;
    if (!valueEvent && !fresh && before.valueKey != now.valueKey)
      NSAccessibilityPostNotification(element, NSAccessibilityValueChangedNotification);
    const bool moved = fresh ? !valueEvent && now.selectionStart >= 0
                             : before.selectionStart != now.selectionStart || before.selectionEnd != now.selectionEnd;
    if (moved) NSAccessibilityPostNotification(element, NSAccessibilitySelectedTextChangedNotification);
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

// Reads accessibilityChildren as a client does: for an attached view, through the wrap (the
// tag's array, and the reader marked).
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
