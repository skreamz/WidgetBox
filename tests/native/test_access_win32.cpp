// The Windows UI Automation bridge (access_win32.cpp): the providers of a real (hidden) HWND that
// the Platform's own accessibility source attaches to, called in-process as UIA would call them.
// Windows only: CI's Windows jobs (MSVC, MinGW) and the local wine job, under which every case
// runs (Wine's uiautomationcore has all they call; none skips).
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map_desktop.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "native_detail.hpp"

using namespace wb;
using namespace wb::native;
namespace nd = wb::native::detail;

// The constants access_map_desktop.hpp writes out, against the SDK's.
static_assert(nd::uia::kButton == UIA_ButtonControlTypeId);
static_assert(nd::uia::kCheckBox == UIA_CheckBoxControlTypeId);
static_assert(nd::uia::kComboBox == UIA_ComboBoxControlTypeId);
static_assert(nd::uia::kEdit == UIA_EditControlTypeId);
static_assert(nd::uia::kImage == UIA_ImageControlTypeId);
static_assert(nd::uia::kListItem == UIA_ListItemControlTypeId);
static_assert(nd::uia::kList == UIA_ListControlTypeId);
static_assert(nd::uia::kMenu == UIA_MenuControlTypeId);
static_assert(nd::uia::kMenuBar == UIA_MenuBarControlTypeId);
static_assert(nd::uia::kMenuItem == UIA_MenuItemControlTypeId);
static_assert(nd::uia::kProgressBar == UIA_ProgressBarControlTypeId);
static_assert(nd::uia::kRadioButton == UIA_RadioButtonControlTypeId);
static_assert(nd::uia::kSlider == UIA_SliderControlTypeId);
static_assert(nd::uia::kSpinner == UIA_SpinnerControlTypeId);
static_assert(nd::uia::kTab == UIA_TabControlTypeId);
static_assert(nd::uia::kTabItem == UIA_TabItemControlTypeId);
static_assert(nd::uia::kText == UIA_TextControlTypeId);
static_assert(nd::uia::kToolBar == UIA_ToolBarControlTypeId);
static_assert(nd::uia::kToolTip == UIA_ToolTipControlTypeId);
static_assert(nd::uia::kTree == UIA_TreeControlTypeId);
static_assert(nd::uia::kTreeItem == UIA_TreeItemControlTypeId);
static_assert(nd::uia::kCustom == UIA_CustomControlTypeId);
static_assert(nd::uia::kGroup == UIA_GroupControlTypeId);
static_assert(nd::uia::kDataGrid == UIA_DataGridControlTypeId);
static_assert(nd::uia::kDataItem == UIA_DataItemControlTypeId);
static_assert(nd::uia::kWindow == UIA_WindowControlTypeId);
static_assert(nd::uia::kPane == UIA_PaneControlTypeId);
static_assert(nd::uia::kHeaderItem == UIA_HeaderItemControlTypeId);
static_assert(nd::uia::kTable == UIA_TableControlTypeId);
static_assert(nd::uia::kSeparator == UIA_SeparatorControlTypeId);
// uiaToggleState, uiaExpandCollapseState and uiaLiveSetting's numbers.
static_assert(ToggleState_Off == 0 && ToggleState_On == 1 && ToggleState_Indeterminate == 2);
static_assert(ExpandCollapseState_Collapsed == 0 && ExpandCollapseState_Expanded == 1 &&
              ExpandCollapseState_LeafNode == 3);
static_assert(Off == 0 && Polite == 1 && Assertive == 2);

namespace {

constexpr HRESULT kNotAvailable = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);

// Holds one reference.
template <class T>
struct Ref {
    T* p = nullptr;
    Ref() = default;
    explicit Ref(T* q) : p(q) {}
    Ref(Ref&& o) noexcept : p(std::exchange(o.p, nullptr)) {}
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T* operator->() const { return p; }
    T** put() {
        reset();
        return &p;
    }
    explicit operator bool() const { return p != nullptr; }
};

template <class I, class T>
Ref<I> query(T* from) {
    Ref<I> r;
    if (from) from->QueryInterface(__uuidof(I), reinterpret_cast<void**>(r.put()));
    return r;
}

