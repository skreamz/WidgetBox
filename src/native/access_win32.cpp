// The Windows UI Automation bridge (Layer 4f): a SnapshotAccessOut whose hand-written COM providers
// (no ATL) answer UIA for each attached HWND.
//   - attach subclasses the window (SetWindowSubclass): WM_GETOBJECT(UiaRootObjectId) returns the
//     window's root provider and marks a reader active (the first query answers with the root
//     only; the next flush publishes the tree); WM_SETTINGCHANGE(SPI_SETSCREENREADER) posts the
//     new flag.
//   - Providers run on UIA's threads: they read the latest snapshot (SnapshotAccessOut::snapshot)
//     and post actions through Shared, never touching the Context. Every method returns
//     UIA_E_ELEMENTNOTAVAILABLE once the window is detached or its node is gone.
//   - Events are raised from the host thread at flush time (the notify hook), only while UIA
//     clients listen, through uiaEventApiForTesting (the UiaRaise* calls; tests replace them).
//     A live node's Announcement (a new live node, or its name or value changing) is
//     LiveRegionChanged on the node; Context::announce's is a notification. A NodeChanged raises
//     only the properties that changed since the last flush's snapshot (Name, the value,
//     ControlType, HeadingLevel, ToggleState, ExpandCollapseState, SelectionItem.IsSelected). A new
//     table of texts raises LocalizedControlType for the nodes that have one of ours
//     (uiaLocalizedType).
//   - A dialog's title is no element while it is also the dialog's name
//     (SnapshotOptions::leaveOutDialogTitles).
//   - A text node (uiaPatterns(info).text) has the TextPattern: UiaTextRange objects over the
//     node's value, whose endpoints are UTF-8 byte offsets (access_text's units do the stepping).
// ShowMenu and Dismiss have no UIA pattern: a reader reaches them through the keyboard. Nor has
// Refresh (UIA has no custom actions); a pull to refresh is a touch gesture there. Nor has Edit: a
// row or cell is edited through the ValuePattern (SetText).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>

#include "access_map.hpp"
#include "access_map_desktop.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "access_text.hpp"
#include "native_detail.hpp"

