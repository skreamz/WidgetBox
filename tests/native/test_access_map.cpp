// The pure accessibility mappings of widgetbox::native (access_map.cpp).
#include <doctest/doctest.h>

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include <widgetbox/accessibility.hpp>

#include "access_map.hpp"

using namespace wb;
namespace nd = wb::native::detail;

namespace {

constexpr int kRoleCount = static_cast<int>(AccessRole::Tooltip) + 1;
constexpr int kActionCount = static_cast<int>(AccessAction::Dismiss) + 1;

AccessActions only(AccessAction a) {
    AccessActions s;
    s.add(a);
    return s;
}

}  // namespace

TEST_CASE("every AccessRole has an Android class") {
    for (int i = 0; i < kRoleCount; ++i) {
        const auto r = static_cast<AccessRole>(i);
        CAPTURE(accessRoleName(r));
        const std::string_view c = nd::androidClassName(r);
        CHECK((c.starts_with("android.widget.") || c.starts_with("android.view.")));
    }
    using R = AccessRole;
    const struct {
        R role;
        std::string_view cls;
    } table[] = {
        {R::Button, "android.widget.Button"},      {R::Checkbox, "android.widget.CheckBox"},
        {R::Radio, "android.widget.RadioButton"},  {R::Slider, "android.widget.SeekBar"},
        {R::SpinButton, "android.widget.EditText"}, {R::TextField, "android.widget.EditText"},
        {R::TextArea, "android.widget.EditText"},  {R::ProgressBar, "android.widget.ProgressBar"},
        {R::ComboBox, "android.widget.Spinner"},   {R::List, "android.widget.ListView"},
        {R::Tree, "android.widget.ListView"},      {R::Grid, "android.widget.GridView"},
        {R::Table, "android.widget.GridView"},     {R::Image, "android.widget.ImageView"},
        {R::ScrollArea, "android.widget.ScrollView"}, {R::Text, "android.widget.TextView"},
        {R::Status, "android.widget.TextView"},    {R::Alert, "android.widget.TextView"},
        {R::Tooltip, "android.widget.TextView"},   {R::TabList, "android.widget.TabWidget"},
        {R::Group, "android.view.ViewGroup"},      {R::Dialog, "android.view.ViewGroup"},
        {R::Window, "android.view.ViewGroup"},     {R::Toolbar, "android.view.ViewGroup"},
        {R::Menu, "android.view.ViewGroup"},       {R::MenuBar, "android.view.ViewGroup"},
        {R::TabPanel, "android.view.ViewGroup"},   {R::Generic, "android.view.View"},
        {R::ListItem, "android.view.View"},        {R::TreeItem, "android.view.View"},
        {R::Row, "android.view.View"},             {R::Cell, "android.view.View"},
        {R::ColumnHeader, "android.view.View"},    {R::Tab, "android.view.View"},
        {R::MenuItem, "android.view.View"},        {R::Separator, "android.view.View"},
        {R::Splitter, "android.view.View"},
    };
    CHECK(std::size(table) == static_cast<std::size_t>(kRoleCount));
    for (const auto& e : table) {
        CAPTURE(accessRoleName(e.role));
        CHECK(nd::androidClassName(e.role) == e.cls);
    }
}