// A hidden top-level window with DefWindowProcW.
HWND makeHwnd() {
    static const ATOM atom = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WidgetBoxUiaTest";
        return RegisterClassW(&wc);
    }();
    REQUIRE(atom != 0);
    HWND h = CreateWindowExW(0, L"WidgetBoxUiaTest", L"Main", WS_OVERLAPPEDWINDOW, 100, 100, 400, 300, nullptr,
                             nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(h != nullptr);
    return h;
}

std::wstring bstrText(const VARIANT& v) {
    if (v.vt != VT_BSTR || !v.bstrVal) return {};
    return std::wstring(v.bstrVal, SysStringLen(v.bstrVal));
}

template <class T>
T& at(T& w, float left, float top) {
    w.layout().offsets = {left, top, 0, 0};
    return w;
}

// A node with a fixed role, name and value, and optionally a live setting.
struct Probe : Widget {
    AccessRole accessRole = AccessRole::Status;
    std::string accessName, value;
    AccessLive live = AccessLive::Off;
    Probe(std::string n, AccessLive l) : accessName(std::move(n)), live(l) {}
    Size measure(Size) override { return {60, 10}; }
    void set(std::string v) {
        value = std::move(v);
        invalidatePaint();
    }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        out.role = accessRole;
        out.name = accessName;
        out.value = value;
        out.live = live;
    }
};

// What the bridge raised through uiaEventApiForTesting (replaced while one exists).
struct EventLog {
    struct Call {
        enum Kind { Automation, Structure, Property, Notification } kind;
        IRawElementProviderSimple* provider;  // compared only (released after the call)
        int id = 0;                           // event, property or change type
        int runtimeIdLength = 0;
        std::wstring text;                    // a BSTR property value, or the notification's text
        double number = 0;                    // a VT_R8 property value
    };
    static inline std::vector<Call> calls;
    static inline bool listening = true;
    nd::UiaEventApi saved = nd::uiaEventApiForTesting();

    EventLog() {
        calls.clear();
        listening = true;
        nd::UiaEventApi& api = nd::uiaEventApiForTesting();
        api.clientsAreListening = [] { return listening ? 1 : 0; };
        api.raiseAutomationEvent = [](IRawElementProviderSimple* p, int id) {
            calls.push_back({Call::Automation, p, id, 0, {}, 0});
            return 0L;
        };
        api.raiseStructureChangedEvent = [](IRawElementProviderSimple* p, int type, int*, int length) {
            calls.push_back({Call::Structure, p, type, length, {}, 0});
            return 0L;
        };
        api.raisePropertyChangedEvent = [](IRawElementProviderSimple* p, int id, const tagVARIANT*,
                                           const tagVARIANT* after) {
            Call c{Call::Property, p, id, 0, {}, 0};
            if (after->vt == VT_BSTR && after->bstrVal) c.text.assign(after->bstrVal, SysStringLen(after->bstrVal));
            if (after->vt == VT_R8) c.number = after->dblVal;
            calls.push_back(std::move(c));
            return 0L;
        };
        api.raiseNotificationEvent = [](IRawElementProviderSimple* p, int, int, const wchar_t* text, const wchar_t*) {
            calls.push_back({Call::Notification, p, 0, 0, text, 0});
            return 0L;
        };
    }
    EventLog(const EventLog&) = delete;
    EventLog& operator=(const EventLog&) = delete;
    ~EventLog() { nd::uiaEventApiForTesting() = saved; }
    static int count(Call::Kind k, int id) {
        int n = 0;
        for (const Call& c : calls)
            if (c.kind == k && (id < 0 || c.id == id)) ++n;
        return n;
    }
};

// COM on the test thread, as a host's UI thread has it (an apartment for UiaReturnRawElementProvider).
struct ComApartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComApartment() = default;
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
    ~ComApartment() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

// The Platform (with its own Win32 accessibility source) attached to a hidden HWND.
struct Rig {
    ComApartment com;
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    Canvas& canvas = win.root().add<Canvas>();
    Platform platform{ctx};
    HWND hwnd = makeHwnd();
    bool attached = false;