namespace wb::native::detail {
namespace {

constexpr HRESULT kGone = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
constexpr HRESULT kInvalidOperation = static_cast<HRESULT>(UIA_E_INVALIDOPERATION);
constexpr HRESULT kNotEnabled = static_cast<HRESULT>(UIA_E_ELEMENTNOTENABLED);
// UIA_ScrollPatternNoScroll (the SDK's is a const double MinGW lacks).
constexpr double kNoScroll = -1.0;
// HeadingLevel_None (not in every SDK header MinGW has), what a client reads where it is unset.
constexpr int kHeadingLevelNone = 80050;
constexpr UINT_PTR kSubclassId = 0x57424155u;  // "WBAU"
// The window property holding the attached window's UiaWindow*, for the test hook only
// (uiaRootForTesting reads it: GetWindowSubclass is not in Wine's comctl32).
constexpr const wchar_t* kWindowProperty = L"WidgetBox.UiaWindow";
// A provider's id for the window's root: whatever nodes[0] of the latest snapshot is.
constexpr int kRootId = -1;

class UiaNode;
class Win32AccessOut;

// One attached window. The out (host thread) holds it, as do the providers and the subclass
// procedure's reference (subclassRef), all by shared_ptr.
//
// Lock order: a UiaWindow's mutex, then the snapshot's (SnapshotAccessOut::snapshot) or Shared's.
// Providers take them in that order; nothing on the host takes either of the others and then a
// window's mutex (the flush publishes, then calls the notify hook with no lock held).
struct UiaWindow {
    // Set before the window is published, then constant.
    HWND hwnd = nullptr;
    WindowId window{};
    std::shared_ptr<Shared> shared;
    std::mutex mutex;
    // Under mutex; written on the host thread only (attach, then shutdown nulls it), so the host
    // may read it without the lock.
    SnapshotAccessOut* out = nullptr;
    // Written on the host thread only (attach, then shutdown nulls it); atomic so the subclass
    // procedure reads it on every window message without taking the mutex.
    std::atomic<Win32AccessOut*> owner{nullptr};
    UiaNode* root = nullptr;  // a reference, released at detach
    bool alive = true;
    std::vector<UiaNode*> providers;  // every live provider object
    // The subclass procedure's reference data (host thread): a heap copy of the shared_ptr, deleted
    // once the subclass is removed (leaked if removing it fails, so the procedure never reaches a
    // freed window; it then finds no owner).
    std::shared_ptr<UiaWindow>* subclassRef = nullptr;
};

}  // namespace

UiaEventApi& uiaEventApiForTesting() {
    static UiaEventApi api{
        [] { return static_cast<int>(UiaClientsAreListening()); },
        [](IRawElementProviderSimple* p, int event) { return static_cast<long>(UiaRaiseAutomationEvent(p, event)); },
        [](IRawElementProviderSimple* p, int type, int* runtimeId, int length) {
            return static_cast<long>(
                UiaRaiseStructureChangedEvent(p, static_cast<StructureChangeType>(type), runtimeId, length));
        },
        [](IRawElementProviderSimple* p, int property, const tagVARIANT* before, const tagVARIANT* after) {
            return static_cast<long>(UiaRaiseAutomationPropertyChangedEvent(p, property, *before, *after));
        },
        nullptr,  // filled below: UiaRaiseNotificationEvent where the system has it
    };
    static const bool init = [] {
        using Fn = HRESULT(WINAPI*)(IRawElementProviderSimple*, NotificationKind, NotificationProcessing, BSTR, BSTR);
        // UiaRaiseNotificationEvent: Windows 10 1709 and later.
        static const Fn fn = [] {
            HMODULE core = GetModuleHandleW(L"uiautomationcore.dll");
            FARPROC proc = core ? GetProcAddress(core, "UiaRaiseNotificationEvent") : nullptr;
            return reinterpret_cast<Fn>(reinterpret_cast<void (*)()>(proc));
        }();
        if (fn)
            api.raiseNotificationEvent = [](IRawElementProviderSimple* p, int kind, int processing, const wchar_t* text,
                                            const wchar_t* activity) {
                BSTR t = SysAllocString(text);
                BSTR a = SysAllocString(activity);
                const HRESULT hr = fn(p, static_cast<NotificationKind>(kind),
                                      static_cast<NotificationProcessing>(processing), t, a);
                SysFreeString(t);
                SysFreeString(a);
                return static_cast<long>(hr);
            };
        return true;
    }();
    (void)init;
    return api;
}

namespace {

// Copies a UTF-8 string into a VT_BSTR variant.
void setString(VARIANT* v, std::string_view utf8) {
    const std::u16string w = utf16Of(utf8);
    v->vt = VT_BSTR;
    v->bstrVal = SysAllocStringLen(reinterpret_cast<const OLECHAR*>(w.data()), static_cast<UINT>(w.size()));
}
void setBool(VARIANT* v, bool b) {
    v->vt = VT_BOOL;
    v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
}
void setInt(VARIANT* v, int i) {
    v->vt = VT_I4;
    v->lVal = i;
}

bool emptyRect(const std::array<int, 4>& r) { return r[0] >= r[2] || r[1] >= r[3]; }

// The latest snapshot of a window and one node of it.
struct Found {
    std::shared_ptr<const AccessSnapshot> snap;
    const AccessSnapshotNode* node = nullptr;  // null only for the root before a snapshot
};
// Node `id` (kRootId: nodes[0], absent before the first snapshot) of w's latest snapshot, with
// w.mutex held (the out cannot go: shutdown nulls it under the mutex first); UIA_E_ELEMENTNOTAVAILABLE
// when the window is detached or the node is gone.
HRESULT findLocked(const UiaWindow& w, int id, Found& f) {
    if (!w.alive || !w.out) return kGone;
    f.snap = w.out->snapshot(w.window);
    if (id == kRootId) {
        if (f.snap && !f.snap->nodes.empty()) f.node = &f.snap->nodes.front();
        return S_OK;
    }
    f.node = f.snap ? f.snap->find(id) : nullptr;
    return f.node ? S_OK : kGone;
}
HRESULT findIn(UiaWindow& w, int id, Found& f) {
    std::lock_guard lock(w.mutex);
    return findLocked(w, id, f);
}
// Posts the action for node `id` when its patterns include `pattern` (null: no pattern needed).
// Queued under w.mutex, so nothing is posted once detach has begun; the host's wake is called after
// unlocking (setWake: never under a lock).
HRESULT postAction(UiaWindow& w, int id, bool UiaPatterns::*pattern, AccessAction action, AccessArgs args) {
    std::shared_ptr<const std::function<void()>> wake;
    {
        std::lock_guard lock(w.mutex);
        Found f;
        if (const HRESULT hr = findLocked(w, id, f); FAILED(hr)) return hr;
        if (!f.node) return kGone;
        if (pattern && !(uiaPatterns(f.node->info).*pattern)) return kInvalidOperation;
        wake = w.shared->queueAccessAction(f.node->node, action, std::move(args), f.node->partsChange);
    }
    Shared::callWake(wake);
    return S_OK;
}

// UIA's text units as access_text's: Format is a character (no formatting runs), Page the document.
TextUnit textUnitOf(::TextUnit unit) {
    switch (unit) {
    case TextUnit_Word: return TextUnit::Word;
    case TextUnit_Line: return TextUnit::Line;
    case TextUnit_Paragraph: return TextUnit::Paragraph;
    case TextUnit_Page:
    case TextUnit_Document: return TextUnit::Document;
    default: return TextUnit::Character;
    }
}

// A SAFEARRAY of one IUnknown (it takes its own reference).
SAFEARRAY* arrayOf(IUnknown* item) {
    SAFEARRAY* a = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);
    if (!a) return nullptr;
    LONG i = 0;
    if (FAILED(SafeArrayPutElement(a, &i, item))) {
        SafeArrayDestroy(a);
        return nullptr;
    }
    return a;
}

// {UiaTextRange's private IID}: QueryInterface with it gives the object itself (AddRef'd), so a
// range passed back in (Compare, CompareEndpoints, MoveEndpointByRange) is known to be one of ours.
constexpr GUID kTextRangeIid = {0x5762e7a1, 0x3d0c, 0x4f6b, {0x9a, 0x51, 0x57, 0x42, 0x54, 0x52, 0x4e, 0x47}};

// A text range of one node: [start, end) UTF-8 byte offsets into the value it was made from,
// clamped to the current value's size on each call (a value that changed under a range keeps its
// offsets, clamped). Any thread; the endpoints are under the range's own mutex, which is never
// held while another range's is taken (a lock of w's mutex may follow it: w's comes after).
class UiaTextRange final : public ITextRangeProvider {
public:
    UiaTextRange(std::shared_ptr<UiaWindow> w, int id, int start, int end)
        : w_(std::move(w)), id_(id), start_(start), end_(end) {}
    UiaTextRange(const UiaTextRange&) = delete;
    UiaTextRange& operator=(const UiaTextRange&) = delete;

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ITextRangeProvider) || riid == kTextRangeIid)
            *out = static_cast<ITextRangeProvider*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (left == 0) delete this;
        return left;
    }

    // ---- ITextRangeProvider ----
    HRESULT STDMETHODCALLTYPE Clone(ITextRangeProvider** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        *ret = new UiaTextRange(w_, id_, s, e);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Compare(ITextRangeProvider* range, BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = FALSE;
        if (!range) return E_INVALIDARG;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        int os = 0, oe = 0;
        if (!other(range, f, os, oe)) return S_OK;
        *ret = s == os && e == oe ? TRUE : FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CompareEndpoints(TextPatternRangeEndpoint endpoint, ITextRangeProvider* target,
                                               TextPatternRangeEndpoint targetEndpoint, int* ret) override {
        if (!ret) return E_POINTER;
        *ret = 0;
        if (!target) return E_INVALIDARG;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        int os = 0, oe = 0;
        if (!other(target, f, os, oe)) return E_INVALIDARG;
        const std::string_view v = f.node->info.value;
        // In code points (a reader may read the magnitude as characters).
        *ret = codePointOffset(v, endpoint == TextPatternRangeEndpoint_Start ? s : e) -
               codePointOffset(v, targetEndpoint == TextPatternRangeEndpoint_Start ? os : oe);
        return S_OK;
    }
    // At the end of the text (a degenerate range at size) this deliberately gives the last unit
    // (unitAt), so a caret after the last character reads that character, word or line.
    HRESULT STDMETHODCALLTYPE ExpandToEnclosingUnit(::TextUnit unit) override {
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        const ByteRange r = unitAt(f.node->info.value, s, textUnitOf(unit));
        store(r.start, r.end);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE FindAttribute(TEXTATTRIBUTEID, VARIANT, BOOL, ITextRangeProvider** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;  // no attribute runs
        Found f;
        return findIn(*w_, id_, f);
    }
    HRESULT STDMETHODCALLTYPE FindText(BSTR, BOOL, BOOL, ITextRangeProvider** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;  // unsupported: null means not found
        Found f;
        return findIn(*w_, id_, f);
    }
    HRESULT STDMETHODCALLTYPE GetAttributeValue(TEXTATTRIBUTEID, VARIANT* ret) override {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        Found f;
        if (const HRESULT hr = findIn(*w_, id_, f); FAILED(hr)) return hr;
        IUnknown* notSupported = nullptr;
        if (SUCCEEDED(UiaGetReservedNotSupportedValue(&notSupported)) && notSupported) {
            ret->vt = VT_UNKNOWN;
            ret->punkVal = notSupported;
        }
        return S_OK;
    }
    // One rectangle, the node's: there are no per-character rects.
    HRESULT STDMETHODCALLTYPE GetBoundingRectangles(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findIn(*w_, id_, f); FAILED(hr)) return hr;
        const std::array<int, 4>& r = f.node->rectPx;
        const bool none = emptyRect(r);
        *ret = SafeArrayCreateVector(VT_R8, 0, none ? 0u : 4u);
        if (!*ret) return E_OUTOFMEMORY;
        if (none) return S_OK;
        POINT origin{0, 0};
        ClientToScreen(w_->hwnd, &origin);
        double rect[4] = {static_cast<double>(origin.x) + r[0], static_cast<double>(origin.y) + r[1],
                          static_cast<double>(r[2]) - r[0], static_cast<double>(r[3]) - r[1]};
        for (LONG i = 0; i < 4; ++i) SafeArrayPutElement(*ret, &i, &rect[i]);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEnclosingElement(IRawElementProviderSimple** ret) override;
    HRESULT STDMETHODCALLTYPE GetText(int maxLength, BSTR* ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        int s = 0, e = 0;
        if (maxLength < -1) return E_INVALIDARG;  // -1: no limit
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        const std::string_view v = f.node->info.value;
        std::u16string text = utf16Of(v.substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s)));
        if (maxLength >= 0 && text.size() > static_cast<std::size_t>(maxLength))
            text.resize(static_cast<std::size_t>(maxLength));
        *ret = SysAllocStringLen(reinterpret_cast<const OLECHAR*>(text.data()), static_cast<UINT>(text.size()));
        return *ret ? S_OK : E_OUTOFMEMORY;
    }
    // ITextRangeProvider::Move: a degenerate range moves and stays degenerate; any other is
    // collapsed to the start of its first unit, moved, and expanded to the unit it lands in (it
    // cannot move onto the empty end). The count moved, negative backwards.
    HRESULT STDMETHODCALLTYPE Move(::TextUnit unit, int count, int* ret) override {
        if (!ret) return E_POINTER;
        *ret = 0;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        if (count == 0) return S_OK;
        const std::string_view v = f.node->info.value;
        const int size = static_cast<int>(v.size());
        const TextUnit u = textUnitOf(unit);
        if (s == e) {
            int at = s;
            const int moved = moveByUnits(v, at, u, count);
            store(at, at);
            *ret = count < 0 ? -moved : moved;
            return S_OK;
        }
        int at = unitAt(v, s, u).start;
        int moved = moveByUnits(v, at, u, count);
        if (count > 0 && at >= size && moved > 0) {
            // Past the last unit: back onto it.
            --moved;
            at = unitAt(v, size, u).start;
        }
        const ByteRange r = unitAt(v, at, u);
        store(r.start, r.end);
        *ret = count < 0 ? -moved : moved;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE MoveEndpointByUnit(TextPatternRangeEndpoint endpoint, ::TextUnit unit, int count,
                                                 int* ret) override {
        if (!ret) return E_POINTER;
        *ret = 0;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        if (count == 0) return S_OK;
        const bool atStart = endpoint == TextPatternRangeEndpoint_Start;
        int at = atStart ? s : e;
        const int moved = moveByUnits(f.node->info.value, at, textUnitOf(unit), count);
        setEndpoint(atStart, at, s, e);
        *ret = count < 0 ? -moved : moved;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE MoveEndpointByRange(TextPatternRangeEndpoint endpoint, ITextRangeProvider* target,
                                                  TextPatternRangeEndpoint targetEndpoint) override {
        if (!target) return E_INVALIDARG;
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        int os = 0, oe = 0;
        if (!other(target, f, os, oe)) return E_INVALIDARG;
        setEndpoint(endpoint == TextPatternRangeEndpoint_Start,
                    targetEndpoint == TextPatternRangeEndpoint_Start ? os : oe, s, e);
        return S_OK;
    }
    // A SetSelection of these byte offsets.
    HRESULT STDMETHODCALLTYPE Select() override {
        Found f;
        int s = 0, e = 0;
        if (const HRESULT hr = current(f, s, e); FAILED(hr)) return hr;
        if (!f.node->info.actions.has(AccessAction::SetSelection)) return kInvalidOperation;
        return postAction(*w_, id_, &UiaPatterns::text, AccessAction::SetSelection, AccessArgs{{}, s, e});
    }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return E_NOTIMPL; }       // one selection
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return E_NOTIMPL; }  // one selection
    HRESULT STDMETHODCALLTYPE ScrollIntoView(BOOL) override {
        Found f;
        return findIn(*w_, id_, f);
    }
    HRESULT STDMETHODCALLTYPE GetChildren(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findIn(*w_, id_, f); FAILED(hr)) return hr;
        *ret = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
        return *ret ? S_OK : E_OUTOFMEMORY;
    }