TEST_CASE("android actions round-trip") {
    namespace aa = nd::android_action;
    using A = AccessAction;
    const struct {
        A action;
        std::uint32_t bit;
    } table[] = {
        {A::Activate, aa::kClick},           {A::ShowMenu, aa::kLongClick},
        {A::Focus, aa::kFocus},              {A::Increment, aa::kScrollForward},
        {A::ScrollForward, aa::kScrollForward}, {A::Decrement, aa::kScrollBackward},
        {A::ScrollBackward, aa::kScrollBackward}, {A::Expand, aa::kExpand},
        {A::Collapse, aa::kCollapse},        {A::Dismiss, aa::kDismiss},
        {A::SetText, aa::kSetText},          {A::SetSelection, aa::kSetSelection},
    };
    CHECK(std::size(table) == static_cast<std::size_t>(kActionCount));
    for (const auto& e : table) {
        CAPTURE(static_cast<int>(e.action));
        const AccessActions has = only(e.action);
        CHECK(nd::androidActions(has) == e.bit);
        CHECK(nd::fromAndroidAction(static_cast<int>(e.bit), has) == e.action);
    }
    // Every action at once: the union of the bits.
    AccessActions all;
    for (int i = 0; i < kActionCount; ++i) all.add(static_cast<A>(i));
    CHECK(nd::androidActions(all) == (aa::kClick | aa::kLongClick | aa::kFocus | aa::kScrollForward |
                                      aa::kScrollBackward | aa::kExpand | aa::kCollapse | aa::kDismiss |
                                      aa::kSetText | aa::kSetSelection));
    CHECK(nd::androidActions(AccessActions{}) == 0);
    // Without the node: a scroll is a scroll.
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kScrollForward)) == A::ScrollForward);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kScrollBackward)) == A::ScrollBackward);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kClick)) == A::Activate);
    // A node with both scrolls and steps scrolls.
    AccessActions both = only(A::Increment);
    both.add(A::ScrollForward);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kScrollForward), both) == A::ScrollForward);
    // Handled by the provider itself, or with no AccessAction.
    CHECK_FALSE(nd::fromAndroidAction(static_cast<int>(aa::kAccessibilityFocus)));
    CHECK_FALSE(nd::fromAndroidAction(static_cast<int>(aa::kClearAccessibilityFocus)));
    CHECK_FALSE(nd::fromAndroidAction(0x4000));  // ACTION_COPY
    CHECK_FALSE(nd::fromAndroidAction(0));
    CHECK_FALSE(nd::fromAndroidAction(-1));
}

TEST_CASE("iOS traits for a button, a slider, a disabled checkbox and a selected tab") {
    AccessInfo button;
    button.role = AccessRole::Button;
    button.actions.add(AccessAction::Activate);
    nd::IosTraits want;
    want.button = true;
    CHECK(nd::iosTraits(button) == want);

    AccessInfo slider;
    slider.role = AccessRole::Slider;
    slider.actions.add(AccessAction::Increment);
    slider.actions.add(AccessAction::Decrement);
    want = {};
    want.adjustable = true;
    CHECK(nd::iosTraits(slider) == want);

    AccessInfo box;
    box.role = AccessRole::Checkbox;
    box.states.disabled = true;
    box.states.checkable = true;
    box.states.checked = true;
    want = {};
    want.button = true;
    want.notEnabled = true;
    want.selected = true;
    CHECK(nd::iosTraits(box) == want);
    box.states.checked = false;
    want.selected = false;
    CHECK(nd::iosTraits(box) == want);

    AccessInfo tab;
    tab.role = AccessRole::Tab;
    tab.states.selectable = true;
    tab.states.selected = true;
    want = {};
    want.button = true;
    want.selected = true;
    CHECK(nd::iosTraits(tab) == want);

    AccessInfo other;
    other.role = AccessRole::TabList;
    CHECK(nd::iosTraits(other).tabBar);
    other.role = AccessRole::Text;
    CHECK(nd::iosTraits(other).staticText);
    other.role = AccessRole::Image;
    CHECK(nd::iosTraits(other).image);
    other.role = AccessRole::ProgressBar;
    CHECK(nd::iosTraits(other).updatesFrequently);
    other.role = AccessRole::ColumnHeader;
    CHECK(nd::iosTraits(other).header);
    other.role = AccessRole::Generic;
    CHECK(nd::iosTraits(other) == nd::IosTraits{});
}