    Rig() {
        REQUIRE(platform.accessibility() != nullptr);
        ctx.setAccessibilityBridge(platform.accessibility());
        platform.attach(win, NativeWindow{HandleKind::Win32, hwnd, nullptr});
        attached = true;
    }
    ~Rig() {
        if (attached) platform.detach(win);
        ctx.setAccessibilityBridge(nullptr);
        DestroyWindow(hwnd);
    }
    // One host loop turn.
    void frame() {
        platform.poll();
        ctx.update(0);
        ctx.render();
    }
    // A client asks for the root; the tree is published by the frames after.
    void activate() {
        nd::sendGetObjectForTesting(hwnd);
        frame();
        frame();
        REQUIRE(ctx.screenReaderActive());
    }
    Ref<IRawElementProviderSimple> root() { return Ref<IRawElementProviderSimple>(nd::uiaRootForTesting(platform, hwnd)); }
    Ref<IRawElementProviderFragment> child(IUnknown* of, NavigateDirection d = NavigateDirection_FirstChild) {
        auto frag = query<IRawElementProviderFragment>(of);
        REQUIRE(frag);
        Ref<IRawElementProviderFragment> out;
        CHECK(frag->Navigate(d, out.put()) == S_OK);
        return out;
    }
};

VARIANT prop(IUnknown* node, PROPERTYID id) {
    auto simple = query<IRawElementProviderSimple>(node);
    VARIANT v;
    VariantInit(&v);
    REQUIRE(simple);
    CHECK(simple->GetPropertyValue(id, &v) == S_OK);
    return v;
}

template <class I>
Ref<I> pattern(IUnknown* node, PATTERNID id) {
    auto simple = query<IRawElementProviderSimple>(node);
    REQUIRE(simple);
    Ref<IUnknown> unk;
    CHECK(simple->GetPatternProvider(id, unk.put()) == S_OK);
    return query<I>(unk.p);
}

}  // namespace

TEST_CASE("UIA constants match the SDK") {
    CHECK(nd::uiaControlType(AccessRole::Button) == UIA_ButtonControlTypeId);
    CHECK(nd::uiaLiveSetting(AccessLive::Assertive) == Assertive);
}

TEST_CASE("UIA: no tree until a client asks for the root") {
    Rig r;
    r.canvas.add<Button>("OK");
    r.frame();
    CHECK(r.ctx.accessibilityTree() == nullptr);
    CHECK_FALSE(r.ctx.screenReaderActive());

    nd::sendGetObjectForTesting(r.hwnd);
    r.frame();
    REQUIRE(r.ctx.accessibilityTree() != nullptr);
    r.frame();
    const AccessNode* root = r.ctx.accessibilityTree()->root(r.win.id());
    REQUIRE(root != nullptr);
    REQUIRE_FALSE(root->children.empty());
    const AccessNode* first = r.ctx.accessibilityTree()->node(root->children.front());
    REQUIRE(first != nullptr);
    CHECK(first->info.role == AccessRole::Button);
    CHECK(first->info.name == "OK");
}