private:
    ~UiaTextRange() = default;

    // The node and this range's endpoints clamped to its current value.
    HRESULT current(Found& f, int& s, int& e) const {
        if (const HRESULT hr = findIn(*w_, id_, f); FAILED(hr)) return hr;
        const int size = static_cast<int>(f.node->info.value.size());
        {
            std::lock_guard lock(mutex_);
            s = start_;
            e = end_;
        }
        s = s < 0 ? 0 : s > size ? size : s;
        e = e < s ? s : e > size ? size : e;
        return S_OK;
    }
    void store(int s, int e) {
        std::lock_guard lock(mutex_);
        start_ = s;
        end_ = e;
    }
    // Moves one endpoint to `at`; the other follows when they would cross.
    void setEndpoint(bool atStart, int at, int s, int e) {
        if (atStart) {
            s = at;
            if (e < s) e = s;
        } else {
            e = at;
            if (s > e) s = e;
        }
        store(s, e);
    }
    // The endpoints of another range of the same node, clamped to f's value; false when it is not
    // one of ours or belongs to another node or window.
    bool other(ITextRangeProvider* range, const Found& f, int& s, int& e) const {
        void* ours = nullptr;
        if (FAILED(range->QueryInterface(kTextRangeIid, &ours)) || !ours) return false;
        auto* r = static_cast<UiaTextRange*>(static_cast<ITextRangeProvider*>(ours));
        const bool same = r->w_ == w_ && r->id_ == id_;
        if (same) {
            std::lock_guard lock(r->mutex_);
            s = r->start_;
            e = r->end_;
        }
        r->Release();
        const int size = static_cast<int>(f.node->info.value.size());
        s = s < 0 ? 0 : s > size ? size : s;
        e = e < s ? s : e > size ? size : e;
        return same;
    }

    std::shared_ptr<UiaWindow> w_;
    const int id_;  // the node's virtual id (never kRootId)
    mutable std::mutex mutex_;
    int start_ = 0, end_ = 0;  // under mutex_
    std::atomic<ULONG> refs_{1};
};

