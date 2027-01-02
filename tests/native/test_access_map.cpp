// The pure accessibility mappings of widgetbox::native (access_map.cpp).
#include <doctest/doctest.h>

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/widgets.hpp>

#include "access_map.hpp"
#include "marked_strings.hpp"

using namespace wb;
namespace nd = wb::native::detail;

namespace {

const Strings kEnglish;

constexpr int kRoleCount = static_cast<int>(AccessRole::Link) + 1;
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
        {R::Splitter, "android.view.View"},       {R::Switch, "android.widget.Switch"},
        {R::Heading, "android.widget.TextView"},   {R::Link, "android.widget.TextView"},
    };
    CHECK(std::size(table) == static_cast<std::size_t>(kRoleCount));
    for (const auto& e : table) {
        CAPTURE(accessRoleName(e.role));
        CHECK(nd::androidClassName(e.role) == e.cls);
    }
}

TEST_CASE("a checkable Button's Android class is ToggleButton") {
    wb::AccessInfo info;
    info.role = AccessRole::Button;
    CHECK(nd::androidClassName(info) == "android.widget.Button");
    info.states.checkable = true;
    CHECK(nd::androidClassName(info) == "android.widget.ToggleButton");
    info.role = AccessRole::Checkbox;
    CHECK(nd::androidClassName(info) == "android.widget.CheckBox");
    // A Switch is Android's Switch, not a ToggleButton (Switch.getAccessibilityClassName).
    info.role = AccessRole::Switch;
    CHECK(nd::androidClassName(info) == "android.widget.Switch");
}

TEST_CASE("iOS traits for a Switch: a button with the toggle trait, selected while on") {
    AccessInfo sw;
    sw.role = AccessRole::Switch;
    sw.actions.add(AccessAction::Activate);
    sw.states.checkable = true;
    nd::IosTraits want;
    want.button = true;
    want.toggleButton = true;
    CHECK(nd::iosTraits(sw) == want);
    sw.states.checked = true;
    want.selected = true;
    CHECK(nd::iosTraits(sw) == want);
    // Only a Switch has the toggle trait.
    sw.role = AccessRole::Checkbox;
    CHECK_FALSE(nd::iosTraits(sw).toggleButton);
    sw.role = AccessRole::Button;
    CHECK_FALSE(nd::iosTraits(sw).toggleButton);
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
    // A click on a node that can only be focused (a text field) focuses it, as iOS's activate
    // does; with Activate it activates; with neither it stays Activate (refused by the request).
    AccessActions field = only(A::Focus);
    field.add(A::SetText);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kClick), field) == A::Focus);
    field.add(A::Activate);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kClick), field) == A::Activate);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kClick), only(A::SetText)) == A::Activate);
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

TEST_CASE("iOS traits of a heading and a link") {
    AccessInfo info;
    info.role = AccessRole::Heading;
    info.level = 2;
    nd::IosTraits want;
    want.header = true;
    CHECK(nd::iosTraits(info) == want);
    info.role = AccessRole::Link;
    info.actions.add(AccessAction::Activate);
    want = {};
    want.link = true;
    CHECK(nd::iosTraits(info) == want);
}

TEST_CASE("only a link has an Android role description, in the app's language") {
    const Strings marked = markedStrings();
    for (int i = 0; i < kRoleCount; ++i) {
        AccessInfo info;
        info.role = static_cast<AccessRole>(i);
        CAPTURE(accessRoleName(info.role));
        const bool link = info.role == AccessRole::Link;
        CHECK(nd::androidRoleDescription(info, kEnglish) == (link ? "link" : ""));
        CHECK(nd::androidRoleDescription(info, marked) == (link ? "<link>" : ""));
    }
}

