#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/transients.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
namespace detail {
// How many matrix inversions hit-testing and mapping have run (widget_visual.cpp). Declared here
// so that test_support.hpp needs no src/core header.
std::uint64_t transformInversions();
// How many host property entries w's visual block holds, removed ones included (widget_visual.cpp).
std::size_t hostPropertyEntries(const Widget& w);
// How many instance slots the animator has inspected while finding a widget's instances
// (teardown, theme restarts, stopAll), process-wide (animator.cpp).
std::uint64_t animatorSlotVisits();
// How many measure() calls Widget::measureCached misses have made, process-wide (widget.cpp).
std::uint64_t measureCalls();
}  // namespace detail
struct TestAccess {
    static void setState(Widget& w, WidgetStates s) { w.setState(s); }
    static void clearRedraw(Context& c) { c.needsRedraw_ = false; }
    // How many times a repaint was asked for (Context::requestRedraw).
    static std::uint64_t redrawRequests(const Context& c) { return c.redrawGeneration_; }
    static std::size_t ownedWindows(const Context& c) { return c.windows_.size(); }
    static std::size_t textureCount(const Context& c) { return c.textures_.size(); }
    // The registry's pixels for `id` (throws std::out_of_range for an unregistered id).
    static const std::vector<std::byte>& texturePixels(const Context& c, TextureId id) {
        return c.textures_.at(id).pixels;
    }
    // A Signal's slot vector, dead entries included, and how many compactions it has run.
    template <class... A>
    static std::size_t rawSlotCount(const Signal<A...>& s) { return s.block_->slots.size(); }
    template <class... A>
    static std::size_t compactions(const Signal<A...>& s) { return s.block_->compactions; }
    static void paintTree(Widget& w, Painter& p, Rect clip) { Widget::paintTree(w, p, clip); }
    static bool skipsTab(const Widget& w) { return w.skipsTab(); }
    // Makes a widget built outside a Context a child of `parent`.
    static void adopt(Widget& parent, std::unique_ptr<Widget> child) {
        parent.attach(std::move(child), Widget::npos);
    }
    // Moves a child to a parent of any Context, which moveTo refuses.
    static void transfer(Widget& child, Widget& parent) {
        Widget& old = *child.parent_;
        auto& list = old.children_;
        const auto it = std::ranges::find_if(list, [&](const auto& u) { return u.get() == &child; });
        std::unique_ptr<Widget> self = std::move(*it);
        list.erase(it);
        old.invalidateLayout();
        adopt(parent, std::move(self));
    }
    // How many queued, not yet routed, pointer events for `window` have action `a`.
    static int queuedPointers(const Context& c, WindowId window, PointerAction a) {
        int n = 0;
        for (const auto& q : c.eventQueue_) {
            if (q.window != window) continue;
            const auto* e = std::get_if<Event>(&q.event);
            const auto* p = e ? std::get_if<PointerEvent>(e) : nullptr;
            if (p && p->action == a) ++n;
        }
        return n;
    }
    static std::size_t renumbered(const TreeStore& t) { return t.renumbered_; }
    // The rows TreeView's drop lookups have read (dropPlaceAt, refusesDrop).
    static std::size_t dropRowReads(const TreeView& t) { return t.dropRowReads_; }
    // How many times TextEdit::describeAccessibility copied the document (an unchanged one is not).
    static std::size_t accessValueCopies(const TextEdit& t) { return t.accessValueCopies(); }
    // TextEdit's private state (text_edit_detail.hpp for its type).
    static const auto& textEdit(const TextEdit& t) { return *t.impl_; }
    // Whether the widget's visual block (transform, opacity) has been allocated.
    static bool hasVisual(const Widget& w) { return w.visual_ != nullptr; }
    // Whether the widget's focus neighbours, group and memory block has been allocated.
    static bool hasFocusNav(const Widget& w) { return w.focusNav_ != nullptr; }
    // Whether the widget's accessibility overrides block has been allocated.
    static bool hasAccessOverrides(const Widget& w) { return w.accessOverrides_ != nullptr; }
    // Whether the window has created its gesture arena (the first Down reaching a recogniser).
    static bool hasGestureArena(const Window& w) { return w.gestureArena_ != nullptr; }
    // The window's gesture arena, or null (gesture_arena.hpp for its type).
    static const detail::GestureArena* gestureArena(const Window& w) { return w.gestureArena_.get(); }
    // Context::removalPending (private).
    static bool removalPending(const Context& c, const Widget& w) { return c.removalPending(w); }
    static Rect childClipRect(const Widget& w) { return w.childClipRect(); }
    // Window::hitTest (private), and the window's count of hit slop owners.
    static Widget* hitTest(const Window& w, Vec2 p, PointerType type, const Widget* skip = nullptr) {
        return w.hitTest(p, type, skip);
    }
    // How many of w's direct children have a hit slop (its hit test's slop pass gate).
    // Defined in test_widget_hit_slop.cpp (it needs the internal WidgetVisual).
    static std::size_t slopChildren(const Widget& w);
    static void setInputExcluded(Widget& w, bool on) { w.setInputExcluded(on); }
    // Widget::styleParts (protected).
    static std::span<const std::string_view> styleParts(const Widget& w) { return w.styleParts(); }
    // Widget::performAccessibilityAction (protected), without going through a tree.
    static bool accessAction(Widget& w, AccessAction a, const AccessArgs& args = {}) {
        return w.performAccessibilityAction(a, args);
    }
    // Where TransientLayer draws its i-th live entry (oldest first), as paintContent does.
    static auto transientAt(const TransientLayer& l, std::size_t i) { return l.placement(i); }
};
namespace test {
inline std::uint64_t transformInversions() { return ::wb::detail::transformInversions(); }
inline std::size_t hostPropertyCount(const Widget& w) { return ::wb::detail::hostPropertyEntries(w); }
inline std::uint64_t animatorSlotVisits() { return ::wb::detail::animatorSlotVisits(); }
inline std::uint64_t measureCalls() { return ::wb::detail::measureCalls(); }
// Reaches Widget's private state setter via `friend struct TestAccess`.
inline void setState(Widget& w, WidgetStates s) { TestAccess::setState(w, s); }
inline auto transientAt(const TransientLayer& l, std::size_t i) {
    return TestAccess::transientAt(l, i);
}
inline void clearRedraw(Context& c) { TestAccess::clearRedraw(c); }
inline int queuedPointers(const Context& c, WindowId window, PointerAction a) {
    return TestAccess::queuedPointers(c, window, a);
}
inline std::size_t ownedWindows(const Context& c) { return TestAccess::ownedWindows(c); }
inline std::size_t registeredTextures(const Context& c) { return TestAccess::textureCount(c); }
// Widget::skipsTab (protected).
inline bool skipsTab(const Widget& w) { return TestAccess::skipsTab(w); }
inline void adopt(Widget& parent, std::unique_ptr<Widget> child) { TestAccess::adopt(parent, std::move(child)); }
inline void transfer(Widget& child, Widget& parent) { TestAccess::transfer(child, parent); }

// Counts measure and arrange calls and measures a settable size.
struct CountingLeaf : Widget {
    Size size{20, 10};
    int measures = 0, arranges = 0;
    int* arrangeLog = nullptr;  // also counted here (outlives the leaf)
    CountingLeaf() = default;
    explicit CountingLeaf(Size s) : size(s) {}
    Size measure(Size) override {
        ++measures;
        return size;
    }
    void arrange(Rect r) override {
        ++arranges;
        if (arrangeLog) ++*arrangeLog;
        Widget::arrange(r);
    }
    void set(Size s) {
        size = s;
        invalidateLayout();
    }
    void reset() { measures = arranges = 0; }
    // Asks for afterLayout(), which runs `after` (if set).
    void ask() { requestAfterLayout(); }
    std::function<void(CountingLeaf&)> after;
    void afterLayout() override {
        if (after) after(*this);
    }
};

// Records every call. Draw lists are deep-copied so they can be inspected after render returns.
struct RecordingRenderer : RendererBackend {
    struct Frame {
        WindowId window;
        Size pixelSize;
        float scale;
        DrawList drawList;
    };
    struct Texture {
        TextureDesc desc;
        std::vector<std::byte> pixels;
    };
    std::map<TextureId, Texture> textures;
    std::vector<std::vector<Frame>> renderCalls;
    // Per prepareFrame call: the windows and draw-list sizes it was given.
    std::vector<std::vector<std::pair<WindowId, std::size_t>>> prepareCalls;
    int createCalls = 0, updateCalls = 0, destroyCalls = 0;
    // false: prepareFrame and render keep nothing (prepareCalls and renderCalls stay empty) and
    // allocate nothing; they only count calls and note the last render's total vertex count, so
    // allocation counts and benchmarks see the library's own work.
    bool recordFrames = true;
    int prepareCount = 0, renderCount = 0;
    std::size_t lastVertices = 0;