// The provider of one node (or of the window's root, kRootId). Reference counted; the object
// registers in its window's list while alive, so detach can disconnect it.
class UiaNode final : public IRawElementProviderSimple,
                      public IRawElementProviderFragment,
                      public IRawElementProviderFragmentRoot,
                      public IInvokeProvider,
                      public IToggleProvider,
                      public IValueProvider,
                      public IRangeValueProvider,
                      public IExpandCollapseProvider,
                      public ISelectionItemProvider,
                      public IScrollProvider,
                      public IGridProvider,
                      public IGridItemProvider,
                      public ITextProvider {
public:
    UiaNode(std::shared_ptr<UiaWindow> w, int id) : w_(std::move(w)), id_(id) {
        std::lock_guard lock(w_->mutex);
        w_->providers.push_back(this);
    }
    UiaNode(const UiaNode&) = delete;
    UiaNode& operator=(const UiaNode&) = delete;

    // An AddRef that fails (returns false) once the count reached zero (the object is going).
    bool tryAddRef() {
        ULONG c = refs_.load();
        while (c != 0)
            if (refs_.compare_exchange_weak(c, c + 1)) return true;
        return false;
    }
    IRawElementProviderSimple* simple() { return static_cast<IRawElementProviderSimple*>(this); }
    IRawElementProviderFragment* fragment() { return static_cast<IRawElementProviderFragment*>(this); }

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple))
            *out = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IRawElementProviderFragment))
            *out = static_cast<IRawElementProviderFragment*>(this);
        else if (riid == __uuidof(IRawElementProviderFragmentRoot) && id_ == kRootId)
            *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (riid == __uuidof(IInvokeProvider))
            *out = static_cast<IInvokeProvider*>(this);
        else if (riid == __uuidof(IToggleProvider))
            *out = static_cast<IToggleProvider*>(this);
        else if (riid == __uuidof(IValueProvider))
            *out = static_cast<IValueProvider*>(this);
        else if (riid == __uuidof(IRangeValueProvider))
            *out = static_cast<IRangeValueProvider*>(this);
        else if (riid == __uuidof(IExpandCollapseProvider))
            *out = static_cast<IExpandCollapseProvider*>(this);
        else if (riid == __uuidof(ISelectionItemProvider))
            *out = static_cast<ISelectionItemProvider*>(this);
        else if (riid == __uuidof(IScrollProvider))
            *out = static_cast<IScrollProvider*>(this);
        else if (riid == __uuidof(IGridProvider))
            *out = static_cast<IGridProvider*>(this);
        else if (riid == __uuidof(IGridItemProvider))
            *out = static_cast<IGridItemProvider*>(this);
        else if (riid == __uuidof(ITextProvider))
            *out = static_cast<ITextProvider*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (left == 0) delete this;
        return left;
    }

    // ---- IRawElementProviderSimple ----
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* ret) override {
        if (!ret) return E_POINTER;
        *ret = ProviderOptions_ServerSideProvider;
        Found f;
        return find(f);
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (!f.node) return S_OK;
        const UiaPatterns p = uiaPatterns(f.node->info);
        IUnknown* self = nullptr;
        switch (pattern) {
        case UIA_InvokePatternId: if (p.invoke) self = static_cast<IInvokeProvider*>(this); break;
        case UIA_TogglePatternId: if (p.toggle) self = static_cast<IToggleProvider*>(this); break;
        case UIA_ValuePatternId: if (p.value) self = static_cast<IValueProvider*>(this); break;
        case UIA_RangeValuePatternId: if (p.rangeValue) self = static_cast<IRangeValueProvider*>(this); break;
        case UIA_ExpandCollapsePatternId:
            if (p.expandCollapse) self = static_cast<IExpandCollapseProvider*>(this);
            break;
        case UIA_SelectionItemPatternId:
            if (p.selectionItem) self = static_cast<ISelectionItemProvider*>(this);
            break;
        case UIA_ScrollPatternId: if (p.scroll) self = static_cast<IScrollProvider*>(this); break;
        case UIA_GridPatternId: if (p.grid) self = static_cast<IGridProvider*>(this); break;
        case UIA_GridItemPatternId: if (p.gridItem) self = static_cast<IGridItemProvider*>(this); break;
        case UIA_TextPatternId: if (p.text) self = static_cast<ITextProvider*>(this); break;
        default: break;
        }
        if (self) {
            self->AddRef();
            *ret = self;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* ret) override {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        switch (property) {
        case UIA_ProviderDescriptionPropertyId:
        case UIA_FrameworkIdPropertyId: setString(ret, "WidgetBox"); return S_OK;
        default: break;
        }
        if (!f.node) {
            // The root before the first snapshot: a window, the rest from the host HWND.
            if (property == UIA_ControlTypePropertyId) setInt(ret, uiaControlType(AccessRole::Window));
            return S_OK;
        }
        const AccessSnapshotNode& n = *f.node;
        const AccessInfo& info = n.info;
        switch (property) {
        case UIA_NamePropertyId: setString(ret, info.name); break;
        case UIA_ControlTypePropertyId: setInt(ret, uiaControlType(info.role)); break;
        case UIA_LocalizedControlTypePropertyId:
            if (const std::string_view t = uiaLocalizedType(info.role, *f.snap->strings); !t.empty()) setString(ret, t);
            break;
        case UIA_HelpTextPropertyId:
            if (const std::string t = descriptionText(info, *f.snap->strings); !t.empty()) setString(ret, t);
            break;
        case UIA_IsEnabledPropertyId: setBool(ret, !info.states.disabled); break;
        case UIA_HasKeyboardFocusPropertyId: setBool(ret, f.snap->focus == n.id); break;
        case UIA_IsKeyboardFocusablePropertyId: setBool(ret, info.states.focusable); break;
        case UIA_IsPasswordPropertyId: setBool(ret, info.states.password); break;
        case UIA_IsDataValidForFormPropertyId: setBool(ret, !info.states.invalid); break;
        case UIA_IsOffscreenPropertyId: setBool(ret, emptyRect(n.rectPx)); break;
        case UIA_IsDialogPropertyId: setBool(ret, info.role == AccessRole::Dialog); break;
        case UIA_HeadingLevelPropertyId:
            if (const int level = uiaHeadingLevel(info); level > 0) setInt(ret, level);
            break;
        case UIA_LiveSettingPropertyId: setInt(ret, uiaLiveSetting(info.live)); break;
        case UIA_AutomationIdPropertyId: setString(ret, "wb-" + std::to_string(n.id)); break;
        case UIA_LabeledByPropertyId:
            if (n.labeledBy >= 0)
                if (IRawElementProviderSimple* label = simpleOf(providerFor(*f.snap, n.labeledBy))) {
                    ret->vt = VT_UNKNOWN;
                    ret->punkVal = label;  // the variant takes providerFor's reference
                }
            break;
        default: break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        return id_ == kRootId ? UiaHostProviderFromHwnd(w_->hwnd, ret) : S_OK;
    }

    // ---- IRawElementProviderFragment ----
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (!f.node) return S_OK;
        const AccessSnapshot& s = *f.snap;
        int to = 0;
        switch (direction) {
        case NavigateDirection_Parent:
            if (id_ == kRootId) return S_OK;  // the host HWND's provider supplies it
            to = f.node->parent;
            break;
        case NavigateDirection_FirstChild:
        case NavigateDirection_LastChild: {
            const std::vector<int>& kids = f.node->children;
            if (kids.empty()) return S_OK;
            to = direction == NavigateDirection_FirstChild ? kids.front() : kids.back();
            break;
        }
        case NavigateDirection_NextSibling:
        case NavigateDirection_PreviousSibling: {
            if (id_ == kRootId) return S_OK;
            const AccessSnapshotNode* parent = s.find(f.node->parent);
            if (!parent) return S_OK;
            const std::vector<int>& kids = parent->children;
            std::size_t i = 0;
            while (i < kids.size() && kids[i] != f.node->id) ++i;
            if (i == kids.size()) return S_OK;
            if (direction == NavigateDirection_NextSibling) {
                if (i + 1 >= kids.size()) return S_OK;
                to = kids[i + 1];
            } else {
                if (i == 0) return S_OK;
                to = kids[i - 1];
            }
            break;
        }
        default: return E_INVALIDARG;
        }
        *ret = providerFor(s, to);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (id_ == kRootId) return S_OK;  // hosted in a window: the host's runtime id
        *ret = runtimeId(id_);
        return *ret ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* ret) override {
        if (!ret) return E_POINTER;
        *ret = UiaRect{};
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (!f.node || emptyRect(f.node->rectPx)) return S_OK;
        POINT origin{0, 0};
        ClientToScreen(w_->hwnd, &origin);
        const std::array<int, 4>& r = f.node->rectPx;
        ret->left = static_cast<double>(origin.x) + r[0];
        ret->top = static_cast<double>(origin.y) + r[1];
        ret->width = static_cast<double>(r[2]) - r[0];
        ret->height = static_cast<double>(r[3]) - r[1];
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        return find(f);
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return post(nullptr, AccessAction::Focus); }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        UiaNode* root = rootRef(*w_);
        if (root) *ret = static_cast<IRawElementProviderFragmentRoot*>(root);
        return S_OK;
    }

    // ---- IRawElementProviderFragmentRoot (the root only) ----
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (!f.node || !std::isfinite(x) || !std::isfinite(y)) return S_OK;
        POINT p{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
        ScreenToClient(w_->hwnd, &p);
        const int hit = f.snap->hitTest(p.x, p.y);
        if (hit >= 0) *ret = providerFor(*f.snap, hit);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = find(f); FAILED(hr)) return hr;
        if (!f.node || f.snap->focus < 0 || f.snap->focus == f.node->id) return S_OK;
        *ret = providerFor(*f.snap, f.snap->focus);
        return S_OK;
    }

    // ---- IInvokeProvider, IToggleProvider ----
    HRESULT STDMETHODCALLTYPE Invoke() override { return post(&UiaPatterns::invoke, AccessAction::Activate); }
    HRESULT STDMETHODCALLTYPE Toggle() override { return post(&UiaPatterns::toggle, AccessAction::Activate); }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* ret) override {
        if (!ret) return E_POINTER;
        *ret = ToggleState_Off;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        *ret = static_cast<ToggleState>(uiaToggleState(f.node->info.states));
        return S_OK;
    }

    // ---- IValueProvider ----
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
        if (!value) return E_POINTER;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        if (!f.node->info.actions.has(AccessAction::SetText)) return kNotEnabled;
        const std::u16string_view text(reinterpret_cast<const char16_t*>(value));
        return post(&UiaPatterns::value, AccessAction::SetText, AccessArgs{utf8Of(text), 0, 0});
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        VARIANT v;
        setString(&v, editableValue(f.node->info));
        *ret = v.bstrVal;
        return S_OK;
    }
    // IValueProvider's and IRangeValueProvider's: one signature, so one override and one answer for
    // both patterns. Read-only when the node says so, or when it has no SetText and (with a range)
    // neither step action. A slider with a text for its value thus says that it can be changed,
    // which its steps do; setting the text is refused (SetValue above: no SetText).
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = TRUE;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        const AccessInfo& info = f.node->info;
        const bool steps = info.range && (info.actions.has(AccessAction::Increment) ||
                                          info.actions.has(AccessAction::Decrement));
        const bool writable = info.actions.has(AccessAction::SetText) || steps;
        *ret = info.states.readOnly || !writable ? TRUE : FALSE;
        return S_OK;
    }

    // ---- IRangeValueProvider ----
    HRESULT STDMETHODCALLTYPE SetValue(double value) override {
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        if (!f.node->info.range) return kInvalidOperation;
        if (!std::isfinite(value)) return E_INVALIDARG;
        // No SetValue action: one step towards the value.
        const double now = f.node->info.range->now;
        if (value == now) return S_OK;
        const AccessAction a = value > now ? AccessAction::Increment : AccessAction::Decrement;
        if (!f.node->info.actions.has(a)) return kNotEnabled;
        return post(&UiaPatterns::rangeValue, a);
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* ret) override { return rangeField(ret, &AccessRange::now); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* ret) override { return rangeField(ret, &AccessRange::max); }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* ret) override { return rangeField(ret, &AccessRange::min); }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* ret) override { return rangeField(ret, &AccessRange::step); }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* ret) override { return rangeField(ret, &AccessRange::step); }

    // ---- IExpandCollapseProvider ----
    HRESULT STDMETHODCALLTYPE Expand() override { return post(&UiaPatterns::expandCollapse, AccessAction::Expand); }
    HRESULT STDMETHODCALLTYPE Collapse() override { return post(&UiaPatterns::expandCollapse, AccessAction::Collapse); }
    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(ExpandCollapseState* ret) override {
        if (!ret) return E_POINTER;
        *ret = ExpandCollapseState_LeafNode;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        *ret = static_cast<ExpandCollapseState>(uiaExpandCollapseState(f.node->info.states));
        return S_OK;
    }

    // ---- ISelectionItemProvider ----
    HRESULT STDMETHODCALLTYPE Select() override { return post(&UiaPatterns::selectionItem, AccessAction::Activate); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override {
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        return f.node->info.states.selected ? S_OK : Select();
    }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        return f.node->info.states.selected ? kInvalidOperation : S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = FALSE;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        *ret = f.node->info.states.selected ? TRUE : FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        const int container = ancestor(*f.snap, *f.node, [](const AccessInfo& info) {
            switch (info.role) {
            case AccessRole::List: case AccessRole::Tree: case AccessRole::Table: case AccessRole::Grid:
            case AccessRole::TabList: case AccessRole::ComboBox: case AccessRole::Menu:
            case AccessRole::MenuBar: return true;
            default: return false;
            }
        });
        if (container >= 0) *ret = simpleOf(providerFor(*f.snap, container));
        return S_OK;
    }

    // ---- IScrollProvider ----
    HRESULT STDMETHODCALLTYPE Scroll(ScrollAmount horizontal, ScrollAmount vertical) override {
        auto inc = [](ScrollAmount a) { return a == ScrollAmount_LargeIncrement || a == ScrollAmount_SmallIncrement; };
        auto dec = [](ScrollAmount a) { return a == ScrollAmount_LargeDecrement || a == ScrollAmount_SmallDecrement; };
        if (inc(horizontal) || inc(vertical)) return post(&UiaPatterns::scroll, AccessAction::ScrollForward);
        if (dec(horizontal) || dec(vertical)) return post(&UiaPatterns::scroll, AccessAction::ScrollBackward);
        Found f;
        return findNode(f);
    }
    HRESULT STDMETHODCALLTYPE SetScrollPercent(double, double) override {
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        return kInvalidOperation;
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(double* ret) override { return noScroll(ret); }
    HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(double* ret) override { return noScroll(ret); }
    HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(double* ret) override { return noScroll(ret); }
    HRESULT STDMETHODCALLTYPE get_VerticalViewSize(double* ret) override { return noScroll(ret); }
    HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = FALSE;
        Found f;
        return findNode(f);
    }
    HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = FALSE;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        const AccessActions& a = f.node->info.actions;
        *ret = a.has(AccessAction::ScrollForward) || a.has(AccessAction::ScrollBackward) ? TRUE : FALSE;
        return S_OK;
    }

    // ---- IGridProvider ----
    HRESULT STDMETHODCALLTYPE GetItem(int row, int column, IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        // The descendants, breadth first (a table's rows hold its cells).
        std::vector<int> queue(f.node->children.begin(), f.node->children.end());
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const AccessSnapshotNode* n = f.snap->find(queue[i]);
            if (!n) continue;
            if (n->info.rowIndex == row && n->info.columnIndex == column) {
                *ret = simpleOf(providerFor(*f.snap, n->id));
                return S_OK;
            }
            queue.insert(queue.end(), n->children.begin(), n->children.end());
        }
        return E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE get_RowCount(int* ret) override { return infoField(ret, &AccessInfo::rowCount); }
    HRESULT STDMETHODCALLTYPE get_ColumnCount(int* ret) override { return infoField(ret, &AccessInfo::columnCount); }

    // ---- IGridItemProvider ----
    HRESULT STDMETHODCALLTYPE get_Row(int* ret) override { return infoField(ret, &AccessInfo::rowIndex); }
    HRESULT STDMETHODCALLTYPE get_Column(int* ret) override { return infoField(ret, &AccessInfo::columnIndex); }
    HRESULT STDMETHODCALLTYPE get_RowSpan(int* ret) override { return one(ret); }
    HRESULT STDMETHODCALLTYPE get_ColumnSpan(int* ret) override { return one(ret); }
    HRESULT STDMETHODCALLTYPE get_ContainingGrid(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        const int grid = ancestor(*f.snap, *f.node, [](const AccessInfo& info) { return uiaPatterns(info).grid; });
        if (grid >= 0) *ret = simpleOf(providerFor(*f.snap, grid));
        return S_OK;
    }

    // ---- ITextProvider: ranges over the value, in UTF-8 bytes ----
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findText(f); FAILED(hr)) return hr;
        const AccessInfo& info = f.node->info;
        const int size = static_cast<int>(info.value.size());
        // No selection: a caret at the end. The anchor may follow the caret.
        int a = info.selectionStart < 0 ? size : info.selectionStart;
        int b = info.selectionEnd < 0 ? size : info.selectionEnd;
        if (a > b) std::swap(a, b);
        return rangeArray(f, a, b, ret);
    }
    HRESULT STDMETHODCALLTYPE GetVisibleRanges(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findText(f); FAILED(hr)) return hr;
        return rangeArray(f, 0, static_cast<int>(f.node->info.value.size()), ret);
    }
    HRESULT STDMETHODCALLTYPE RangeFromChild(IRawElementProviderSimple* child, ITextRangeProvider** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!child) return E_INVALIDARG;
        return get_DocumentRange(ret);  // no embedded objects
    }
    HRESULT STDMETHODCALLTYPE RangeFromPoint(UiaPoint, ITextRangeProvider** ret) override {
        return get_DocumentRange(ret);  // no per-character rects
    }
    HRESULT STDMETHODCALLTYPE get_DocumentRange(ITextRangeProvider** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        Found f;
        if (const HRESULT hr = findText(f); FAILED(hr)) return hr;
        *ret = new UiaTextRange(w_, f.node->id, 0, static_cast<int>(f.node->info.value.size()));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SupportedTextSelection(SupportedTextSelection* ret) override {
        if (!ret) return E_POINTER;
        *ret = SupportedTextSelection_Single;
        Found f;
        return findText(f);
    }

    // The runtime id {UiaAppendRuntimeId, id}.
    static SAFEARRAY* runtimeId(int id) {
        SAFEARRAY* a = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!a) return nullptr;
        LONG i = 0;
        int v = UiaAppendRuntimeId;
        SafeArrayPutElement(a, &i, &v);
        i = 1;
        v = id;
        SafeArrayPutElement(a, &i, &v);
        return a;
    }
    // The provider for virtual id `id` of the snapshot: the window's root for nodes[0], else a new
    // object (AddRef'd). Null when detached.
    static IRawElementProviderFragment* providerFor(const std::shared_ptr<UiaWindow>& w, const AccessSnapshot& s, int id) {
        if (!s.nodes.empty() && s.nodes.front().id == id) {
            UiaNode* root = rootRef(*w);
            return root ? root->fragment() : nullptr;
        }
        return (new UiaNode(w, id))->fragment();
    }
    // The window's root provider (AddRef'd) while it is attached, else null. Any thread: shutdown
    // clears `alive` and `root` under the mutex before it releases the root.
    static UiaNode* rootRef(UiaWindow& w) {
        std::lock_guard lock(w.mutex);
        UiaNode* root = w.alive ? w.root : nullptr;
        return root && root->tryAddRef() ? root : nullptr;
    }

