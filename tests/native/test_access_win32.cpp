// The Windows UI Automation bridge (access_win32.cpp): the providers of a real (hidden) HWND that
// the Platform's own accessibility source attaches to, called in-process as UIA would call them.
// Windows only: CI's Windows jobs (MSVC, MinGW) and the local wine job, under which every case
// runs (Wine's uiautomationcore has all they call) except the UIA client case, which skips under
// Wine (see it).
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
#include <uiautomationclient.h>

#include <doctest/doctest.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/input_binding.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/native.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map_desktop.hpp"
#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "marked_strings.hpp"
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
static_assert(nd::uia::kHyperlink == UIA_HyperlinkControlTypeId);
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
    bool readOnly = false;
    AccessStates states;  // readOnly aside
    Probe(std::string n, AccessLive l) : accessName(std::move(n)), live(l) {}
    Size measure(Size) override { return {60, 10}; }
    void set(std::string v) {
        value = std::move(v);
        invalidatePaint();
    }
    void rename(std::string n) {
        accessName = std::move(n);
        invalidatePaint();
    }
    void setStates(AccessStates s) {
        states = s;
        invalidatePaint();
    }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        out.role = accessRole;
        out.name = accessName;
        out.value = value;
        out.live = live;
        out.states = states;
        out.states.readOnly = readOnly;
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
        double number = 0;                    // a VT_R8, VT_I4 or VT_BOOL (1 or 0) property value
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
            if (after->vt == VT_I4) c.number = after->lVal;
            if (after->vt == VT_BOOL) c.number = after->boolVal != VARIANT_FALSE ? 1 : 0;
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
    // The last call of kind k with id `id` (null when none).
    static const Call* last(Call::Kind k, int id) {
        const Call* found = nullptr;
        for (const Call& c : calls)
            if (c.kind == k && c.id == id) found = &c;
        return found;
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

// The first range of a SAFEARRAY of IUnknown (GetSelection, GetVisibleRanges); destroys it.
Ref<ITextRangeProvider> firstRange(SAFEARRAY* a) {
    Ref<IUnknown> unk;
    if (!a) return Ref<ITextRangeProvider>();
    LONG lo = 0, hi = -1;
    SafeArrayGetLBound(a, 1, &lo);
    SafeArrayGetUBound(a, 1, &hi);
    if (hi >= lo) SafeArrayGetElement(a, &lo, unk.put());
    SafeArrayDestroy(a);
    return query<ITextRangeProvider>(unk.p);
}

std::wstring rangeText(ITextRangeProvider* r, int maxLength = -1) {
    BSTR b = nullptr;
    CHECK(r->GetText(maxLength, &b) == S_OK);
    std::wstring out = b ? std::wstring(b, SysStringLen(b)) : std::wstring();
    SysFreeString(b);
    return out;
}

Ref<ITextRangeProvider> cloneOf(ITextRangeProvider* r) {
    Ref<ITextRangeProvider> out;
    CHECK(r->Clone(out.put()) == S_OK);
    return out;
}

// "a\u00e9\U0001F600b wide": a (byte 0), e-acute (1-2), the emoji (3-6), b (7), a space (8), "wide" (9-12).
const char* const kWide = "a\xC3\xA9\xF0\x9F\x98\x80" "b wide";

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
    // IsDataValidForForm: true, then false while the checkbox has an invalid reason.
    {
        VARIANT valid = prop(box.p, UIA_IsDataValidForFormPropertyId);
        CHECK(valid.vt == VT_BOOL);
        CHECK(valid.boolVal == VARIANT_TRUE);
        check.setInvalidReason("Required");
        r.frame();
        r.frame();
        valid = prop(box.p, UIA_IsDataValidForFormPropertyId);
        CHECK(valid.vt == VT_BOOL);
        CHECK(valid.boolVal == VARIANT_FALSE);
        check.setInvalidReason({});
        r.frame();
        r.frame();
    }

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

TEST_CASE("UIA: a field's help text ends with its max length") {
    Rig r;
    auto& field = r.canvas.add<TextField>();
    field.setLabel("Nickname");
    field.setMaxLength(12);
    r.activate();
    auto root = r.root();
    REQUIRE(root);
    auto node = r.child(root.p);
    REQUIRE(node);
    VARIANT help = prop(node.p, UIA_HelpTextPropertyId);
    CHECK(bstrText(help) == L"At most 12 characters");
    VariantClear(&help);
    field.setAccessibleDescription("Shown to your friends");
    r.frame();
    help = prop(node.p, UIA_HelpTextPropertyId);
    CHECK(bstrText(help) == L"Shown to your friends, At most 12 characters");
    VariantClear(&help);
}

TEST_CASE("UIA: a heading has its level, a link is invoked") {
    Rig r;
    r.canvas.add<Label>("Sound").setAccessibleHeading(2);
    auto& more = at(r.canvas.add<Button>("Read more"), 0, 40);
    more.setAccessibleRole(AccessRole::Link);
    int clicks = 0;
    more.clicked.connect([&] { ++clicks; });
    r.activate();

    auto root = r.root();
    REQUIRE(root);
    auto heading = r.child(root.p);
    REQUIRE(heading);
    VARIANT type = prop(heading.p, UIA_ControlTypePropertyId);
    CHECK(type.lVal == 50020);
    VARIANT level = prop(heading.p, UIA_HeadingLevelPropertyId);
    CHECK(level.vt == VT_I4);
    CHECK(level.lVal == 80052);
    auto link = r.child(heading.p, NavigateDirection_NextSibling);
    REQUIRE(link);
    type = prop(link.p, UIA_ControlTypePropertyId);
    CHECK(type.lVal == 50005);
    level = prop(link.p, UIA_HeadingLevelPropertyId);
    CHECK(level.vt == VT_EMPTY);
    auto invoke = pattern<IInvokeProvider>(link.p, UIA_InvokePatternId);
    REQUIRE(invoke);
    CHECK(invoke->Invoke() == S_OK);
    r.frame();
    CHECK(clicks == 1);
}

TEST_CASE("UIA: LabeledBy is the label's provider") {
    Rig r;
    auto& slider = r.canvas.add<Slider>(0.0f, 10.0f, 5.0f);
    auto& label = at(r.canvas.add<Label>("Volume"), 0, 40);
    slider.setLabeledBy(&label);
    r.activate();

    auto root = r.root();
    REQUIRE(root);
    auto sl = r.child(root.p);
    REQUIRE(sl);
    auto text = r.child(sl.p, NavigateDirection_NextSibling);
    REQUIRE(text);
    {
        VARIANT by = prop(sl.p, UIA_LabeledByPropertyId);
        REQUIRE(by.vt == VT_UNKNOWN);
        REQUIRE(by.punkVal != nullptr);
        VARIANT name = prop(by.punkVal, UIA_NamePropertyId);
        CHECK(bstrText(name) == L"Volume");
        VariantClear(&name);
        // The label's node, by its id.
        VARIANT got = prop(by.punkVal, UIA_AutomationIdPropertyId), want = prop(text.p, UIA_AutomationIdPropertyId);
        CHECK(bstrText(got) == bstrText(want));
        VariantClear(&got);
        VariantClear(&want);
        // The variant holds the only reference.
        by.punkVal->AddRef();
        CHECK(by.punkVal->Release() == 1u);
        VariantClear(&by);
    }
    // Empty for a node without a label, and for the slider once its label has no node.
    CHECK(prop(text.p, UIA_LabeledByPropertyId).vt == VT_EMPTY);
    CHECK(prop(root.p, UIA_LabeledByPropertyId).vt == VT_EMPTY);
    label.setAccessibilityHidden(true);
    r.frame();
    r.frame();
    CHECK(prop(sl.p, UIA_LabeledByPropertyId).vt == VT_EMPTY);
    VARIANT name = prop(sl.p, UIA_NamePropertyId);
    CHECK(bstrText(name) == L"Volume");
    VariantClear(&name);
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

    // Also where it is the focused node's new name.
    ok.focus();
    r.frame();
    EventLog::calls.clear();
    ok.setText("Sent");
    r.ctx.announce("Sent");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 1);
    CHECK(EventLog::count(EventLog::Call::Notification, -1) == 1);

    // Nothing is raised while no client listens.
    EventLog::calls.clear();
    EventLog::listening = false;
    slider.focus();
    status.set("Again");
    r.ctx.announce("Quiet");
    r.frame();
    CHECK(EventLog::calls.empty());
}

