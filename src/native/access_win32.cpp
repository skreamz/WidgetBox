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
// ShowMenu and Dismiss have no UIA pattern: a reader reaches them through the keyboard.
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

#include <atomic>
#include <cmath>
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
#include "native_detail.hpp"

namespace wb::native::detail {
namespace {

constexpr HRESULT kGone = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
constexpr HRESULT kInvalidOperation = static_cast<HRESULT>(UIA_E_INVALIDOPERATION);
constexpr HRESULT kNotEnabled = static_cast<HRESULT>(UIA_E_ELEMENTNOTENABLED);
// UIA_ScrollPatternNoScroll (the SDK's is a const double MinGW lacks).
constexpr double kNoScroll = -1.0;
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
    // Under mutex; written on the host thread only (attach, then shutdown nulls them), so the host
    // may read them without the lock.
    SnapshotAccessOut* out = nullptr;
    Win32AccessOut* owner = nullptr;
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
                      public IGridItemProvider {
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
            if (const std::string_view t = uiaLocalizedType(info.role); !t.empty()) setString(ret, t);
            break;
        case UIA_HelpTextPropertyId:
            if (!info.description.empty()) setString(ret, info.description);
            break;
        case UIA_IsEnabledPropertyId: setBool(ret, !info.states.disabled); break;
        case UIA_HasKeyboardFocusPropertyId: setBool(ret, f.snap->focus == n.id); break;
        case UIA_IsKeyboardFocusablePropertyId: setBool(ret, info.states.focusable); break;
        case UIA_IsPasswordPropertyId: setBool(ret, info.states.password); break;
        case UIA_IsOffscreenPropertyId: setBool(ret, emptyRect(n.rectPx)); break;
        case UIA_IsDialogPropertyId: setBool(ret, info.role == AccessRole::Dialog); break;
        case UIA_LiveSettingPropertyId: setInt(ret, uiaLiveSetting(info.live)); break;
        case UIA_AutomationIdPropertyId: setString(ret, "wb-" + std::to_string(n.id)); break;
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
        setString(&v, f.node->info.value);
        *ret = v.bstrVal;
        return S_OK;
    }
    // IValueProvider's and IRangeValueProvider's (one signature, one override): read-only when
    // the node says so, or when it has no SetText and (with a range) neither step action.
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