private:
    ~UiaNode() {
        std::lock_guard lock(w_->mutex);
        std::erase(w_->providers, this);
    }

    // The latest snapshot and this provider's node in it; UIA_E_ELEMENTNOTAVAILABLE when the
    // window is detached or the node is gone.
    HRESULT find(Found& f) const { return findIn(*w_, id_, f); }
    // find, requiring a node (the root before its first snapshot has none).
    HRESULT findNode(Found& f) const {
        const HRESULT hr = find(f);
        if (FAILED(hr)) return hr;
        return f.node ? S_OK : kGone;
    }
    // find, requiring a node with the TextPattern.
    HRESULT findText(Found& f) const {
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        return uiaPatterns(f.node->info).text ? S_OK : kInvalidOperation;
    }
    // A SAFEARRAY of one new range of f's node.
    HRESULT rangeArray(const Found& f, int start, int end, SAFEARRAY** ret) const {
        auto* range = new UiaTextRange(w_, f.node->id, start, end);
        *ret = arrayOf(range);
        range->Release();
        return *ret ? S_OK : E_OUTOFMEMORY;
    }
    IRawElementProviderFragment* providerFor(const AccessSnapshot& s, int id) const { return providerFor(w_, s, id); }
    static IRawElementProviderSimple* simpleOf(IRawElementProviderFragment* p) {
        return p ? static_cast<IRawElementProviderSimple*>(static_cast<UiaNode*>(p)) : nullptr;
    }
    // The nearest ancestor of n whose info passes, -1 when none.
    template <class Pred>
    static int ancestor(const AccessSnapshot& s, const AccessSnapshotNode& n, Pred pred) {
        for (const AccessSnapshotNode* p = s.find(n.parent); p; p = s.find(p->parent))
            if (pred(p->info)) return p->id;
        return -1;
    }
    // Posts the action for this node when its patterns include `pattern` (null: no pattern needed).
    HRESULT post(bool UiaPatterns::*pattern, AccessAction action, AccessArgs args = {}) {
        return postAction(*w_, id_, pattern, action, std::move(args));
    }
    HRESULT rangeField(double* ret, double AccessRange::*field) {
        if (!ret) return E_POINTER;
        *ret = 0;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        if (!f.node->info.range) return kInvalidOperation;
        *ret = (*f.node->info.range).*field;
        return S_OK;
    }
    HRESULT infoField(int* ret, int AccessInfo::*field) {
        if (!ret) return E_POINTER;
        *ret = 0;
        Found f;
        if (const HRESULT hr = findNode(f); FAILED(hr)) return hr;
        *ret = f.node->info.*field < 0 ? 0 : f.node->info.*field;
        return S_OK;
    }
    HRESULT one(int* ret) {
        if (!ret) return E_POINTER;
        *ret = 1;
        Found f;
        return findNode(f);
    }
    HRESULT noScroll(double* ret) {
        if (!ret) return E_POINTER;
        *ret = kNoScroll;
        Found f;
        return findNode(f);
    }

    std::shared_ptr<UiaWindow> w_;
    const int id_;
    std::atomic<ULONG> refs_{1};
};