TEST_CASE("UIA: a slider's spoken text is its Value beside the RangeValue") {
    Rig r;
    auto& slider = r.canvas.add<Slider>(0.0f, 2.0f, 1.0f);
    slider.setStep(1.0f);
    slider.setAccessibleName("Quality");
    slider.setValueText([](float v) { return std::string(v < 1 ? "Low" : v < 2 ? "Medium" : "High"); });
    EventLog log;
    r.activate();
    auto root = r.root();
    REQUIRE(root);
    auto el = r.child(root.p);
    REQUIRE(el);
    auto value = pattern<IValueProvider>(el.p, UIA_ValuePatternId);
    auto range = pattern<IRangeValueProvider>(el.p, UIA_RangeValuePatternId);
    REQUIRE(value);
    REQUIRE(range);
    const auto text = [&] {
        BSTR b = nullptr;
        CHECK(value->get_Value(&b) == S_OK);
        std::wstring out = b ? std::wstring(b, SysStringLen(b)) : std::wstring();
        SysFreeString(b);
        return out;
    };
    CHECK(text() == L"Medium");
    double number = 0;
    CHECK(range->get_Value(&number) == S_OK);
    CHECK(number == doctest::Approx(1.0));
    // One answer for both patterns: the number can be stepped, the text can't be set.
    BOOL readOnly = TRUE;
    CHECK(value->get_IsReadOnly(&readOnly) == S_OK);
    CHECK(readOnly == FALSE);
    CHECK(FAILED(value->SetValue(L"High")));
    r.frame();
    CHECK(slider.value() == 1.0f);

    // The number moved: RangeValue.Value alone.
    EventLog::calls.clear();
    slider.setValue(2.0f);
    r.frame();
    CHECK(text() == L"High");
    CHECK(EventLog::count(EventLog::Call::Property, UIA_RangeValueValuePropertyId) == 1);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_ValueValuePropertyId) == 0);

    // Only the text did: Value.Value alone (value events wait out their throttle).
    EventLog::calls.clear();
    slider.setValueText([](float) { return std::string("Best"); });
    r.ctx.update(1);
    r.frame();
    CHECK(text() == L"Best");
    REQUIRE(EventLog::count(EventLog::Call::Property, UIA_ValueValuePropertyId) == 1);
    CHECK(EventLog::last(EventLog::Call::Property, UIA_ValueValuePropertyId)->text == L"Best");
    CHECK(EventLog::count(EventLog::Call::Property, UIA_RangeValueValuePropertyId) == 0);
}