TEST_CASE("ids are stable, positive and not reused while live") {
    nd::AccessIdMap m;
    const AccessNodeId a{7, 0}, b{7, 3}, c{9, 0};
    const int ia = m.idFor(a);
    const int ib = m.idFor(b);
    CHECK(ia > 0);
    CHECK(ib > 0);
    CHECK(ia != ib);
    CHECK(m.idFor(a) == ia);
    CHECK(m.find(a) == ia);
    CHECK_FALSE(m.find(c));
    CHECK(m.nodeFor(ib) == b);
    CHECK_FALSE(m.nodeFor(0));
    CHECK_FALSE(m.nodeFor(-1));

    // Forgotten: its id is not handed out again while others are live, and a returning node
    // gets a new one.
    m.forget(a);
    CHECK_FALSE(m.nodeFor(ia));
    const int ic = m.idFor(c);
    CHECK(ic != ia);
    CHECK(ic != ib);
    const int ia2 = m.idFor(a);
    CHECK(ia2 != ia);
    CHECK(ia2 != ib);
    CHECK(ia2 != ic);

    // A pass forgets the nodes it did not see.
    m.beginPass();
    CHECK(m.idFor(b) == ib);
    m.endPass();
    CHECK(m.size() == 1);
    CHECK(m.nodeFor(ib) == b);
    CHECK_FALSE(m.find(a));
    CHECK_FALSE(m.find(c));

    // Many nodes: all ids distinct and positive.
    std::set<int> seen{ib};
    for (std::uint64_t w = 100; w < 1100; ++w) {
        const int id = m.idFor({w, 0});
        CHECK(id > 0);
        CHECK(seen.insert(id).second);
    }
}

TEST_CASE("ids wrap at INT_MAX and skip live ones") {
    nd::AccessIdMap m;
    const AccessNodeId one{1, 0}, two{2, 0}, three{3, 0}, four{4, 0};
    CHECK(m.idFor(one) == 1);
    CHECK(m.idFor(two) == 2);
    m.setNextForTesting(std::numeric_limits<int>::max());
    CHECK(m.idFor(three) == std::numeric_limits<int>::max());
    // Wrapped: 1 and 2 are live, so the next free one.
    CHECK(m.idFor(four) == 3);
    m.forget(one);
    m.setNextForTesting(std::numeric_limits<int>::max());
    // INT_MAX is live (three): wrap to 1, now free.
    CHECK(m.idFor({5, 0}) == 1);
    CHECK(m.nodeFor(2) == two);
}

TEST_CASE("UTF-16 offsets of UTF-8 byte offsets, and back") {
    // "a" (1 byte), U+00E9 (2 bytes), U+20AC (3 bytes), U+1F600 (4 bytes, a surrogate pair), "b".
    const std::string s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80" "b";
    REQUIRE(s.size() == 11);
    const int bytes[] = {0, 1, 3, 6, 10, 11};
    const int units[] = {0, 1, 2, 3, 5, 6};
    for (std::size_t i = 0; i < std::size(bytes); ++i) {
        CAPTURE(i);
        CHECK(nd::utf16Offset(s, bytes[i]) == units[i]);
        CHECK(nd::utf8Offset(s, units[i]) == bytes[i]);
    }
    // Inside a code point: its start.
    CHECK(nd::utf16Offset(s, 2) == 1);
    CHECK(nd::utf16Offset(s, 5) == 2);
    CHECK(nd::utf16Offset(s, 8) == 3);
    // Inside the surrogate pair: the code point's first byte.
    CHECK(nd::utf8Offset(s, 4) == 6);
    // Clamped, and negative is none.
    CHECK(nd::utf16Offset(s, 99) == 6);
    CHECK(nd::utf8Offset(s, 99) == 11);
    CHECK(nd::utf16Offset(s, -1) == -1);
    CHECK(nd::utf8Offset(s, -1) == -1);
    CHECK(nd::utf16Offset("", 0) == 0);
    CHECK(nd::utf8Offset("", 3) == 0);
    // Invalid bytes are one unit each: a stray continuation byte, and a truncated sequence.
    const std::string bad = "x\x80y\xE2\x82";
    CHECK(nd::utf16Offset(bad, 1) == 1);
    CHECK(nd::utf16Offset(bad, 2) == 2);
    CHECK(nd::utf16Offset(bad, 3) == 3);
    CHECK(nd::utf16Offset(bad, 5) == 5);
    CHECK(nd::utf8Offset(bad, 4) == 4);
    // An anchor after the caret converts each end on its own.
    CHECK(nd::utf16Offset(s, 10) > nd::utf16Offset(s, 1));
}