TEST_CASE("only a heading has a heading level, from 1 to 9") {
    for (int i = 0; i < kRoleCount; ++i) {
        AccessInfo info;
        info.role = static_cast<AccessRole>(i);
        info.level = 2;
        CAPTURE(accessRoleName(info.role));
        CHECK(nd::headingLevel(info) == (info.role == AccessRole::Heading ? 2 : 0));
    }
    AccessInfo h;
    h.role = AccessRole::Heading;
    CHECK(nd::headingLevel(h) == 0);  // without one
    h.level = 0;
    CHECK(nd::headingLevel(h) == 0);
    h.level = 9;
    CHECK(nd::headingLevel(h) == 9);
    h.level = 40;  // a widget's own description
    CHECK(nd::headingLevel(h) == 9);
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

TEST_CASE("iOS hint text is the description, with \", invalid\" for an invalid node") {
    AccessInfo info;
    CHECK(nd::iosHintText(info, kEnglish).empty());
    info.description = "Not a date";
    CHECK(nd::iosHintText(info, kEnglish) == "Not a date");
    info.states.invalid = true;
    CHECK(nd::iosHintText(info, kEnglish) == "Not a date, invalid");
    info.description.clear();
    CHECK(nd::iosHintText(info, kEnglish) == "invalid");
}

TEST_CASE("the spoken description ends with the max length") {
    const Strings marked = markedStrings();
    AccessInfo info;
    info.role = AccessRole::TextField;
    CHECK(nd::descriptionText(info, kEnglish).empty());
    info.description = "Your nickname";
    CHECK(nd::descriptionText(info, kEnglish) == "Your nickname");
    CHECK(nd::descriptionText(info, marked) == "Your nickname");

    info.maxLength = 12;
    CHECK(nd::descriptionText(info, kEnglish) == "Your nickname, At most 12 characters");
    CHECK(nd::iosHintText(info, kEnglish) == "Your nickname, At most 12 characters");
    CHECK(nd::descriptionText(info, marked) == "<Your nickname, <At most 12 characters>>");
    info.description.clear();
    CHECK(nd::descriptionText(info, kEnglish) == "At most 12 characters");
    CHECK(nd::iosHintText(info, kEnglish) == "At most 12 characters");
    CHECK(nd::descriptionText(info, marked) == "<At most 12 characters>");
    info.maxLength = 1;
    CHECK(nd::descriptionText(info, kEnglish) == "At most 1 character");

    // After an invalid reason. Only iOS has no state for an invalid value, and says so in words.
    info.maxLength = 12;
    info.states.invalid = true;
    CHECK(nd::descriptionText(info, kEnglish) == "At most 12 characters");
    CHECK(nd::iosHintText(info, kEnglish) == "invalid, At most 12 characters");
    info.description = "Already taken";
    CHECK(nd::descriptionText(info, kEnglish) == "Already taken, At most 12 characters");
    CHECK(nd::iosHintText(info, kEnglish) == "Already taken, invalid, At most 12 characters");

    // Android has a field for it: its hint does not say it too.
    CHECK(nd::androidHintText(info, kEnglish) == "Already taken");
}

TEST_CASE("iOS value text falls back to a range's percentage") {
    constexpr double inf = std::numeric_limits<double>::infinity();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    AccessInfo info;
    CHECK(nd::iosValueText(info, kEnglish).empty());  // no value, no range
    info.range = AccessRange{0, 200, 50, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "25%");
    info.range = AccessRange{-10, 10, 10, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "100%");
    info.range = AccessRange{0, 3, 1, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "33%");  // rounded
    info.range = AccessRange{5, 5, 5, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "0%");  // an empty range
    // Non-finite ranges are made float-safe first.
    info.range = AccessRange{-inf, inf, 0, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "50%");
    info.range = AccessRange{nan, nan, nan, nan};
    CHECK(nd::iosValueText(info, kEnglish) == "0%");
    info.range = AccessRange{0, 100, inf, 0};
    CHECK(nd::iosValueText(info, kEnglish) == "100%");
    info.range = AccessRange{10, 0, 20, 0};  // out of order: min == max
    CHECK(nd::iosValueText(info, kEnglish) == "0%");
    // A value text wins over the range.
    info.value = "Seven of ten";
    CHECK(nd::iosValueText(info, kEnglish) == "Seven of ten");
}

// ---- iOS (access_ios.mm's pure half) ----

namespace {

// A hand-made window tree for the iOS helpers: nodes by id, looked up as AccessTree::node does.
struct FakeTree {
    std::map<AccessNodeId, AccessNode> nodes;
    AccessNode& add(AccessNodeId id, AccessNodeId parent, AccessRole role, std::string name = {}) {
        AccessNode& n = nodes[id];
        n.id = id;
        n.parent = parent;
        n.info.role = role;
        n.info.name = std::move(name);
        if (parent != AccessNodeId{}) nodes[parent].children.push_back(id);
        return n;
    }
    nd::AccessLookup lookup() const {
        return [this](AccessNodeId id) -> const AccessNode* {
            auto it = nodes.find(id);
            return it == nodes.end() ? nullptr : &it->second;
        };
    }
};

AccessNodeId nid(std::uint64_t widget, std::uint32_t part = 0) { return AccessNodeId{widget, part}; }

}  // namespace

TEST_CASE("the flattened iOS element order skips collapsed containers") {
    SUBCASE("a hand-made tree") {
        FakeTree t;
        const AccessNodeId root = nid(1);
        t.add(root, {}, AccessRole::Window, "Main");
        t.add(nid(2), root, AccessRole::Group);                      // a container: collapsed
        t.add(nid(3), nid(2), AccessRole::Button, "One");
        t.add(nid(4), nid(2), AccessRole::List, "Files");            // a container: collapsed
        t.add(nid(4, 1), nid(4), AccessRole::ListItem, "Row 0");     // a part: an element
        t.add(nid(5), nid(4, 1), AccessRole::Checkbox, "Done");      // a delegate widget in it
        t.add(nid(4, 2), nid(4), AccessRole::ListItem, "Row 1");
        t.add(nid(6), root, AccessRole::Table, "Grid");              // collapsed
        t.add(nid(6, 1), nid(6), AccessRole::Row, "Row");            // a row part with its cells
        t.add(nid(6, 2), nid(6, 1), AccessRole::Cell, "A");
        t.add(nid(6, 3), nid(6, 1), AccessRole::Cell, "B");
        t.add(nid(7), root, AccessRole::Group, "Empty");             // no children: an element
        t.add(nid(8), root, AccessRole::Slider, "Volume");
        t.add(nid(9), nid(8), AccessRole::Text, "50");               // a non-container's child
        t.add(nid(10), root, AccessRole::ScrollArea);                // collapsed
        t.add(nid(11), nid(10), AccessRole::Text, "Body");
        // A child the lookup cannot find is skipped with its subtree.
        t.nodes[root].children.push_back(nid(99));

        const std::vector<AccessNodeId> want = {nid(3),    nid(4, 1), nid(5), nid(4, 2), nid(6, 1), nid(6, 2),
                                                nid(6, 3), nid(7),    nid(8), nid(9),    nid(11)};
        CHECK(nd::iosElementOrder(t.nodes.at(root), t.lookup()) == want);
        CHECK(nd::iosIsCollapsedContainer(t.nodes.at(root)));
        CHECK(nd::iosIsCollapsedContainer(t.nodes.at(nid(4))));
        CHECK_FALSE(nd::iosIsCollapsedContainer(t.nodes.at(nid(4, 1))));  // a part
        CHECK_FALSE(nd::iosIsCollapsedContainer(t.nodes.at(nid(6, 1))));  // a row
        CHECK_FALSE(nd::iosIsCollapsedContainer(t.nodes.at(nid(7))));     // a leaf
        CHECK_FALSE(nd::iosIsCollapsedContainer(t.nodes.at(nid(8))));     // not a container role

        // A window with nothing in it: its root alone.
        FakeTree lone;
        lone.add(root, {}, AccessRole::Window, "Empty window");
        CHECK(nd::iosElementOrder(lone.nodes.at(root), lone.lookup()) == std::vector<AccessNodeId>{root});
    }
    SUBCASE("a window's tree") {
        Context ctx;
        Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
        auto& col = win.root().add<Canvas>();
        auto& title = col.add<Label>("Title");
        auto& tap = col.add<Button>("Tap");
        auto& slider = col.add<Slider>(0.0f, 100.0f, 50.0f);
        title.layout().offsets = {0, 0, 0, 0};
        tap.layout().offsets = {0, 30, 0, 0};
        slider.layout().offsets = {0, 60, 0, 0};
        struct Null : AccessibilityBridge {
            void accessibilityEvents(AccessTree&, std::span<const AccessEvent>) override {}
        } bridge;
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.update(0);
        ctx.render();
        AccessTree* tree = ctx.accessibilityTree();
        REQUIRE(tree != nullptr);
        const std::vector<AccessNodeId> order = nd::iosElementOrder(*tree, win.id());
        // The root (a Window with children) is collapsed; the three widgets are elements.
        const std::vector<AccessNodeId> want = {nid(title.serial()), nid(tap.serial()), nid(slider.serial())};
        CHECK(order == want);
        CHECK(nd::iosElementOrder(*tree, WindowId{}).empty());
        ctx.setAccessibilityBridge(nullptr);
    }
}

TEST_CASE("iOS actions: activate, scroll, escape and custom actions") {
    AccessActions a;
    CHECK_FALSE(nd::iosActivateAction(a));
    a.add(AccessAction::Focus);
    CHECK(nd::iosActivateAction(a) == AccessAction::Focus);  // a text field: Activate focuses it
    a.add(AccessAction::Activate);
    CHECK(nd::iosActivateAction(a) == AccessAction::Activate);

    namespace is = nd::ios_scroll;
    // Vertical directions name the way the scroll bar moves, horizontal ones the way the finger
    // moves: Down, Left and Next reveal what follows.
    CHECK(nd::iosScrollAction(is::kDown) == AccessAction::ScrollForward);
    CHECK(nd::iosScrollAction(is::kLeft) == AccessAction::ScrollForward);
    CHECK(nd::iosScrollAction(is::kNext) == AccessAction::ScrollForward);
    CHECK(nd::iosScrollAction(is::kUp) == AccessAction::ScrollBackward);
    CHECK(nd::iosScrollAction(is::kRight) == AccessAction::ScrollBackward);
    CHECK(nd::iosScrollAction(is::kPrevious) == AccessAction::ScrollBackward);
    CHECK_FALSE(nd::iosScrollAction(0));
    CHECK_FALSE(nd::iosScrollAction(7));
    // An area that goes on to the left: the sideways swipes change places, the others do not.
    CHECK(nd::iosScrollAction(is::kLeft, true) == AccessAction::ScrollBackward);
    CHECK(nd::iosScrollAction(is::kRight, true) == AccessAction::ScrollForward);
    for (const int d : {0, is::kUp, is::kDown, is::kNext, is::kPrevious, 7})
        CHECK(nd::iosScrollAction(d, true) == nd::iosScrollAction(d));

    // Scroll and Dismiss go to the element or its nearest ancestor that has the action.
    FakeTree t;
    t.add(nid(1), {}, AccessRole::Window, "Main");
    AccessNode& dialog = t.add(nid(2), nid(1), AccessRole::Dialog, "Ask");
    dialog.info.actions.add(AccessAction::Dismiss);
    AccessNode& scroll = t.add(nid(3), nid(2), AccessRole::ScrollArea);
    scroll.info.actions.add(AccessAction::ScrollForward);
    t.add(nid(4), nid(3), AccessRole::Button, "OK");
    AccessNode& inner = t.add(nid(5), nid(3), AccessRole::List, "Inner");
    inner.info.actions.add(AccessAction::ScrollForward);
    CHECK(nd::iosActionTarget(nid(4), AccessAction::ScrollForward, t.lookup()) == nid(3));
    CHECK(nd::iosActionTarget(nid(5), AccessAction::ScrollForward, t.lookup()) == nid(5));
    CHECK(nd::iosActionTarget(nid(4), AccessAction::Dismiss, t.lookup()) == nid(2));
    CHECK_FALSE(nd::iosActionTarget(nid(4), AccessAction::ScrollBackward, t.lookup()));
    CHECK_FALSE(nd::iosActionTarget(nid(42), AccessAction::Dismiss, t.lookup()));

    // Expand, Collapse and ShowMenu are custom actions, in that order.
    AccessActions c;
    c.add(AccessAction::ShowMenu);
    c.add(AccessAction::Activate);
    c.add(AccessAction::Collapse);
    c.add(AccessAction::Expand);
    const std::vector<nd::IosCustomAction> custom = nd::iosCustomActions(c, kEnglish);
    REQUIRE(custom.size() == 3);
    CHECK(custom[0].action == AccessAction::Expand);
    CHECK(custom[0].name == "Expand");
    CHECK(custom[1].action == AccessAction::Collapse);
    CHECK(custom[1].name == "Collapse");
    CHECK(custom[2].action == AccessAction::ShowMenu);
    CHECK(custom[2].name == "Menu");
    CHECK(nd::iosCustomActions(AccessActions{}, kEnglish).empty());
}

TEST_CASE("iOS element rects are layout units times the user scale") {
    // iOS window units (Window::size) are points; layout units are points / userScale.
    CHECK(nd::iosPointRect({10, 20, 30, 40}, 1.0f) == Rect{10, 20, 30, 40});
    CHECK(nd::iosPointRect({10, 20, 30, 40}, 1.5f) == Rect{15, 30, 45, 60});
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK(nd::iosPointRect({nan, 20, inf, 40}, 2.0f) == Rect{0, 40, 0, 80});
    CHECK(nd::iosPointRect({FLT_MAX, 1, 1, 1}, 2.0f) == Rect{0, 2, 2, 2});  // overflows: 0
    // A scale that is not finite and positive counts as 1.
    CHECK(nd::iosPointRect({1, 2, 3, 4}, nan) == Rect{1, 2, 3, 4});
    CHECK(nd::iosPointRect({1, 2, 3, 4}, 0.0f) == Rect{1, 2, 3, 4});
}

TEST_CASE("the iOS flush rebuilds on tree and screen changes only") {
    using K = AccessEvent::Kind;
    const WindowId w1{1}, w2{2};
    auto ev = [](K kind, WindowId w, AccessNodeId node, std::string_view text = {}) {
        AccessEvent e{kind, w, {}, {}, AccessLive::Off};
        e.node = node;
        e.text = text;
        e.live = text.empty() ? AccessLive::Off : AccessLive::Polite;
        return e;
    };
    {
        const std::vector<AccessEvent> events = {ev(K::NodeChanged, w1, nid(3)), ev(K::ValueChanged, w1, nid(3)),
                                                 ev(K::FocusChanged, w1, nid(3))};
        const nd::IosFlushPlan p = nd::iosFlushPlan(events);
        CHECK(p.rebuild.empty());
        CHECK_FALSE(p.layoutChanged);
        CHECK_FALSE(p.screenChanged);
        CHECK(p.announcements.empty());
    }
    {
        const std::vector<AccessEvent> events = {ev(K::TreeChanged, w1, nid(1)), ev(K::TreeChanged, w1, nid(4)),
                                                 ev(K::Announcement, w1, {}, "Saved"), ev(K::Announcement, w1, {}),
                                                 ev(K::TreeChanged, w2, {})};
        const nd::IosFlushPlan p = nd::iosFlushPlan(events);
        CHECK(p.rebuild == std::vector<WindowId>{w1, w2});  // each window once, in order
        CHECK(p.layoutChanged);
        CHECK_FALSE(p.screenChanged);
        CHECK(p.announcements == std::vector<std::size_t>{2});  // an empty text is not spoken
    }
    {
        // Beside a change of the focused node, whose new name the text may be.
        const std::vector<AccessEvent> events = {ev(K::NodeChanged, w1, nid(3)), ev(K::Announcement, w1, {}, "New")};
        CHECK(nd::iosFlushPlan(events).announcements == std::vector<std::size_t>{1});
    }
    {
        const std::vector<AccessEvent> events = {ev(K::ScreenChanged, w2, nid(1)), ev(K::TreeChanged, w2, nid(1))};
        const nd::IosFlushPlan p = nd::iosFlushPlan(events);
        CHECK(p.rebuild == std::vector<WindowId>{w2});
        CHECK(p.screenChanged);
        CHECK_FALSE(p.layoutChanged);  // the screen change says more
    }
}

TEST_CASE("iOS custom actions reach the collapsed containers above an element") {
    FakeTree t;
    t.add(nid(1), {}, AccessRole::Window, "Main");
    // A list with a context menu (Widget::describeAccessibility adds ShowMenu): collapsed, so its
    // Menu is offered on its rows' elements, aimed at the list.
    AccessNode& list = t.add(nid(2), nid(1), AccessRole::List, "Files");
    list.info.actions.add(AccessAction::ShowMenu);
    t.add(nid(2, 1), nid(2), AccessRole::ListItem, "Row 0");
    // A custom Group with Expand (collapsed) holding a button with a menu of its own; above it an
    // unnamed group with a menu.
    AccessNode& outer = t.add(nid(3), nid(1), AccessRole::Group);
    outer.info.actions.add(AccessAction::ShowMenu);
    AccessNode& group = t.add(nid(4), nid(3), AccessRole::Group, "Advanced");
    group.info.actions.add(AccessAction::Expand);
    AccessNode& button = t.add(nid(5), nid(4), AccessRole::Button, "Go");
    button.info.actions.add(AccessAction::ShowMenu);
    // A row part (an element itself) with Collapse, above a cell: not repeated on the cell.
    AccessNode& table = t.add(nid(6), nid(1), AccessRole::Table, "T");
    (void)table;
    AccessNode& row = t.add(nid(6, 1), nid(6), AccessRole::Row, "R");
    row.info.actions.add(AccessAction::Collapse);
    t.add(nid(6, 2), nid(6, 1), AccessRole::Cell, "C");

    using T = nd::IosCustomActionTarget;
    CHECK(nd::iosCustomActionTargets(nid(2, 1), t.lookup(), kEnglish) ==
          std::vector<T>{{AccessAction::ShowMenu, nid(2), "Files: Menu"}});
    CHECK(nd::iosCustomActionTargets(nid(5), t.lookup(), kEnglish) ==
          std::vector<T>{{AccessAction::ShowMenu, nid(5), "Menu"},
                         {AccessAction::Expand, nid(4), "Advanced: Expand"},
                         {AccessAction::ShowMenu, nid(3), "Menu"}});
    CHECK(nd::iosCustomActionTargets(nid(6, 1), t.lookup(), kEnglish) ==
          std::vector<T>{{AccessAction::Collapse, nid(6, 1), "Collapse"}});
    CHECK(nd::iosCustomActionTargets(nid(6, 2), t.lookup(), kEnglish).empty());
    CHECK(nd::iosCustomActionTargets(nid(42), t.lookup(), kEnglish).empty());
}

TEST_CASE("an adjusted node's next value change is spoken once") {
    using K = AccessEvent::Kind;
    auto ev = [](K kind, AccessNodeId node) {
        AccessEvent e{kind, WindowId{1}, {}, {}, AccessLive::Off};
        e.node = node;
        return e;
    };
    const AccessNodeId slider = nid(7), other = nid(8);
    nd::IosAdjustments adj;

    // No record: nothing is spoken.
    const std::vector<AccessEvent> sliderValue = {ev(K::ValueChanged, slider)};
    CHECK(nd::iosFlushPlan(sliderValue, &adj, 0.0).speakValues.empty());

    adj.adjusted(slider, 1.0);
    // The flush before the action ran (another node changed): kept.
    const std::vector<AccessEvent> otherValue = {ev(K::ValueChanged, other)};
    CHECK(nd::iosFlushPlan(otherValue, &adj, 1.0).speakValues.empty());
    CHECK(adj.size() == 1);
    // The action's flush: the new value is spoken.
    CHECK(nd::iosFlushPlan(sliderValue, &adj, 1.1).speakValues == std::vector<AccessNodeId>{slider});
    CHECK(adj.size() == 0);
    // A later, unrelated change of the same node is not.
    CHECK(nd::iosFlushPlan(sliderValue, &adj, 1.2).speakValues.empty());

    // NodeChanged counts too; a plan without the record speaks nothing.
    adj.adjusted(slider, 2.0);
    const std::vector<AccessEvent> sliderNode = {ev(K::NodeChanged, slider)};
    CHECK(nd::iosFlushPlan(sliderNode).speakValues.empty());
    CHECK(nd::iosFlushPlan(sliderNode, &adj, 2.0).speakValues == std::vector<AccessNodeId>{slider});

    // An adjustment that changed nothing (at its limit) expires: a change long after is not spoken.
    adj.adjusted(slider, 3.0);
    CHECK(nd::iosFlushPlan(otherValue, &adj, 3.0 + nd::IosAdjustments::kExpirySeconds / 2).speakValues.empty());
    CHECK(adj.size() == 1);
    CHECK(nd::iosFlushPlan(otherValue, &adj, 3.0 + nd::IosAdjustments::kExpirySeconds * 2).speakValues.empty());
    CHECK(adj.size() == 0);
    CHECK(nd::iosFlushPlan(sliderValue, &adj, 6.0).speakValues.empty());

    // A renewed adjustment keeps one record.
    adj.adjusted(slider, 7.0);
    adj.adjusted(slider, 7.5);
    CHECK(adj.size() == 1);
}

TEST_CASE("Refresh is a custom action on Android and iOS") {
    namespace aa = nd::android_action;
    const AccessActions refresh = only(AccessAction::Refresh);
    CHECK(nd::androidActions(refresh) == aa::kRefresh);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kRefresh)) == AccessAction::Refresh);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kRefresh), refresh) == AccessAction::Refresh);
    // A bit of its own, beside every standard one.
    AccessActions all;
    for (int i = 0; i <= static_cast<int>(AccessAction::Refresh); ++i) all.add(static_cast<AccessAction>(i));
    CHECK((nd::androidActions(all) & aa::kRefresh) == aa::kRefresh);
    CHECK((nd::androidActions(only(AccessAction::Dismiss)) & aa::kRefresh) == 0);
    // iOS: after Expand, Collapse and Menu.
    AccessActions c = refresh;
    c.add(AccessAction::ShowMenu);
    const std::vector<nd::IosCustomAction> custom = nd::iosCustomActions(c, kEnglish);
    REQUIRE(custom.size() == 2);
    CHECK(custom[0].action == AccessAction::ShowMenu);
    CHECK(custom[1].action == AccessAction::Refresh);
    CHECK(custom[1].name == "Refresh");
}