TEST_CASE("UIA: a new language renames the localized control types and is told") {
    Rig r;
    at(r.canvas.add<Probe>("Saved", AccessLive::Off), 0, 0);
    EventLog log;
    r.activate();
    auto root = r.root();
    auto node = r.child(root.p);
    REQUIRE(node);
    VARIANT v = prop(node.p, UIA_LocalizedControlTypePropertyId);
    CHECK(bstrText(v) == L"status");
    VariantClear(&v);

    EventLog::calls.clear();
    r.ctx.setStrings(markedStrings());
    r.frame();
    v = prop(node.p, UIA_LocalizedControlTypePropertyId);
    CHECK(bstrText(v) == L"<status>");
    VariantClear(&v);
    v = prop(node.p, UIA_ControlTypePropertyId);
    CHECK(v.lVal == UIA_TextControlTypeId);
    VariantClear(&v);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_LocalizedControlTypePropertyId) == 1);
    const EventLog::Call* renamed = EventLog::last(EventLog::Call::Property, UIA_LocalizedControlTypePropertyId);
    REQUIRE(renamed != nullptr);
    CHECK(renamed->text == L"<status>");
    CHECK(EventLog::count(EventLog::Call::Structure, StructureChangeType_ChildrenInvalidated) == 1);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);
}

TEST_CASE("UIA: a live node that appears is announced once") {
    Rig r;
    r.canvas.add<Button>("OK");
    EventLog log;
    r.activate();

    // A toast: the core sends its Announcement and the parent's TreeChanged, no NodeChanged.
    EventLog::calls.clear();
    auto& toast = at(r.canvas.add<Probe>("Saved", AccessLive::Polite), 0, 40);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_LiveRegionChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Notification, -1) == 0);

    // A change of its value: still exactly one (the Announcement's, not the ValueChanged's too).
    EventLog::calls.clear();
    toast.set("Again");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_LiveRegionChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Notification, -1) == 0);

    // A change of its name with its states (a NodeChanged): one as well.
    EventLog::calls.clear();
    AccessStates busy;
    busy.disabled = true;
    toast.setStates(busy);
    toast.rename("Saved twice");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_LiveRegionChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 1);
}