HRESULT STDMETHODCALLTYPE UiaTextRange::GetEnclosingElement(IRawElementProviderSimple** ret) {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    Found f;
    if (const HRESULT hr = findIn(*w_, id_, f); FAILED(hr)) return hr;
    IRawElementProviderFragment* frag = UiaNode::providerFor(w_, *f.snap, id_);
    if (frag) *ret = static_cast<UiaNode*>(frag)->simple();
    return S_OK;
}

LRESULT CALLBACK subclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data);

class Win32AccessOut final : public SnapshotAccessOut {
public:
    explicit Win32AccessOut(std::shared_ptr<Shared> shared)
        : SnapshotAccessOut(SnapshotOptions{.leaveOutDialogTitles = true}, [this] { raiseEvents(); }),
          shared_(std::move(shared)) {}
    ~Win32AccessOut() override {
        while (!windows_.empty()) release(windows_.begin()->first);
    }
    Win32AccessOut(const Win32AccessOut&) = delete;
    Win32AccessOut& operator=(const Win32AccessOut&) = delete;

    void attach(WindowId id, const NativeWindow& nw) override {
        if (nw.kind != HandleKind::Win32 || !nw.handle) return;
        release(id);
        auto w = std::make_shared<UiaWindow>();
        w->hwnd = static_cast<HWND>(nw.handle);
        w->window = id;
        w->out = this;
        w->shared = shared_;
        w->owner.store(this);
        w->root = new UiaNode(w, kRootId);
        w->subclassRef = new std::shared_ptr<UiaWindow>(w);
        if (!SetWindowSubclass(w->hwnd, subclassProc, kSubclassId, reinterpret_cast<DWORD_PTR>(w->subclassRef))) {
            delete std::exchange(w->subclassRef, nullptr);
            shutdown(*w);
            return;
        }
        // For the test hook only (uiaRootForTesting).
        SetPropW(w->hwnd, kWindowProperty, w.get());
        windows_[id] = std::move(w);
    }
    void detach(WindowId id) override {
        release(id);
        SnapshotAccessOut::detach(id);
    }
    // The flag on: a reader. Off: none, unless a UIA client is still connected (it keeps a
    // query-activated reader).
    void refresh() override { readerFlag(readScreenReaderFlag()); }

    // Host thread (the subclass procedure).
    void clientAsked() {
        if (asked_) return;
        asked_ = true;
        shared_->postScreenReader(true);
    }
    void screenReaderSettingChanged() { readerFlag(readScreenReaderFlag()); }
    // The window was destroyed while attached (WM_NCDESTROY): detached, its snapshot dropped.
    void destroyed(WindowId id) { detach(id); }

private:
    // SPI_GETSCREENREADER read as `on` (refresh, WM_SETTINGCHANGE): on posts a reader; off posts
    // none only after a reader was posted (never an initial "off", which Shared would report as a
    // change and so override a reader state the host set) and while no UIA client listens (a
    // connected client keeps its query-activated reader).
    void readerFlag(bool on) {
        if (on) {
            asked_ = true;
            shared_->postScreenReader(true);
        } else if (asked_ && !uiaEventApiForTesting().clientsAreListening()) {
            asked_ = false;
            shared_->postScreenReader(false);
        }
    }

    static bool readScreenReaderFlag() {
        BOOL on = FALSE;
        if (!SystemParametersInfoW(SPI_GETSCREENREADER, 0, &on, 0)) return false;
        return on != FALSE;
    }