TEST_CASE("UIA: names, control types and patterns of a dialog") {
    Rig r;
    auto& ok = r.canvas.add<Button>("OK");
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    auto& check = at(r.canvas.add<Checkbox>("Loud"), 0, 40);
    auto& slider = at(r.canvas.add<Slider>(0.0f, 10.0f, 5.0f), 0, 80);
    slider.setStep(1.0f);
    r.activate();

    auto root = r.root();
    REQUIRE(root);
    auto button = r.child(root.p);
    REQUIRE(button);
    {
        VARIANT name = prop(button.p, UIA_NamePropertyId);
        CHECK(bstrText(name) == L"OK");
        VariantClear(&name);
        VARIANT type = prop(button.p, UIA_ControlTypePropertyId);
        CHECK(type.vt == VT_I4);
        CHECK(type.lVal == 50000);
        VARIANT fw = prop(button.p, UIA_FrameworkIdPropertyId);
        CHECK(bstrText(fw) == L"WidgetBox");
        VariantClear(&fw);
    }
    auto invoke = pattern<IInvokeProvider>(button.p, UIA_InvokePatternId);
    REQUIRE(invoke);
    CHECK(pattern<IToggleProvider>(button.p, UIA_TogglePatternId).p == nullptr);
    CHECK(invoke->Invoke() == S_OK);
    r.frame();
    CHECK(clicks == 1);

    auto box = r.child(button.p, NavigateDirection_NextSibling);
    REQUIRE(box);
    auto toggle = pattern<IToggleProvider>(box.p, UIA_TogglePatternId);
    REQUIRE(toggle);
    ToggleState ts = ToggleState_Indeterminate;
    CHECK(toggle->get_ToggleState(&ts) == S_OK);
    CHECK(ts == ToggleState_Off);
    CHECK(toggle->Toggle() == S_OK);
    r.frame();
    r.frame();
    CHECK(check.checked());
    CHECK(toggle->get_ToggleState(&ts) == S_OK);
    CHECK(ts == ToggleState_On);

    auto sl = r.child(box.p, NavigateDirection_NextSibling);
    REQUIRE(sl);
    auto range = pattern<IRangeValueProvider>(sl.p, UIA_RangeValuePatternId);
    REQUIRE(range);
    double v = 0;
    CHECK(range->get_Value(&v) == S_OK);
    CHECK(v == doctest::Approx(5.0));
    double smallChange = 0;
    CHECK(range->get_SmallChange(&smallChange) == S_OK);
    CHECK(smallChange == doctest::Approx(1.0));
    CHECK(range->SetValue(v + 1) == S_OK);
    r.frame();
    CHECK(slider.value() == doctest::Approx(6.0f));
}

TEST_CASE("UIA: bounding rectangles are screen pixels at scale") {
    Rig r;
    r.win.setDpiScale(2.0f);
    r.ctx.setUserScale(1.25f);
    auto& probe = at(r.canvas.add<Button>("Go"), 10, 20);
    probe.layout().preferred = Size{40, 8};
    r.activate();

    auto button = r.child(r.root().p);
    REQUIRE(button);
    POINT origin{0, 0};
    REQUIRE(ClientToScreen(r.hwnd, &origin));
    UiaRect rect{};
    CHECK(button->get_BoundingRectangle(&rect) == S_OK);
    CHECK(rect.left == doctest::Approx(origin.x + 25));
    CHECK(rect.top == doctest::Approx(origin.y + 50));
    CHECK(rect.width == doctest::Approx(100));
    CHECK(rect.height == doctest::Approx(20));
}

TEST_CASE("UIA: an element of a removed node is not available") {
    Rig r;
    auto& ok = r.canvas.add<Button>("OK");
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    r.canvas.add<Button>("Cancel");
    r.activate();

    auto button = r.child(r.root().p);
    REQUIRE(button);
    auto invoke = pattern<IInvokeProvider>(button.p, UIA_InvokePatternId);
    REQUIRE(invoke);
    ok.remove(Transition::Immediate);
    r.frame();
    r.frame();
    UiaRect rect{};
    CHECK(button->get_BoundingRectangle(&rect) == kNotAvailable);
    CHECK(invoke->Invoke() == kNotAvailable);
    r.frame();
    CHECK(clicks == 0);
}

TEST_CASE("UIA: detach while a client holds an element") {
    Rig r;
    r.canvas.add<Button>("OK");
    r.activate();

    auto root = r.root();
    REQUIRE(root);
    auto button = r.child(root.p);
    REQUIRE(button);
    auto invoke = pattern<IInvokeProvider>(button.p, UIA_InvokePatternId);
    REQUIRE(invoke);
    r.platform.detach(r.win);
    r.attached = false;
    CHECK(nd::uiaRootForTesting(r.platform, r.hwnd) == nullptr);

    UiaRect rect{};
    CHECK(button->get_BoundingRectangle(&rect) == kNotAvailable);
    CHECK(invoke->Invoke() == kNotAvailable);
    VARIANT v;
    VariantInit(&v);
    CHECK(query<IRawElementProviderSimple>(button.p)->GetPropertyValue(UIA_NamePropertyId, &v) == kNotAvailable);
    Ref<IRawElementProviderFragment> next;
    CHECK(button->Navigate(NavigateDirection_Parent, next.put()) == kNotAvailable);
    auto rootFrag = query<IRawElementProviderFragmentRoot>(root.p);
    REQUIRE(rootFrag);
    Ref<IRawElementProviderFragment> focus;
    CHECK(rootFrag->GetFocus(focus.put()) == kNotAvailable);
    invoke.reset();
    button.reset();
    root.reset();
    r.frame();
}