TEST_CASE("UIA: a rebinding button's capture raises one notification at each end") {
    for (const bool named : {false, true}) {
        INFO("named ", named);
        Rig r;
        auto& b = r.canvas.add<KeyBindingButton>(InputBinding{Key::W});
        if (named) b.setAccessibleName("Forward");
        const auto c = b.captured.connect([&](const std::optional<InputBinding>& got) {
            if (got) b.setBinding(got);
        });
        EventLog log;
        r.activate();
        b.focus();
        r.frame();
        const auto press = [&](Key k) {
            EventLog::calls.clear();
            r.ctx.queueEvent(r.win.id(), KeyEvent{k, true, false, {}, k});
            r.ctx.queueEvent(r.win.id(), KeyEvent{k, false, false, {}, k});
            r.frame();
        };
        const auto said = [] { return EventLog::last(EventLog::Call::Notification, 0); };
        press(Key::Enter);
        REQUIRE(b.capturing());
        CHECK(EventLog::count(EventLog::Call::Notification, -1) == 1);
        CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);
        REQUIRE(said() != nullptr);
        CHECK(said()->text == L"Press a key or button\u2026");
        press(Key::S);
        REQUIRE_FALSE(b.capturing());
        REQUIRE(EventLog::count(EventLog::Call::Notification, -1) == 1);
        CHECK(said()->text == L"S");
        // The new name of an unnamed one is an event of its own.
        CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == (named ? 0 : 1));
        press(Key::Enter);
        press(Key::Escape);
        REQUIRE(EventLog::count(EventLog::Call::Notification, -1) == 1);
        CHECK(said()->text == L"S");
        CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);
    }
}

TEST_CASE("UIA: a state change raises its own property, not the name") {
    Rig r;
    auto& box = r.canvas.add<Checkbox>("Agree");
    auto& field = at(r.canvas.add<TextField>("ab"), 0, 40);
    auto& section = at(r.canvas.add<Probe>("Section", AccessLive::Off), 0, 80);
    section.accessRole = AccessRole::TreeItem;
    AccessStates folded;
    folded.expandable = true;
    section.setStates(folded);
    auto& row = at(r.canvas.add<Probe>("Row", AccessLive::Off), 0, 120);
    row.accessRole = AccessRole::ListItem;
    AccessStates selectable;
    selectable.selectable = true;
    row.setStates(selectable);
    EventLog log;
    r.activate();

    // A toggle: one ToggleState change, no Name.
    EventLog::calls.clear();
    box.setChecked(true);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_ToggleToggleStatePropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_ToggleToggleStatePropertyId))
        CHECK(c->number == doctest::Approx(1.0));
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);

    // A typed character: the text events, no Name.
    field.focus();
    r.frame();
    r.frame();
    EventLog::calls.clear();
    r.ctx.queueEvent(r.win.id(), TextInputEvent{"c"});
    r.frame();
    CHECK(field.text() == "abc");
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_Text_TextChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);

    // An expand: one ExpandCollapseState change, no Name.
    EventLog::calls.clear();
    AccessStates open = folded;
    open.expanded = true;
    section.setStates(open);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_ExpandCollapseExpandCollapseStatePropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_ExpandCollapseExpandCollapseStatePropertyId))
        CHECK(c->number == doctest::Approx(1.0));
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);

    // A selection: one IsSelected change.
    EventLog::calls.clear();
    AccessStates picked = selectable;
    picked.selected = true;
    row.setStates(picked);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_SelectionItemIsSelectedPropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_SelectionItemIsSelectedPropertyId))
        CHECK(c->number == doctest::Approx(1.0));
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);

    // A real rename: one Name change, with the new name.
    EventLog::calls.clear();
    section.rename("Chapter");
    r.frame();
    REQUIRE(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 1);
    CHECK(EventLog::last(EventLog::Call::Property, UIA_NamePropertyId)->text == L"Chapter");
}

TEST_CASE("UIA: a changed role and heading level raise their properties") {
    Rig r;
    auto& text = r.canvas.add<Label>("Sound");
    auto& more = at(r.canvas.add<Button>("Read more"), 0, 40);
    EventLog log;
    r.activate();

    // A Label that becomes a heading is a Text still: its level alone.
    EventLog::calls.clear();
    text.setAccessibleHeading(2);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_HeadingLevelPropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_HeadingLevelPropertyId))
        CHECK(c->number == doctest::Approx(80052.0));
    CHECK(EventLog::count(EventLog::Call::Property, UIA_ControlTypePropertyId) == 0);
    CHECK(EventLog::count(EventLog::Call::Property, UIA_NamePropertyId) == 0);

    // None any more: HeadingLevel_None.
    EventLog::calls.clear();
    text.setAccessibleHeading(0);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_HeadingLevelPropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_HeadingLevelPropertyId))
        CHECK(c->number == doctest::Approx(80050.0));

    EventLog::calls.clear();
    more.setAccessibleRole(AccessRole::Link);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Property, UIA_ControlTypePropertyId) == 1);
    if (const auto* c = EventLog::last(EventLog::Call::Property, UIA_ControlTypePropertyId))
        CHECK(c->number == doctest::Approx(50005.0));
    CHECK(EventLog::count(EventLog::Call::Property, UIA_HeadingLevelPropertyId) == 0);
}