TEST_CASE("Edit is a custom action on Android and iOS") {
    namespace aa = nd::android_action;
    const AccessActions edit = only(AccessAction::Edit);
    CHECK(nd::androidActions(edit) == aa::kEdit);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kEdit)) == AccessAction::Edit);
    CHECK(nd::fromAndroidAction(static_cast<int>(aa::kEdit), edit) == AccessAction::Edit);
    // Not mixed up with Refresh's bit, nor with a standard one.
    CHECK((nd::androidActions(only(AccessAction::Refresh)) & aa::kEdit) == 0);
    AccessActions others;
    for (int i = 0; i < static_cast<int>(AccessAction::Edit); ++i) others.add(static_cast<AccessAction>(i));
    CHECK((nd::androidActions(others) & aa::kEdit) == 0);
    AccessActions both = edit;
    both.add(AccessAction::Refresh);
    CHECK(nd::androidActions(both) == (aa::kEdit | aa::kRefresh));
    // iOS: after Refresh.
    const std::vector<nd::IosCustomAction> custom = nd::iosCustomActions(both, kEnglish);
    REQUIRE(custom.size() == 2);
    CHECK(custom[0].action == AccessAction::Refresh);
    CHECK(custom[1].action == AccessAction::Edit);
    CHECK(custom[1].name == "Edit");
}