    struct Found {
        std::shared_ptr<const AccessSnapshot> snap;
        const AccessSnapshotNode* node = nullptr;  // null only for the root before a snapshot
    };
    // The latest snapshot and this provider's node in it; UIA_E_ELEMENTNOTAVAILABLE when the
    // window is detached or the node is gone.
    HRESULT find(Found& f) const {
        std::lock_guard lock(w_->mutex);
        return findLocked(f);
    }
    // find, with w_->mutex held: the out cannot go (shutdown nulls it under the mutex first).
    HRESULT findLocked(Found& f) const {
        if (!w_->alive || !w_->out) return kGone;
        f.snap = w_->out->snapshot(w_->window);
        if (id_ == kRootId) {
            if (f.snap && !f.snap->nodes.empty()) f.node = &f.snap->nodes.front();
            return S_OK;
        }
        f.node = f.snap ? f.snap->find(id_) : nullptr;
        return f.node ? S_OK : kGone;
    }
    // find, requiring a node (the root before its first snapshot has none).
    HRESULT findNode(Found& f) const {
        const HRESULT hr = find(f);
        if (FAILED(hr)) return hr;
        return f.node ? S_OK : kGone;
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
    // Under w_->mutex, so nothing is posted once detach has begun.
    HRESULT post(bool UiaPatterns::*pattern, AccessAction action, AccessArgs args = {}) {
        std::lock_guard lock(w_->mutex);
        Found f;
        if (const HRESULT hr = findLocked(f); FAILED(hr)) return hr;
        if (!f.node) return kGone;
        if (pattern && !(uiaPatterns(f.node->info).*pattern)) return kInvalidOperation;
        w_->shared->postAccessAction(f.node->node, action, std::move(args));
        return S_OK;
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

LRESULT CALLBACK subclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data);

class Win32AccessOut final : public SnapshotAccessOut {
public:
    explicit Win32AccessOut(std::shared_ptr<Shared> shared)
        : SnapshotAccessOut(SnapshotOptions{.dropLiveAnnouncements = true}, [this] { raiseEvents(); }),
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
        w->owner = this;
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
    void refresh() override {
        if (readScreenReaderFlag()) {
            asked_ = true;
            shared_->postScreenReader(true);
        } else if (!uiaEventApiForTesting().clientsAreListening()) {
            asked_ = false;
            shared_->postScreenReader(false);
        }
    }

    // Host thread (the subclass procedure).
    void clientAsked() {
        if (asked_) return;
        asked_ = true;
        shared_->postScreenReader(true);
    }
    void screenReaderSettingChanged() {
        const bool on = readScreenReaderFlag();
        asked_ = on;
        shared_->postScreenReader(on);
    }
    // The window was destroyed while attached (WM_NCDESTROY): detached, its snapshot dropped.
    void destroyed(WindowId id) { detach(id); }

private:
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
            w.owner = nullptr;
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

    // The notify hook: the flush's events as UIA events (host thread).
    void raiseEvents() {
        const std::vector<SnapshotEvent> events = takeEvents();
        if (events.empty() || !uiaEventApiForTesting().clientsAreListening()) return;
        for (const SnapshotEvent& e : events) {
            const auto it = windows_.find(e.window);
            if (it == windows_.end()) continue;
            const std::shared_ptr<UiaWindow>& w = it->second;
            const std::shared_ptr<const AccessSnapshot> snap = snapshot(e.window);
            if (!snap || snap->nodes.empty()) continue;
            const int id = e.id == kAndroidHostViewId ? snap->nodes.front().id : e.id;
            const AccessSnapshotNode* node = snap->find(id);
            if (!node) continue;
            IRawElementProviderFragment* frag = UiaNode::providerFor(w, *snap, id);
            if (!frag) continue;
            IRawElementProviderSimple* p = static_cast<UiaNode*>(frag)->simple();
            raiseOne(e, *snap, *node, p);
            p->Release();
        }
    }
    static void raiseOne(const SnapshotEvent& e, const AccessSnapshot& snap, const AccessSnapshotNode& node,
                      IRawElementProviderSimple* p) {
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
            break;
        }
        case Kind::NodeChanged:
        case Kind::ValueChanged: {
            VARIANT before, after;
            VariantInit(&before);
            VariantInit(&after);
            PROPERTYID prop = UIA_NamePropertyId;
            if (e.kind == Kind::NodeChanged) {
                setString(&after, node.info.name);
            } else if (node.info.range) {
                prop = UIA_RangeValueValuePropertyId;
                after.vt = VT_R8;
                after.dblVal = node.info.range->now;
            } else {
                prop = UIA_ValueValuePropertyId;
                setString(&after, node.info.value);
            }
            api.raisePropertyChangedEvent(p, prop, &before, &after);
            VariantClear(&after);
            if (node.info.live != AccessLive::Off) api.raiseAutomationEvent(p, UIA_LiveRegionChangedEventId);
            break;
        }
        case Kind::Announcement: {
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

    std::shared_ptr<Shared> shared_;
    std::map<WindowId, std::shared_ptr<UiaWindow>> windows_;  // host thread only
    bool asked_ = false;  // a reader is active (posted true since the last false); host thread
};

LRESULT CALLBACK subclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    // A copy: WM_NCDESTROY's detach deletes the reference data.
    const std::shared_ptr<UiaWindow> w = *reinterpret_cast<std::shared_ptr<UiaWindow>*>(data);
    Win32AccessOut* owner = nullptr;
    {
        std::lock_guard lock(w->mutex);
        owner = w->owner;  // null once detached
    }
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