    int textureCalls() const { return createCalls + updateCalls + destroyCalls; }

    void createTexture(TextureId id, const TextureDesc& d, std::span<const std::byte> px) override {
        ++createCalls;
        textures[id] = {d, {px.begin(), px.end()}};
    }
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> px) override {
        ++updateCalls;
        auto it = textures.find(id);
        if (it == textures.end()) return;
        const int bpp = bytesPerPixel(it->second.desc.format);
        for (int row = 0; row < h; ++row)
            for (int i = 0; i < w * bpp; ++i)
                it->second.pixels[static_cast<std::size_t>(((y + row) * it->second.desc.width + x) * bpp + i)] =
                    px[static_cast<std::size_t>(row * w * bpp + i)];
    }
    void destroyTexture(TextureId id) override {
        ++destroyCalls;
        textures.erase(id);
    }
    void prepareFrame(std::span<const FrameOutput> outs) override {
        ++prepareCount;
        if (!recordFrames) return;
        auto& call = prepareCalls.emplace_back();
        for (const auto& o : outs) call.emplace_back(o.window, o.drawList->commands.size());
    }
    void render(std::span<const FrameOutput> outs) override {
        ++renderCount;
        lastVertices = 0;
        for (const auto& o : outs) lastVertices += o.drawList->vertices.size();
        if (!recordFrames) return;
        auto& call = renderCalls.emplace_back();
        for (const auto& o : outs) call.push_back({o.window, o.pixelSize, o.scale, *o.drawList});
    }
    float lastMaxVertexX() const {
        float m = 0;
        if (renderCalls.empty()) return m;
        for (const auto& f : renderCalls.back())
            for (const auto& v : f.drawList.vertices) m = std::max(m, v.pos.x);
        return m;
    }
};