TEST_CASE("UIA: a dialog's title is an element only where the dialog is named otherwise") {
    Rig r;
    auto& dialog = r.win.overlay().add<Dialog>("Confirm");
    dialog.add<Button>("Yes");
    dialog.open();
    EventLog log;
    r.activate();
    const auto nameOf = [](IUnknown* node) {
        VARIANT v = prop(node, UIA_NamePropertyId);
        std::wstring out = bstrText(v);
        VariantClear(&v);
        return out;
    };
    auto root = r.root();
    REQUIRE(root);
    // The dialog comes after the canvas's contents: the root's last child.
    auto box = r.child(root.p, NavigateDirection_LastChild);
    REQUIRE(box);
    CHECK(nameOf(box.p) == L"Confirm");

    // Its name says the title: the button is the only child, from both ends.
    auto first = r.child(box.p);
    REQUIRE(first);
    CHECK(nameOf(first.p) == L"Yes");
    CHECK(r.child(first.p, NavigateDirection_PreviousSibling).p == nullptr);
    CHECK(nameOf(r.child(box.p, NavigateDirection_LastChild).p) == L"Yes");

    // A point on the title is the dialog's.
    const AccessNode* part = nullptr;
    const auto titleNode = [&] {
        part = nullptr;
        for (const WindowId w : r.ctx.accessibilityTree()->windows())
            if (const AccessNode* top = r.ctx.accessibilityTree()->root(w))
                for (const AccessNodeId& c : top->children)
                    if (const AccessNode* d = r.ctx.accessibilityTree()->node(c); d && d->info.role == AccessRole::Dialog)
                        part = r.ctx.accessibilityTree()->node(d->children.front());
        REQUIRE(part != nullptr);
        REQUIRE(part->info.role == AccessRole::Heading);
    };
    titleNode();
    const auto hitName = [&] {
        POINT at{static_cast<LONG>((part->rect.x + part->rect.w / 2) * r.win.dpiScale()),
                 static_cast<LONG>((part->rect.y + part->rect.h / 2) * r.win.dpiScale())};
        ClientToScreen(r.hwnd, &at);
        auto rootFrag = query<IRawElementProviderFragmentRoot>(root.p);
        REQUIRE(rootFrag);
        Ref<IRawElementProviderFragment> hit;
        CHECK(rootFrag->ElementProviderFromPoint(at.x, at.y, hit.put()) == S_OK);
        REQUIRE(hit);
        return nameOf(hit.p);
    };
    CHECK(hitName() == L"Confirm");

    // Another name: the title is an element, and the dialog's children changed.
    EventLog::calls.clear();
    dialog.setAccessibleName("Delete a file");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Structure, StructureChangeType_ChildrenInvalidated) == 1);
    for (const auto& c : EventLog::calls)
        if (c.kind == EventLog::Call::Structure) CHECK(c.runtimeIdLength == 2);  // the dialog, not the root
    auto title = r.child(box.p);
    REQUIRE(title);
    CHECK(nameOf(title.p) == L"Confirm");
    VARIANT level = prop(title.p, UIA_HeadingLevelPropertyId);
    CHECK(level.lVal == 80051);
    CHECK(nameOf(r.child(title.p, NavigateDirection_NextSibling).p) == L"Yes");
    titleNode();
    CHECK(hitName() == L"Confirm");
    CHECK(nameOf(box.p) == L"Delete a file");

    // The same name again: the element a client holds is gone.
    EventLog::calls.clear();
    dialog.setTitle("Delete a file");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Structure, StructureChangeType_ChildrenInvalidated) == 1);
    UiaRect rect{};
    CHECK(title->get_BoundingRectangle(&rect) == kNotAvailable);
    CHECK(nameOf(r.child(box.p).p) == L"Yes");
}

TEST_CASE("UIA: a fresh Platform posts no initial reader state") {
    ComApartment com;
    Context ctx;
    Platform platform(ctx);
    REQUIRE(platform.accessibility() != nullptr);
    EventLog log;
    EventLog::listening = false;
    BOOL spi = FALSE;
    SystemParametersInfoW(SPI_GETSCREENREADER, 0, &spi, 0);
    if (spi) {
        MESSAGE("SPI_GETSCREENREADER is on: the reader is posted");
        return;
    }
    // With SPI_GETSCREENREADER off (as under Wine and on CI) and no client: no reader "off" is
    // posted, so a reader state the host set stays (the first poll applies the settings only).
    ctx.setScreenReaderActive(true);
    platform.refresh();
    platform.poll();
    CHECK(ctx.screenReaderActive());
    // Nothing changed since: the next refresh posts nothing.
    platform.refresh();
    CHECK_FALSE(platform.poll());
    CHECK(ctx.screenReaderActive());
}