    void release(WindowId id) {
        const auto it = windows_.find(id);
        if (it == windows_.end()) return;
        const std::shared_ptr<UiaWindow> w = std::move(it->second);
        windows_.erase(it);
        textSeen_.erase(id);
        seen_.erase(id);
        shutdown(*w);
    }
    // Marks the window gone (no provider reaches the out from here on), disconnects every live
    // provider and removes the subclass.
    static void shutdown(UiaWindow& w) {
        std::vector<UiaNode*> held;
        UiaNode* root = nullptr;
        {
            std::lock_guard lock(w.mutex);
            w.alive = false;
            w.out = nullptr;
            w.owner.store(nullptr);
            root = std::exchange(w.root, nullptr);
            for (UiaNode* p : w.providers)
                if (p->tryAddRef()) held.push_back(p);
        }
        for (UiaNode* p : held) {
            UiaDisconnectProvider(p->simple());
            p->Release();
        }
        if (w.subclassRef) {
            UiaReturnRawElementProvider(w.hwnd, 0, 0, nullptr);
            RemovePropW(w.hwnd, kWindowProperty);
            // On failure (another thread's window) the reference stays, and the procedure finds
            // no owner.
            if (RemoveWindowSubclass(w.hwnd, subclassProc, kSubclassId)) delete w.subclassRef;
            w.subclassRef = nullptr;
        }
        if (root) root->Release();
    }

    // The notify hook: the flush's events as UIA events (host thread). Each attached window's
    // snapshot is then recorded as seen_ (whether or not a client listens), which the next flush's
    // NodeChanged events compare with.
    void raiseEvents() {
        const std::vector<SnapshotEvent> events = takeEvents();
        if (events.empty()) return;
        std::map<WindowId, std::shared_ptr<const AccessSnapshot>> before;
        for (const auto& entry : windows_) {
            std::shared_ptr<const AccessSnapshot>& last = seen_[entry.first];
            before[entry.first] = std::exchange(last, snapshot(entry.first));
        }
        if (!uiaEventApiForTesting().clientsAreListening()) {
            // Nothing seen while no client listens: no stale comparison once one does.
            textSeen_.clear();
            return;
        }
        for (const auto& entry : before) {
            const auto it = windows_.find(entry.first);
            const std::shared_ptr<const AccessSnapshot> snap = snapshot(entry.first);
            if (it == windows_.end() || !snap) continue;
            const std::shared_ptr<UiaWindow> w = it->second;  // held: a raised event may detach it
            raiseTypeNames(w, *snap, entry.second.get());
        }
        for (const SnapshotEvent& e : events) {
            const auto it = windows_.find(e.window);
            if (it == windows_.end()) continue;
            const std::shared_ptr<UiaWindow>& w = it->second;
            const std::shared_ptr<const AccessSnapshot> snap = snapshot(e.window);
            if (!snap || snap->nodes.empty()) continue;
            const int id = e.id == kAndroidHostViewId ? snap->nodes.front().id : e.id;
            const AccessSnapshotNode* node = snap->find(id);
            if (!node) continue;
            const AccessSnapshot* prev = before[e.window].get();
            const AccessSnapshotNode* old = prev ? prev->find(id) : nullptr;
            if (old && old->node != node->node) old = nullptr;
            IRawElementProviderFragment* frag = UiaNode::providerFor(w, *snap, id);
            if (!frag) continue;
            IRawElementProviderSimple* p = static_cast<UiaNode*>(frag)->simple();
            raiseOne(e, *snap, *node, old, p);
            p->Release();
        }
    }
    // A property change event from `before` to `after` (both cleared afterwards).
    static void raiseProperty(IRawElementProviderSimple* p, PROPERTYID prop, VARIANT& before, VARIANT& after) {
        uiaEventApiForTesting().raisePropertyChangedEvent(p, prop, &before, &after);
        VariantClear(&before);
        VariantClear(&after);
    }
    // LocalizedControlType of the nodes whose name for it reads differently in a new table (`prev`: the
    // snapshot before, null when none).
    static void raiseTypeNames(const std::shared_ptr<UiaWindow>& w, const AccessSnapshot& snap,
                               const AccessSnapshot* prev) {
        if (!prev || prev->strings == snap.strings) return;
        for (const AccessSnapshotNode& node : snap.nodes) {
            const AccessSnapshotNode* old = prev->find(node.id);
            if (!old || old->node != node.node || old->info.role != node.info.role) continue;
            const std::string_view was = uiaLocalizedType(old->info.role, *prev->strings);
            const std::string_view now = uiaLocalizedType(node.info.role, *snap.strings);
            if (was == now) continue;
            IRawElementProviderFragment* frag = UiaNode::providerFor(w, snap, node.id);
            if (!frag) continue;
            IRawElementProviderSimple* p = static_cast<UiaNode*>(frag)->simple();
            VARIANT before, after;
            VariantInit(&before);
            VariantInit(&after);
            setString(&before, was);
            setString(&after, now);
            raiseProperty(p, UIA_LocalizedControlTypePropertyId, before, after);
            p->Release();
        }
    }
    // The value's change of a node with the Value or RangeValue pattern, as the one property that
    // uiaValueChange picks (old: its last value; null when unknown, an empty before).
    static void raiseValue(IRawElementProviderSimple* p, const AccessSnapshotNode& node, const AccessSnapshotNode* old) {
        VARIANT before, after;
        VariantInit(&before);
        VariantInit(&after);
        if (uiaValueChange(node.info, old ? &old->info : nullptr) == UiaValueChange::Number) {
            if (old && old->info.range) {
                before.vt = VT_R8;
                before.dblVal = old->info.range->now;
            }
            after.vt = VT_R8;
            after.dblVal = node.info.range->now;
            raiseProperty(p, UIA_RangeValueValuePropertyId, before, after);
        } else {
            if (old) setString(&before, editableValue(old->info));
            setString(&after, editableValue(node.info));
            raiseProperty(p, UIA_ValueValuePropertyId, before, after);
        }
    }
    // A NodeChanged's property changes against the node as the last flush had it (`old`; null when
    // unknown, which raises none): Name when the name changed, the value's property when the value
    // did, ControlType and HeadingLevel when they did, and ToggleState, ExpandCollapseState and
    // SelectionItem.IsSelected when the node has the pattern and its state changed. A rect-only or
    // description-only change raises none.
    static void raiseNodeChanges(IRawElementProviderSimple* p, const AccessSnapshotNode& node,
                                 const AccessSnapshotNode* old) {
        if (!old) return;
        const AccessInfo& a = node.info;
        const AccessInfo& b = old->info;
        const UiaPatterns patterns = uiaPatterns(a);
        VARIANT before, after;
        VariantInit(&before);
        VariantInit(&after);
        if (a.name != b.name) {
            setString(&before, b.name);
            setString(&after, a.name);
            raiseProperty(p, UIA_NamePropertyId, before, after);
        }
        if (uiaControlType(a.role) != uiaControlType(b.role)) {
            setInt(&before, uiaControlType(b.role));
            setInt(&after, uiaControlType(a.role));
            raiseProperty(p, UIA_ControlTypePropertyId, before, after);
        }
        if (uiaHeadingLevel(a) != uiaHeadingLevel(b)) {
            setInt(&before, std::max(uiaHeadingLevel(b), kHeadingLevelNone));
            setInt(&after, std::max(uiaHeadingLevel(a), kHeadingLevelNone));
            raiseProperty(p, UIA_HeadingLevelPropertyId, before, after);
        }
        const bool rangeMoved = a.range && (!b.range || a.range->now != b.range->now);
        const bool valueMoved = editableValue(a) != editableValue(b);
        if ((patterns.value || patterns.rangeValue) && (valueMoved || rangeMoved)) raiseValue(p, node, old);
        if (patterns.toggle && uiaToggleState(a.states) != uiaToggleState(b.states)) {
            setInt(&before, uiaToggleState(b.states));
            setInt(&after, uiaToggleState(a.states));
            raiseProperty(p, UIA_ToggleToggleStatePropertyId, before, after);
        }
        if (patterns.expandCollapse && uiaExpandCollapseState(a.states) != uiaExpandCollapseState(b.states)) {
            setInt(&before, uiaExpandCollapseState(b.states));
            setInt(&after, uiaExpandCollapseState(a.states));
            raiseProperty(p, UIA_ExpandCollapseExpandCollapseStatePropertyId, before, after);
        }
        if (patterns.selectionItem && a.states.selected != b.states.selected) {
            setBool(&before, b.states.selected);
            setBool(&after, a.states.selected);
            raiseProperty(p, UIA_SelectionItemIsSelectedPropertyId, before, after);
        }
    }
    void raiseOne(const SnapshotEvent& e, const AccessSnapshot& snap, const AccessSnapshotNode& node,
                  const AccessSnapshotNode* old, IRawElementProviderSimple* p) {
        using Kind = AccessEvent::Kind;
        const UiaEventApi& api = uiaEventApiForTesting();
        const bool isRoot = node.id == snap.nodes.front().id;
        switch (e.kind) {
        case Kind::FocusChanged:
            if (snap.focus == node.id && !isRoot) api.raiseAutomationEvent(p, UIA_AutomationFocusChangedEventId);
            break;
        case Kind::TreeChanged:
        case Kind::ScreenChanged: {
            // The root has no runtime id of its own (GetRuntimeId: the host's).
            int rid[2] = {UiaAppendRuntimeId, node.id};
            api.raiseStructureChangedEvent(p, StructureChangeType_ChildrenInvalidated, isRoot ? nullptr : rid,
                                           isRoot ? 0 : 2);
            forgetGoneText(e.window, snap);
            break;
        }
        case Kind::NodeChanged:
        case Kind::ValueChanged: {
            // A live node's change comes with its own Announcement (the LiveRegionChanged below).
            if (e.kind == Kind::NodeChanged)
                raiseNodeChanges(p, node, old);
            else
                raiseValue(p, node, old);
            if (uiaPatterns(node.info).text) raiseTextEvents(e, node, p);
            break;
        }
        case Kind::Announcement: {
            // A live node's (a new one, or a change of its name or value): LiveRegionChanged on it,
            // which Narrator and NVDA answer by reading the node. Context::announce's: a
            // notification.
            if (e.id != kAndroidHostViewId) {
                api.raiseAutomationEvent(p, UIA_LiveRegionChangedEventId);
                break;
            }
            if (!api.raiseNotificationEvent || e.text.empty()) break;
            const std::u16string text = utf16Of(e.text);
            api.raiseNotificationEvent(p, NotificationKind_Other,
                                       e.live == AccessLive::Assertive ? NotificationProcessing_ImportantMostRecent
                                                                       : NotificationProcessing_CurrentThenMostRecent,
                                       reinterpret_cast<const wchar_t*>(text.c_str()), L"WidgetBox");
            break;
        }
        }
    }