struct FakePlatform : PlatformBackend {
    bool multi = true;
    bool throwOnCreate = false;
    bool throwOnDestroy = false;
    std::vector<WindowId> created, destroyed;
    std::vector<std::pair<WindowId, std::string>> titles;
    std::vector<std::pair<WindowId, Rect>> rects;
    std::vector<WindowDesc> createdDescs;
    std::string clipboard;
    Cursor cursor = Cursor::Arrow;
    std::vector<std::pair<WindowId, bool>> textInput;  // every setTextInput call (started?), in order
    std::vector<std::optional<TextInputOptions>> textInputOptions;  // and its options, in order
    struct TextArea {
        WindowId id;
        Rect rect;
        float cursor;
    };
    std::vector<TextArea> textAreas;  // every setTextInputArea call, in order
    std::vector<WindowId> clearedCompositions;  // every clearComposition call, in order
    // Window positions in one desktop space and sizes in desktop units: windowOrigin answers
    // from origins, windowScale from scales (desktop units per platform logical unit; 1 when
    // absent), windowAt with the first window whose origin-and-size rect holds the point: first
    // in zOrder, then the rest by id (windows never created on this platform, such as main
    // windows), skipping windows created with WindowKind::Preview. origins are not gated by
    // caps: a "no positions" fixture leaves them empty.
    std::map<WindowId, Vec2> origins;
    std::map<WindowId, Size> sizes;
    std::map<WindowId, float> scales;
    // Optional capabilities: capabilities() answers caps; the calls record what they are asked.
    PlatformCapabilities caps;
    // Every moveWindow call; it answers caps.moveWindows and, when true, the window's origin
    // follows the move (as a real platform would report it).
    std::vector<std::pair<WindowId, Vec2>> moves;
    std::vector<WindowId> raised;  // every raiseWindow call
    std::vector<std::pair<WindowId, bool>> captureCalls;  // every setPointerCapture call (answers caps.pointerCapture)
    std::optional<Vec2> pointer;  // globalPointerPos
    std::vector<Rect> displayRects;  // displays()
    // The stacking order, front is top: createWindow and raiseWindow move an id to the front,
    // destroyWindow takes it out.
    std::vector<WindowId> zOrder;
    std::vector<WindowId> previews;  // created with WindowKind::Preview
    // Every setWindowState and setWindowFullscreen call, in order. They only record: a test
    // reports the outcome itself with Window::applyState, as a platform would later.
    std::vector<std::pair<WindowId, WindowState>> stateRequests;
    std::vector<std::pair<WindowId, bool>> fullscreenRequests;
    std::function<void(WindowId, bool)> onFullscreen;  // runs inside setWindowFullscreen when set
    bool throwOnState = false;  // both throw
    bool refuseStates = false;  // both answer false (a platform that refuses the request)