TEST_CASE("UIA: the screen reader setting turning off keeps a listening client's reader") {
    Rig r;
    r.canvas.add<Button>("OK");
    BOOL spi = FALSE;
    SystemParametersInfoW(SPI_GETSCREENREADER, 0, &spi, 0);
    if (spi) {
        MESSAGE("SPI_GETSCREENREADER is on: the setting cannot read as off");
        return;
    }
    EventLog log;
    r.activate();  // a client asked: the reader is on
    // The setting reads off, but a client still listens: the reader stays.
    SendMessageW(r.hwnd, WM_SETTINGCHANGE, SPI_SETSCREENREADER, 0);
    r.frame();
    CHECK(r.ctx.screenReaderActive());
    // No client listens any more: the next change of the setting turns it off.
    EventLog::listening = false;
    SendMessageW(r.hwnd, WM_SETTINGCHANGE, SPI_SETSCREENREADER, 0);
    r.frame();
    CHECK_FALSE(r.ctx.screenReaderActive());
}

TEST_CASE("UIA: the wake runs with no window lock held") {
    Rig r;
    r.canvas.add<Button>("OK");
    r.activate();
    auto button = r.child(r.root().p);
    REQUIRE(button);
    auto invoke = pattern<IInvokeProvider>(button.p, UIA_InvokePatternId);
    REQUIRE(invoke);
    // The wake asks the same window from another thread: it answers only if no provider holds the
    // window's mutex while the wake runs (setWake: never under a lock).
    std::atomic<bool> answered{false};
    bool lockFree = false;
    int wakes = 0;
    std::thread probe;
    IRawElementProviderFragment* frag = button.p;
    r.platform.setWake([&] {
        ++wakes;
        if (probe.joinable()) return;
        probe = std::thread([&answered, frag] {
            UiaRect rect{};
            frag->get_BoundingRectangle(&rect);
            answered.store(true);
        });
        // A counted bound (600 turns of 50 ms), not a deadline: a slow machine only waits longer.
        for (int i = 0; i < 600 && !answered.load(); ++i) Sleep(50);
        lockFree = answered.load();
    });
    CHECK(invoke->Invoke() == S_OK);
    if (probe.joinable()) probe.join();
    CHECK(wakes == 1);
    CHECK(lockFree);
    r.platform.setWake({});
    r.frame();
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

TEST_CASE("UIA text: document, selection and units over non-ASCII") {
    Rig r;
    auto& field = r.canvas.add<TextField>(kWide);
    field.setSelection(7, 7);
    r.activate();

    auto node = r.child(r.root().p);
    REQUIRE(node);
    auto text = pattern<ITextProvider>(node.p, UIA_TextPatternId);
    REQUIRE(text);
    SupportedTextSelection sts = SupportedTextSelection_None;
    CHECK(text->get_SupportedTextSelection(&sts) == S_OK);
    CHECK(sts == SupportedTextSelection_Single);

    SAFEARRAY* sel = nullptr;
    REQUIRE(text->GetSelection(&sel) == S_OK);
    auto caret = firstRange(sel);
    REQUIRE(caret);
    CHECK(rangeText(caret.p).empty());

    auto ch = cloneOf(caret.p);
    CHECK(ch->ExpandToEnclosingUnit(TextUnit_Character) == S_OK);
    CHECK(rangeText(ch.p) == L"b");
    auto word = cloneOf(caret.p);
    CHECK(word->ExpandToEnclosingUnit(TextUnit_Word) == S_OK);
    CHECK(rangeText(word.p) == L"a\u00e9\U0001F600b ");
    BOOL same = TRUE;
    CHECK(word->Compare(ch.p, &same) == S_OK);
    CHECK_FALSE(same);

    Ref<ITextRangeProvider> doc;
    REQUIRE(text->get_DocumentRange(doc.put()) == S_OK);
    REQUIRE(doc);
    CHECK(rangeText(doc.p) == L"a\u00e9\U0001F600b wide");
    CHECK(rangeText(doc.p, 3) == L"a\u00e9\xD83D");  // maxLength counts UTF-16 units
    SAFEARRAY* visible = nullptr;
    REQUIRE(text->GetVisibleRanges(&visible) == S_OK);
    auto vis = firstRange(visible);
    REQUIRE(vis);
    CHECK(vis->Compare(doc.p, &same) == S_OK);
    CHECK(same);

    int moved = 0;
    CHECK(caret->Move(TextUnit_Character, -1, &moved) == S_OK);
    CHECK(moved == -1);
    CHECK(rangeText(caret.p).empty());  // a degenerate range stays degenerate
    CHECK(caret->ExpandToEnclosingUnit(TextUnit_Character) == S_OK);
    CHECK(rangeText(caret.p) == L"\U0001F600");

    // Endpoints: the emoji's start against the document's.
    int order = 0;
    CHECK(caret->CompareEndpoints(TextPatternRangeEndpoint_Start, doc.p, TextPatternRangeEndpoint_Start, &order) ==
          S_OK);
    CHECK(order > 0);
    CHECK(caret->MoveEndpointByRange(TextPatternRangeEndpoint_Start, doc.p, TextPatternRangeEndpoint_Start) == S_OK);
    CHECK(rangeText(caret.p) == L"a\u00e9\U0001F600");
    CHECK(caret->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Document, 1, &moved) == S_OK);
    CHECK(moved == 1);
    CHECK(rangeText(caret.p) == L"a\u00e9\U0001F600b wide");

    // Moving End back past Start drags Start along: degenerate at the new End.
    auto cross = cloneOf(doc.p);
    CHECK(cross->MoveEndpointByUnit(TextPatternRangeEndpoint_Start, TextUnit_Character, 5, &moved) == S_OK);
    CHECK(moved == 5);  // code points: a, e-acute, the emoji, b, the space
    CHECK(rangeText(cross.p) == L"wide");
    CHECK(cross->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Character, -6, &moved) == S_OK);
    CHECK(moved == -6);
    CHECK(rangeText(cross.p).empty());
    CHECK(cross->ExpandToEnclosingUnit(TextUnit_Character) == S_OK);
    CHECK(rangeText(cross.p) == L"b");  // byte 7
    BSTR none = nullptr;
    CHECK(doc->GetText(-2, &none) == E_INVALIDARG);
    CHECK(none == nullptr);

    Ref<IRawElementProviderSimple> enclosing;
    CHECK(doc->GetEnclosingElement(enclosing.put()) == S_OK);
    CHECK(enclosing);
    SAFEARRAY* kids = nullptr;
    CHECK(doc->GetChildren(&kids) == S_OK);
    REQUIRE(kids != nullptr);
    LONG lo = 0, hi = 0;
    SafeArrayGetLBound(kids, 1, &lo);
    SafeArrayGetUBound(kids, 1, &hi);
    CHECK(hi < lo);
    SafeArrayDestroy(kids);
    CHECK(doc->AddToSelection() == E_NOTIMPL);

    // Gone with its node.
    field.remove(Transition::Immediate);
    r.frame();
    r.frame();
    CHECK(doc->GetText(-1, nullptr) == E_POINTER);
    BSTR b = nullptr;
    CHECK(doc->GetText(-1, &b) == kNotAvailable);
}