    // What a text node last showed a client, by window and virtual id: the selection and a key of
    // the value (its stamp, else a hash of its bytes). Host thread only; updated as events are
    // raised, and cleared by a flush that raises none because no client listens.
    struct TextSeen {
        int selectionStart = -1, selectionEnd = -1;
        std::uint64_t valueKey = 0;
    };
    static std::uint64_t valueKeyOf(const AccessInfo& info) {
        if (info.valueRevision != 0) return info.valueRevision;
        return static_cast<std::uint64_t>(std::hash<std::string_view>{}(info.value));
    }
    // The TextPattern's events for a NodeChanged or ValueChanged of a text node: TextChanged for a
    // ValueChanged, or a NodeChanged whose value differs from the last seen; TextSelectionChanged for
    // a NodeChanged whose selection moved (the first seen counts as moved when it has one).
    void raiseTextEvents(const SnapshotEvent& e, const AccessSnapshotNode& node, IRawElementProviderSimple* p) {
        const UiaEventApi& api = uiaEventApiForTesting();
        const TextSeen now{node.info.selectionStart, node.info.selectionEnd, valueKeyOf(node.info)};
        std::map<int, TextSeen>& seen = textSeen_[e.window];
        const auto [it, fresh] = seen.try_emplace(node.id, now);
        const TextSeen before = it->second;
        it->second = now;
        const bool valueChanged =
            e.kind == AccessEvent::Kind::ValueChanged || (!fresh && before.valueKey != now.valueKey);
        bool selectionMoved = false;
        if (e.kind == AccessEvent::Kind::NodeChanged)
            selectionMoved = fresh ? now.selectionStart >= 0
                                   : before.selectionStart != now.selectionStart ||
                                         before.selectionEnd != now.selectionEnd;
        if (valueChanged) api.raiseAutomationEvent(p, UIA_Text_TextChangedEventId);
        if (selectionMoved) api.raiseAutomationEvent(p, UIA_Text_TextSelectionChangedEventId);
    }
    // Drops what was seen of the window's nodes the snapshot no longer has.
    void forgetGoneText(WindowId window, const AccessSnapshot& snap) {
        const auto it = textSeen_.find(window);
        if (it == textSeen_.end()) return;
        std::erase_if(it->second, [&snap](const auto& entry) { return snap.find(entry.first) == nullptr; });
    }

    std::shared_ptr<Shared> shared_;
    std::map<WindowId, std::shared_ptr<UiaWindow>> windows_;  // host thread only
    std::map<WindowId, std::map<int, TextSeen>> textSeen_;    // host thread only
    // Each attached window's snapshot as the last flush published it (NodeChanged compares with
    // it). Host thread only.
    std::map<WindowId, std::shared_ptr<const AccessSnapshot>> seen_;
    bool asked_ = false;  // a reader is active (posted true since the last false); host thread
};

LRESULT CALLBACK subclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    // A copy: WM_NCDESTROY's detach deletes the reference data.
    const std::shared_ptr<UiaWindow> w = *reinterpret_cast<std::shared_ptr<UiaWindow>*>(data);
    Win32AccessOut* const owner = w->owner.load();  // null once detached; no lock per message
    if (!owner) return DefSubclassProc(hwnd, msg, wParam, lParam);
    switch (msg) {
    case WM_GETOBJECT:
        if (static_cast<long>(lParam) == static_cast<long>(UiaRootObjectId)) {
            if (UiaNode* root = UiaNode::rootRef(*w)) {
                owner->clientAsked();
                const LRESULT r = UiaReturnRawElementProvider(hwnd, wParam, lParam, root->simple());
                root->Release();
                return r;
            }
        }
        break;
    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETSCREENREADER) owner->screenReaderSettingChanged();
        break;
    case WM_NCDESTROY:
        owner->destroyed(w->window);
        break;
    default: break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

}  // namespace

std::shared_ptr<AccessOut> makeWin32AccessOut(std::shared_ptr<Shared> shared) {
    return std::make_shared<Win32AccessOut>(std::move(shared));
}

IRawElementProviderSimple* uiaRootForTesting(Platform& p, void* hwnd) {
    auto* w = hwnd ? static_cast<UiaWindow*>(GetPropW(static_cast<HWND>(hwnd), kWindowProperty)) : nullptr;
    if (!w || w->shared != PlatformAccess::sharedPtr(p)) return nullptr;
    UiaNode* root = UiaNode::rootRef(*w);
    return root ? root->simple() : nullptr;
}

long long sendGetObjectForTesting(void* hwnd) {
    return static_cast<long long>(
        SendMessageW(static_cast<HWND>(hwnd), WM_GETOBJECT, 0, static_cast<LPARAM>(UiaRootObjectId)));
}

}  // namespace wb::native::detail
