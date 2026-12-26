// The shared core of widgetbox::native: the pending values, poll and the wake, plus the pure
// conversions every platform file uses. No OS call here.
#include <widgetbox/native.hpp>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>

#include "access_map.hpp"
#include "native_detail.hpp"

namespace wb::native {

float textScaleFromWindowsPercent(unsigned long percent) {
  if (percent < 100 || percent > 225) return 1.0f;
  return static_cast<float>(percent) / 100.0f;
}

float textScaleFromContentSizeCategory(std::string_view category) {
  // Body text size of each Dynamic Type category, in points; L (17) is the default.
  static constexpr struct {
    std::string_view name;
    float points;
  } kCategories[] = {
      {"UICTContentSizeCategoryXS", 14.0f},
      {"UICTContentSizeCategoryS", 15.0f},
      {"UICTContentSizeCategoryM", 16.0f},
      {"UICTContentSizeCategoryL", 17.0f},
      {"UICTContentSizeCategoryXL", 19.0f},
      {"UICTContentSizeCategoryXXL", 21.0f},
      {"UICTContentSizeCategoryXXXL", 23.0f},
      {"UICTContentSizeCategoryAccessibilityM", 28.0f},
      {"UICTContentSizeCategoryAccessibilityL", 33.0f},
      {"UICTContentSizeCategoryAccessibilityXL", 40.0f},
      {"UICTContentSizeCategoryAccessibilityXXL", 47.0f},
      {"UICTContentSizeCategoryAccessibilityXXXL", 53.0f},
  };
  for (const auto& c : kCategories)
    if (c.name == category) return c.points / 17.0f;
  return 1.0f;
}

std::optional<Rect> keyboardRectFromBottomInset(float windowW, float windowH, float insetBottom) {
  if (!std::isfinite(windowW) || !std::isfinite(windowH) || !std::isfinite(insetBottom)) return std::nullopt;
  if (insetBottom <= 0.0f) return std::nullopt;
  const float h = insetBottom < windowH ? insetBottom : windowH;
  return Rect{0.0f, windowH - h, windowW, h};
}

std::optional<Rect> keyboardRectFromScreen(float windowW, float windowTopOnScreen, float screenBottom,
                                           float imeHeight) {
  if (!std::isfinite(windowW) || !std::isfinite(windowTopOnScreen) || !std::isfinite(screenBottom) ||
      !std::isfinite(imeHeight))
    return std::nullopt;
  if (imeHeight <= 0.0f) return std::nullopt;
  return Rect{0.0f, screenBottom - imeHeight - windowTopOnScreen, windowW, imeHeight};
}

std::optional<Rect> keyboardRectInBounds(Rect keyboard, Rect bounds) {
  for (float v : {keyboard.x, keyboard.y, keyboard.w, keyboard.h, bounds.x, bounds.y, bounds.w, bounds.h})
    if (!std::isfinite(v)) return std::nullopt;
  // A keyboard that does not reach the view's bottom edge (an iPad floating, undocked or split
  // keyboard) covers nothing the content should move for.
  if (keyboard.y + keyboard.h < bounds.y + bounds.h - 1.0f) return std::nullopt;
  const Rect covered = keyboard.intersect(bounds);
  if (covered.w <= 0.0f || covered.h <= 0.0f) return std::nullopt;
  return Rect{covered.x - bounds.x, covered.y - bounds.y, covered.w, covered.h};
}

#if !defined(__APPLE__)
// settings_apple.mm has the Apple version.
void* viewOfWindow(HandleKind kind, void* window) {
  if (kind == HandleKind::Cocoa || kind == HandleKind::UIKit) return nullptr;
  return window;
}
#endif

#if !defined(WB_NATIVE_IOS_PICKER)
// picker_ios.mm has the iOS version.
bool showDocumentPicker(void*, const PickerRequest&, std::function<void(bool, std::vector<std::string>)>) {
  return false;
}
#endif

namespace detail {

#if !defined(WB_NATIVE_IOS_PICKER)
void cancelDocumentPickerForTesting() {}
#endif

#if !defined(WB_NATIVE_IOS_ACCESS_ELEMENTS) && !defined(WB_NATIVE_MAC_ACCESS)
// access_ios.mm and access_mac.mm have the real ones.
AccessElementsProbe accessElementsForTesting(void*, std::string_view) { return {}; }
#endif

std::shared_ptr<const std::function<void()>> Shared::dueWake() {
  if (woken_ || !wake_) return nullptr;
  woken_ = true;
  return wake_;
}

void Shared::callWake(const std::shared_ptr<const std::function<void()>>& wake) {
  if (wake) (*wake)();
}

void Shared::postTextScale(float factor) {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    if (lastTextScale_ == factor) return;
    lastTextScale_ = factor;
    pendingTextScale_ = factor;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postReducedMotion(bool on) {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    if (lastReducedMotion_ == on) return;
    lastReducedMotion_ = on;
    pendingReducedMotion_ = on;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postDisplayDensity(float density) {
  if (!std::isfinite(density) || !(density > 0.0f)) return;
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    if (lastDisplayDensity_ == density) return;
    lastDisplayDensity_ = density;
    pendingDisplayDensity_ = density;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postKeyboardRect(WindowId window, std::optional<Rect> rect) {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    const auto it = windows_.find(window);
    if (it == windows_.end()) return;
    KeyboardSlot& slot = it->second;
    if (slot.posted && slot.last == rect) return;
    slot.last = rect;
    slot.posted = true;
    slot.pending = true;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postActivityChanged() {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    pendingActivity_ = true;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postScreenReader(bool active) {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    readerReported_ = active;
    const bool effective = readerReported_ || readerForced_;
    if (readerSent_ == effective) return;
    readerSent_ = effective;
    pendingReader_ = effective;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::forceScreenReader(bool on) {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    readerForced_ = on;
    const bool effective = readerReported_ || readerForced_;
    if (readerSent_ == effective) return;
    readerSent_ = effective;
    pendingReader_ = effective;
    wake = dueWake();
  }
  callWake(wake);
}

void Shared::postAccessAction(AccessNodeId node, AccessAction action, AccessArgs args, std::uint64_t partsChange) {
  callWake(queueAccessAction(node, action, std::move(args), partsChange, true));
}

std::shared_ptr<const std::function<void()>> Shared::queueAccessAction(AccessNodeId node, AccessAction action,
                                                                       AccessArgs args,
                                                                       std::uint64_t partsChange,
                                                                       bool byShownText) {
  std::lock_guard lock(mutex_);
  pendingActions_.push_back({node.widget, node.part, static_cast<std::uint8_t>(action), std::move(args.text),
                             args.selectionStart, args.selectionEnd, partsChange, byShownText});
  return dueWake();
}

void Shared::setAndroidAccess(std::shared_ptr<AndroidAccessOut> out) {
  std::lock_guard lock(mutex_);
  androidAccess_ = std::move(out);
}

std::shared_ptr<AndroidAccessOut> Shared::androidAccess() {
  std::lock_guard lock(mutex_);
  return androidAccess_;
}

Shared::Taken Shared::take() {
  Taken t;
  std::lock_guard lock(mutex_);
  woken_ = false;
  t.textScale = std::exchange(pendingTextScale_, std::nullopt);
  t.reducedMotion = std::exchange(pendingReducedMotion_, std::nullopt);
  t.displayDensity = std::exchange(pendingDisplayDensity_, std::nullopt);
  t.activityChanged = std::exchange(pendingActivity_, false);
  t.screenReader = std::exchange(pendingReader_, std::nullopt);
  t.accessActions = std::exchange(pendingActions_, {});
  for (auto& [id, slot] : windows_)
    if (std::exchange(slot.pending, false)) t.keyboard.emplace_back(id, slot.last);
  return t;
}

void Shared::setWake(std::function<void()> wake) {
  std::shared_ptr<const std::function<void()>> due;
  {
    std::lock_guard lock(mutex_);
    wake_ = wake ? std::make_shared<const std::function<void()>>(std::move(wake)) : nullptr;
    woken_ = false;
    bool pending = pendingTextScale_ || pendingReducedMotion_ || pendingDisplayDensity_ || pendingActivity_ || pendingReader_ ||
                   !pendingActions_.empty();
    for (const auto& entry : windows_) pending = pending || entry.second.pending;
    if (pending) due = dueWake();
  }
  callWake(due);
}

void Shared::attachWindow(WindowId window) {
  std::lock_guard lock(mutex_);
  windows_.try_emplace(window);
}

void Shared::detachWindow(WindowId window) {
  std::lock_guard lock(mutex_);
  windows_.erase(window);
}

bool Shared::hasWindows() {
  std::lock_guard lock(mutex_);
  return !windows_.empty();
}

void Shared::wakeHost() {
  std::shared_ptr<const std::function<void()>> wake;
  {
    std::lock_guard lock(mutex_);
    wake = dueWake();
  }
  callWake(wake);
}

}  // namespace detail

struct Platform::Impl {
  Impl(Context& ctx, detail::Shared& shared) : haptics(ctx, shared) {}
  // One per platform area (makeSettingsSource; the keyboard and haptics sources join them).
  std::vector<std::unique_ptr<detail::Source>> sources;
  detail::HapticsFront haptics;
  std::function<void(HapticFeedback)> hapticSink;  // tests (PlatformAccess::setHapticSink)
  std::optional<float> displayDensity;  // the last one poll() took
};

Platform::Platform(Context& ctx)
    : ctx_(ctx), shared_(std::make_shared<detail::Shared>()), impl_(std::make_unique<Impl>(ctx, *shared_)) {
  impl_->sources.push_back(detail::makeSettingsSource(shared_));
#if defined(WB_NATIVE_IOS_KEYBOARD)
  impl_->sources.push_back(detail::makeKeyboardSource(shared_));
#endif
#if defined(WB_NATIVE_IOS_ORIENTATION)
  impl_->sources.push_back(detail::makeOrientationSource());
#endif
#if defined(__APPLE__)
  impl_->sources.push_back(detail::makeHapticsSource());
#endif
  // Android, iOS, Windows, macOS and Linux only (null elsewhere).
  if (auto access = detail::makeAccessSource(ctx, shared_)) impl_->sources.push_back(std::move(access));
}

Platform::~Platform() {
  // Android's JNI natives find no snapshot from here on (they hold shared_, not the Platform).
  shared_->setAndroidAccess(nullptr);
  // The sources remove their OS registrations; a callback in flight still holds shared_.
  impl_->sources.clear();
}

void Platform::attach(Window& w, const NativeWindow& nw) { attach(w.id(), nw); }
void Platform::detach(Window& w) { detach(w.id()); }

void Platform::attach(WindowId id, const NativeWindow& nw) {
  shared_->attachWindow(id);
  for (auto& s : impl_->sources) s->attach(id, nw);
}

void Platform::detach(WindowId id) {
  for (auto& s : impl_->sources) s->detach(id);
  shared_->detachWindow(id);
}

void Platform::refresh() {
  for (auto& s : impl_->sources) s->refresh();
}

bool Platform::poll() {
  for (auto& s : impl_->sources) s->sync(ctx_);
  detail::Shared::Taken t = shared_->take();
  const bool any = !t.empty();
  if (t.textScale) ctx_.setSystemTextScale(*t.textScale);
  if (t.reducedMotion) ctx_.setSystemReducedMotion(*t.reducedMotion);
  if (t.displayDensity) impl_->displayDensity = t.displayDensity;
  if (t.screenReader) ctx_.setScreenReaderActive(*t.screenReader);
  // A node gone since the reader asked (or no tree any more) is not acted on, nor is a row or cell
  // of a view whose rows or columns changed since the reader's snapshot.
  for (auto& a : t.accessActions) {
    const AccessNodeId id{a.widget, a.part};
    const auto action = static_cast<AccessAction>(a.action);
    if (a.byShownText && action == AccessAction::SetText) {
      // The row may show more than is edited by now.
      AccessTree* const tree = ctx_.accessibilityTree();
      const AccessNode* const n = tree ? tree->node(id) : nullptr;
      if (!n || !detail::shownTextActions(n->info).has(action)) continue;
    }
    ctx_.requestAccessibilityAction(id, action, AccessArgs{std::move(a.text), a.selectionStart, a.selectionEnd},
                                    a.partsChange);
  }
  for (const auto& [id, rect] : t.keyboard)
    for (Window* w : ctx_.windows())
      if (w->id() == id) w->setKeyboardRect(rect);
  const bool sent = impl_->haptics.flush([this](HapticFeedback f) {
    if (impl_->hapticSink) impl_->hapticSink(f);
    else
      for (auto& s : impl_->sources) s->haptic(f);
  });
  return any || sent;
}

bool Platform::setOrientation(ScreenOrientation o) {
  bool passed = false;
  for (auto& s : impl_->sources) passed = s->setOrientation(o) || passed;
  return passed;
}

int androidOrientation(ScreenOrientation o) {
  switch (o) {
    case ScreenOrientation::Portrait: return 7;
    case ScreenOrientation::Landscape: return 6;
    case ScreenOrientation::Any: break;
  }
  return -1;
}

HapticsBackend& Platform::haptics() { return impl_->haptics; }

std::optional<float> Platform::displayDensity() const { return impl_->displayDensity; }

AccessibilityBridge* Platform::accessibility() {
  for (auto& s : impl_->sources)
    if (AccessibilityBridge* b = s->accessibility()) return b;
  return nullptr;
}

void detail::PlatformAccess::addSource(Platform& p, std::unique_ptr<Source> source) {
  auto& sources = p.impl_->sources;
  if (source && source->accessibility())
    std::erase_if(sources, [](const std::unique_ptr<detail::Source>& s) { return s->accessibility() != nullptr; });
  sources.push_back(std::move(source));
}

void detail::forceScreenReaderForTesting(Platform& p, bool on) { PlatformAccess::shared(p).forceScreenReader(on); }

void detail::PlatformAccess::setHapticSink(Platform& p, std::function<void(HapticFeedback)> sink) {
  p.impl_->hapticSink = std::move(sink);
}

void Platform::setWake(std::function<void()> wake) { shared_->setWake(std::move(wake)); }

}  // namespace wb::native