TEST_CASE("UIA text: Select posts a SetSelection in bytes") {
    Rig r;
    auto& field = r.canvas.add<TextField>(kWide);
    field.setSelection(7, 7);
    r.activate();

    auto node = r.child(r.root().p);
    REQUIRE(node);
    auto text = pattern<ITextProvider>(node.p, UIA_TextPatternId);
    REQUIRE(text);
    SAFEARRAY* sel = nullptr;
    REQUIRE(text->GetSelection(&sel) == S_OK);
    auto range = firstRange(sel);
    REQUIRE(range);
    int moved = 0;
    CHECK(range->Move(TextUnit_Word, 1, &moved) == S_OK);
    CHECK(moved == 1);
    CHECK(range->ExpandToEnclosingUnit(TextUnit_Word) == S_OK);
    REQUIRE(rangeText(range.p) == L"wide");
    CHECK(range->Select() == S_OK);
    r.frame();
    CHECK(field.anchor() == 9);
    CHECK(field.caret() == 13);
}

TEST_CASE("UIA text: text and selection change events") {
    Rig r;
    auto& field = r.canvas.add<TextField>(kWide);
    field.setSelection(7, 7);
    auto& logField = at(r.canvas.add<Probe>("Log", AccessLive::Off), 0, 40);
    logField.accessRole = AccessRole::TextField;
    logField.readOnly = true;
    logField.set("one");
    EventLog events;
    r.activate();

    EventLog::calls.clear();
    field.setSelection(9, 13);
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_Text_TextSelectionChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_Text_TextChangedEventId) == 0);

    EventLog::calls.clear();
    logField.set("two");
    r.frame();
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_Text_TextChangedEventId) == 1);
    CHECK(EventLog::count(EventLog::Call::Automation, UIA_Text_TextSelectionChangedEventId) == 0);
}