TEST_CASE("Edit stays offered where SetText replaces a text the client cannot read") {
    namespace aa = nd::android_action;
    AccessInfo row;
    row.role = AccessRole::ListItem;
    row.name = "Play  (Button)";
    row.editText = "Play";
    row.actions = only(AccessAction::SetText);
    row.actions.add(AccessAction::Edit);
    CHECK(nd::shownTextActions(row) == only(AccessAction::Edit));
    CHECK(nd::androidActions(nd::shownTextActions(row)) == aa::kEdit);
}

TEST_CASE("the bridges' own texts are in the app's language: iOS") {
    const Strings marked = markedStrings();
    AccessActions a;
    for (const AccessAction x : {AccessAction::Expand, AccessAction::Collapse, AccessAction::ShowMenu,
                                 AccessAction::Refresh, AccessAction::Edit})
        a.add(x);
    const std::vector<nd::IosCustomAction> custom = nd::iosCustomActions(a, marked);
    REQUIRE(custom.size() == 5);
    CHECK(custom[0].name == "<Expand>");
    CHECK(custom[1].name == "<Collapse>");
    CHECK(custom[2].name == "<Menu>");
    CHECK(custom[3].name == "<Refresh>");
    CHECK(custom[4].name == "<Edit>");

    // A container's action: the whole phrase is one text, so a language can turn it around. Braces in
    // the app's name mean nothing.
    FakeTree t;
    t.add(nid(1), {}, AccessRole::Window, "Main");
    t.add(nid(2), nid(1), AccessRole::List, "{action}").info.actions.add(AccessAction::ShowMenu);
    t.add(nid(2, 1), nid(2), AccessRole::ListItem, "Row 0");
    using T = nd::IosCustomActionTarget;
    CHECK(nd::iosCustomActionTargets(nid(2, 1), t.lookup(), marked) ==
          std::vector<T>{{AccessAction::ShowMenu, nid(2), "<{action}: <Menu>>"}});
    Strings turned;
    REQUIRE_FALSE(turned.set(StringId::AccessActionOf, "{action} ({name})"));
    CHECK(nd::iosCustomActionTargets(nid(2, 1), t.lookup(), turned) ==
          std::vector<T>{{AccessAction::ShowMenu, nid(2), "Menu ({action})"}});

    AccessInfo info;
    info.states.invalid = true;
    CHECK(nd::iosHintText(info, marked) == "<invalid>");
    info.description = "Not a date";  // the core's text, in its language already
    CHECK(nd::iosHintText(info, marked) == "<Not a date, invalid>");
    info.states.invalid = false;
    CHECK(nd::iosHintText(info, marked) == "Not a date");
    info.range = AccessRange{0, 200, 50, 0};
    CHECK(nd::iosValueText(info, marked) == "<25%>");
    info.value = "Seven of ten";
    CHECK(nd::iosValueText(info, marked) == "Seven of ten");
}