TEST_CASE("UIA: events go to the raise calls while clients listen") {
    Rig r;
    auto& ok = r.canvas.add<Button>("OK");
    auto& slider = at(r.canvas.add<Slider>(0.0f, 10.0f, 5.0f), 0, 40);
    slider.setStep(1.0f);
    auto& status = at(r.canvas.add<Probe>("Status", AccessLive::Polite), 0, 80);
    EventLog log;
    r.activate();
    // The tree's first publication: a structure change.
    CHECK(EventLog::count(EventLog::Call::Structure, StructureChangeType_ChildrenInvalidated) >= 1);

    EventLog::calls.clear();
    ok.focus();
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_AutomationFocusChangedEventId) == 1);

    EventLog::calls.clear();
    r.canvas.add<Button>("New");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Structure, StructureChangeType_ChildrenInvalidated) >= 1);
    // The root's children changed: no runtime id of its own (as its GetRuntimeId).
    for (const auto& c : EventLog::calls)
        if (c.kind == EventLog::Call::Structure) CHECK(c.runtimeIdLength == 0);

    EventLog::calls.clear();
    slider.setValue(7.0f);
    r.frame();
    int rangeChanges = 0;
    for (const auto& c : EventLog::calls)
        if (c.kind == EventLog::Call::Property && c.id == UIA_RangeValueValuePropertyId) {
            ++rangeChanges;
            CHECK(c.number == doctest::Approx(7.0));
        }
    CHECK(rangeChanges == 1);

    EventLog::calls.clear();
    status.set("Saved");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_LiveRegionChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Notification, -1) == 0);  // Narrator speaks live regions itself

    EventLog::calls.clear();
    r.ctx.announce("Done", AccessLive::Assertive);
    r.frame();
    REQUIRE(EventLog::count(EventLog::Call::Notification, -1) == 1);
    for (const auto& c : EventLog::calls)
        if (c.kind == EventLog::Call::Notification) CHECK(c.text == L"Done");

    // Nothing is raised while no client listens.
    EventLog::calls.clear();
    EventLog::listening = false;
    slider.focus();
    status.set("Again");
    r.ctx.announce("Quiet");
    r.frame();
    CHECK(EventLog::calls.empty());
}

TEST_CASE("UIA: a provider outlives its Platform") {
    ComApartment com;
    Context ctx;
    Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    win.root().add<Canvas>().add<Button>("OK");
    HWND hwnd = makeHwnd();
    auto platform = std::make_unique<Platform>(ctx);
    ctx.setAccessibilityBridge(platform->accessibility());
    platform->attach(win, NativeWindow{HandleKind::Win32, hwnd, nullptr});
    nd::sendGetObjectForTesting(hwnd);
    for (int i = 0; i < 2; ++i) {
        platform->poll();
        ctx.update(0);
        ctx.render();
    }
    Ref<IRawElementProviderSimple> root(nd::uiaRootForTesting(*platform, hwnd));
    REQUIRE(root);
    auto frag = query<IRawElementProviderFragment>(root.p);
    REQUIRE(frag);
    Ref<IRawElementProviderFragment> button;
    REQUIRE(frag->Navigate(NavigateDirection_FirstChild, button.put()) == S_OK);
    REQUIRE(button);
    auto invoke = pattern<IInvokeProvider>(button.p, UIA_InvokePatternId);
    REQUIRE(invoke);

    ctx.setAccessibilityBridge(nullptr);
    platform.reset();  // no detach first: the destructor's
    UiaRect rect{};
    CHECK(button->get_BoundingRectangle(&rect) == kNotAvailable);
    CHECK(invoke->Invoke() == kNotAvailable);
    Ref<IRawElementProviderFragment> focus;
    CHECK(query<IRawElementProviderFragmentRoot>(root.p)->GetFocus(focus.put()) == kNotAvailable);
    // The window still answers WM_GETOBJECT (its subclass is gone).
    nd::sendGetObjectForTesting(hwnd);
    invoke.reset();
    button.reset();
    frag.reset();
    root.reset();
    DestroyWindow(hwnd);
}

#endif  // _WIN32