namespace {

bool underWine() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

// What the client thread got to: 0 running, 1 done, 2 failed (`step` says where).
struct ClientState {
    std::atomic<int> result{0};
    std::string step;  // written before result is stored
};

std::string withHr(const char* step, HRESULT hr) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08lX", static_cast<unsigned long>(hr));
    return std::string(step) + " (0x" + buf + ")";
}

// The first child of `parent` named "OK" (FindFirst with a Name property condition). S_OK with
// `found` null: none (yet).
HRESULT findOk(IUIAutomation* automation, IUIAutomationElement* parent, Ref<IUIAutomationElement>& found) {
    VARIANT name;
    VariantInit(&name);
    name.vt = VT_BSTR;
    name.bstrVal = SysAllocString(L"OK");
    Ref<IUIAutomationCondition> named;
    const HRESULT hr = automation->CreatePropertyCondition(UIA_NamePropertyId, name, named.put());
    VariantClear(&name);
    if (FAILED(hr)) return hr;
    return parent->FindFirst(TreeScope_Children, named.p, found.put());
}

// Narrator's part, on its own MTA thread: the window's element, its child named "OK", invoked.
// Ends with state.result 1 (done) or 2 (failed at state.step).
void runClient(HWND hwnd, ClientState& state) {
    if (const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED); FAILED(init)) {
        state.step = withHr("CoInitializeEx", init);
        state.result.store(2);
        return;
    }
    bool done = false;
    {
        Ref<IUIAutomation> automation;
        Ref<IUIAutomationElement> window;
        Ref<IUIAutomationElement> button;
        Ref<IUIAutomationInvokePattern> invoke;
        CONTROLTYPEID type = 0;
        HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                                      reinterpret_cast<void**>(automation.put()));
        if (FAILED(hr) || !automation) {
            state.step = withHr("CoCreateInstance(CUIAutomation)", hr);
        } else if (FAILED(hr = automation->ElementFromHandle(hwnd, window.put())) || !window) {
            state.step = withHr("ElementFromHandle", hr);
        } else {
            // The first query answers with the root only: the tree follows at the host's next flush.
            for (int i = 0; i < 200 && SUCCEEDED(hr) && !button; ++i) {
                hr = findOk(automation.p, window.p, button);
                if (SUCCEEDED(hr) && !button) Sleep(50);
            }
            if (!button)
                state.step = withHr("find the child named OK", hr);
            else if (FAILED(hr = button->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId)
                state.step = withHr("CurrentControlType", hr);
            else if (FAILED(hr = button->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
                                                             reinterpret_cast<void**>(invoke.put()))) ||
                     !invoke)
                state.step = withHr("GetCurrentPatternAs(Invoke)", hr);
            else if (FAILED(hr = invoke->Invoke()))
                state.step = withHr("Invoke", hr);
            else
                done = true;
        }
    }
    CoUninitialize();
    state.result.store(done ? 1 : 2);
}

}  // namespace

TEST_CASE("UIA client: Narrator's view of a dialog") {
    if (underWine()) {
        // Wine 11's UIA client returns E_NOTIMPL for CreatePropertyCondition (and for its tree
        // walkers), so it cannot find the button.
        MESSAGE("skipped under Wine: its UI Automation client has no property conditions");
        return;
    }
    Rig r;
    auto& ok = r.canvas.add<Button>("OK");
    int clicks = 0;
    ok.clicked.connect([&] { ++clicks; });
    r.canvas.add<Button>("Cancel");
    r.frame();

    auto state = std::make_shared<ClientState>();
    std::thread client([hwnd = r.hwnd, state] { runClient(hwnd, *state); });
    // One host loop turn: messages (UIA's calls into the window's thread), then a poll, an update
    // and a render (which apply a posted Invoke).
    auto pump = [&r] {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        r.frame();
    };
    // Bounded by time, not turns (UIA's message traffic can make turns short): 30 s for the action.
    const ULONGLONG start = GetTickCount64();
    bool acted = false;
    while (GetTickCount64() - start < 30000) {
        pump();
        const int result = state->result.load();
        acted = result == 1 && clicks == 1;
        if (acted || result == 2) break;
    }
    // The client may still be inside a call into this thread: keep pumping (30 s more) until it is
    // done, so it can be joined.
    const ULONGLONG grace = GetTickCount64();
    while (state->result.load() == 0 && GetTickCount64() - grace < 30000) pump();
    if (state->result.load() == 0) {
        client.detach();  // stuck: the state is shared, so it may finish later safely
        FAIL("the UIA client thread did not finish");
    }
    client.join();
    INFO("client step: " << state->step);
    CHECK(state->result.load() == 1);
    CHECK(clicks == 1);
    CHECK(acted);
}

#endif  // _WIN32