    bool supportsMultipleWindows() const override { return multi; }
    void createWindow(WindowId id, const WindowDesc& d) override {
        if (throwOnCreate) throw std::runtime_error("createWindow failed");
        created.push_back(id);
        createdDescs.push_back(d);
        if (d.kind == WindowKind::Preview) previews.push_back(id);
        toFront(id);
    }
    void destroyWindow(WindowId id) override {
        destroyed.push_back(id);
        std::erase(zOrder, id);
        if (throwOnDestroy) throw std::runtime_error("destroyWindow failed");
    }
    void setWindowRect(WindowId id, Rect r) override { rects.emplace_back(id, r); }
    void setWindowTitle(WindowId id, std::string_view s) override { titles.emplace_back(id, std::string(s)); }
    void setClipboardText(std::string_view t) override { clipboard = t; }
    std::string clipboardText() override { return clipboard; }
    bool hasClipboardText() override { return !clipboard.empty(); }
    void setCursor(Cursor c) override { cursor = c; }
    void setTextInput(WindowId id, const std::optional<TextInputOptions>& options) override {
        textInput.emplace_back(id, options.has_value());
        textInputOptions.push_back(options);
    }
    void setTextInputArea(WindowId id, const TextInputArea& a) override { textAreas.push_back({id, a.rect, a.cursorX}); }
    void clearComposition(WindowId id) override { clearedCompositions.push_back(id); }
    std::optional<Vec2> windowOrigin(WindowId id) override {
        auto it = origins.find(id);
        if (it == origins.end()) return std::nullopt;
        return it->second;
    }
    float windowScale(WindowId id) override {
        auto it = scales.find(id);
        return it == scales.end() ? 1.0f : it->second;
    }
    std::optional<WindowId> windowAt(Vec2 p) override {
        const auto holds = [&](WindowId id) {
            if (std::find(previews.begin(), previews.end(), id) != previews.end()) return false;
            auto o = origins.find(id);
            auto s = sizes.find(id);
            return o != origins.end() && s != sizes.end() &&
                   Rect{o->second.x, o->second.y, s->second.w, s->second.h}.contains(p);
        };
        for (WindowId id : zOrder)
            if (holds(id)) return id;
        for (const auto& entry : origins)
            if (std::find(zOrder.begin(), zOrder.end(), entry.first) == zOrder.end() && holds(entry.first))
                return entry.first;
        return std::nullopt;
    }
    PlatformCapabilities capabilities() const override { return caps; }
    bool moveWindow(WindowId id, Vec2 desktopTopLeft) override {
        moves.emplace_back(id, desktopTopLeft);
        if (caps.moveWindows) origins[id] = desktopTopLeft;
        return caps.moveWindows;
    }
    void raiseWindow(WindowId id) override {
        raised.push_back(id);
        toFront(id);
    }
    std::optional<Vec2> globalPointerPos() override { return pointer; }
    bool setPointerCapture(WindowId id, bool on) override {
        captureCalls.emplace_back(id, on);
        return caps.pointerCapture;
    }
    std::vector<Rect> displays() override { return displayRects; }
    bool setWindowState(WindowId id, WindowState s) override {
        stateRequests.emplace_back(id, s);
        if (throwOnState) throw std::runtime_error("setWindowState failed");
        return caps.windowStates && !refuseStates;
    }
    bool setWindowFullscreen(WindowId id, bool on) override {
        fullscreenRequests.emplace_back(id, on);
        if (throwOnState) throw std::runtime_error("setWindowFullscreen failed");
        if (onFullscreen) onFullscreen(id, on);
        return caps.windowStates && !refuseStates;
    }
    // Every setWindowLimits and setWindowSize call, in order.
    std::vector<std::pair<WindowId, WindowLimits>> limitCalls;
    std::vector<std::pair<WindowId, Size>> sizeRequests;
    void setWindowLimits(WindowId id, const WindowLimits& l) override { limitCalls.emplace_back(id, l); }
    bool setWindowSize(WindowId id, Size s) override {
        sizeRequests.emplace_back(id, s);
        return caps.windowLimits;
    }

private:
    void toFront(WindowId id) {
        std::erase(zOrder, id);
        zOrder.insert(zOrder.begin(), id);
    }
};
}  // namespace test
}  // namespace wb