TEST_CASE("the bridges' own texts are in the app's language: Android") {
    namespace aa = nd::android_action;
    const Strings marked = markedStrings();
    const auto label = [](std::uint32_t action, const Strings& s) {
        const std::string* text = nd::androidActionLabel(static_cast<int>(action), s);
        return text ? *text : std::string("(none)");
    };
    CHECK(label(aa::kRefresh, kEnglish) == "Refresh");
    CHECK(label(aa::kEdit, kEnglish) == "Edit");
    CHECK(label(aa::kRefresh, marked) == "<Refresh>");
    CHECK(label(aa::kEdit, marked) == "<Edit>");
    // Android has names of its own for the rest.
    CHECK(label(aa::kClick, marked) == "(none)");
    CHECK(label(aa::kDismiss, marked) == "(none)");
    // A text set to nothing is a label all the same: the action stays.
    Strings empty;
    REQUIRE_FALSE(empty.set(StringId::AccessActionEdit, ""));
    CHECK(label(aa::kEdit, empty).empty());

    // The hint: as the Java side put it together before.
    for (const AccessRole r : {AccessRole::TextField, AccessRole::TextArea, AccessRole::SpinButton}) {
        AccessInfo f;
        f.role = r;
        CHECK(nd::androidHintText(f, kEnglish).empty());
        f.description = "Your city";
        CHECK(nd::androidHintText(f, kEnglish) == "Your city");
        f.name = "City";
        CHECK(nd::androidHintText(f, kEnglish) == "City, Your city");
        CHECK(nd::androidHintText(f, marked) == "<City, Your city>");
        f.description.clear();
        CHECK(nd::androidHintText(f, marked) == "City");
    }
    AccessInfo b;
    b.role = AccessRole::Button;
    b.name = "Go";
    CHECK(nd::androidHintText(b, marked).empty());
    b.description = "Starts the race";
    CHECK(nd::androidHintText(b, marked) == "Starts the race");
}