TEST_CASE("UTF-16 text of UTF-8, and back") {
    // "a" U+00E9 U+20AC U+1F600 "b".
    const std::string s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80" "b";
    CHECK(nd::utf16Of(s) == u"a\u00E9\u20AC\U0001F600b");
    CHECK(nd::utf8Of(nd::utf16Of(s)) == s);
    CHECK(nd::utf16Of("").empty());
    CHECK(nd::utf8Of(u"").empty());
    // An embedded NUL stays one unit (NewString, unlike Modified UTF-8, needs no special form).
    CHECK(nd::utf16Of(std::string_view("x\0y", 3)) == std::u16string(u"x\0y", 3));
    // Invalid bytes are one U+FFFD each: a stray continuation byte, a truncated sequence, an
    // overlong form, a surrogate, a code point past U+10FFFF and a byte that never starts one.
    const std::string bad[] = {"x\x80y", "\xE2\x82", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80",
                               "\xFF", "ok\xF0\x9F\x98"};
    for (const std::string& b : bad) {
        CAPTURE(b);
        const std::u16string u = nd::utf16Of(b);
        CHECK(u.size() == static_cast<std::size_t>(nd::utf16Offset(b, static_cast<int>(b.size()))));
        CHECK(u.find(u'\uFFFD') != std::u16string::npos);
    }
    CHECK(nd::utf16Of("x\x80y") == u"x\uFFFDy");
    CHECK(nd::utf16Of("\xE2\x82") == u"\uFFFD\uFFFD");
    for (const std::string& ok : {s, std::string("plain"), std::string()})
        CHECK(nd::utf16Of(ok).size() == static_cast<std::size_t>(nd::utf16Offset(ok, static_cast<int>(ok.size()))));
    // A lone surrogate from Java becomes U+FFFD; a pair becomes its code point.
    CHECK(nd::utf8Of(std::u16string(1, char16_t{0xD83D})) == "\xEF\xBF\xBD");
    CHECK(nd::utf8Of(std::u16string{char16_t{0xDE00}, u'a'}) == "\xEF\xBF\xBD" "a");
    CHECK(nd::utf8Of(std::u16string{char16_t{0xD83D}, char16_t{0xDE00}}) == "\xF0\x9F\x98\x80");
}

TEST_CASE("a non-finite range becomes float-safe") {
    constexpr double inf = std::numeric_limits<double>::infinity();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    // An unbounded NumberField.
    AccessRange r = nd::floatSafeRange({-inf, inf, 3, 1});
    CHECK(r.min == -static_cast<double>(FLT_MAX));
    CHECK(r.max == static_cast<double>(FLT_MAX));
    CHECK(r.now == 3);
    CHECK(r.step == 1);
    // Beyond float.
    r = nd::floatSafeRange({-1e300, 1e300, 1e300, 1e300});
    CHECK(r.min == -static_cast<double>(FLT_MAX));
    CHECK(r.max == static_cast<double>(FLT_MAX));
    CHECK(r.now == static_cast<double>(FLT_MAX));
    CHECK(r.step == static_cast<double>(FLT_MAX));
    // NaN everywhere.
    r = nd::floatSafeRange({nan, nan, nan, nan});
    CHECK(r.min == -static_cast<double>(FLT_MAX));
    CHECK(r.max == static_cast<double>(FLT_MAX));
    CHECK(r.now == r.min);
    CHECK(r.step == 0);
    // Out of order, a value outside, a negative step.
    r = nd::floatSafeRange({10, 0, 20, -1});
    CHECK(r.min == 10);
    CHECK(r.max == 10);
    CHECK(r.now == 10);
    CHECK(r.step == 0);
    // An ordinary range is unchanged.
    CHECK(nd::floatSafeRange({0, 100, 25, 5}) == AccessRange{0, 100, 25, 5});
    for (double v : {r.min, r.max, r.now, r.step}) CHECK(std::isfinite(static_cast<float>(v)));
}
