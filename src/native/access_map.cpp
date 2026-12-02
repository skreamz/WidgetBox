// The pure accessibility mappings (access_map.hpp). No OS call.
#include "access_map.hpp"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>

namespace wb::native::detail {

std::string_view androidClassName(AccessRole r) {
    using R = AccessRole;
    switch (r) {
        case R::Button: return "android.widget.Button";
        case R::Checkbox: return "android.widget.CheckBox";
        case R::Radio: return "android.widget.RadioButton";
        case R::Slider: return "android.widget.SeekBar";
        case R::SpinButton:
        case R::TextField:
        case R::TextArea: return "android.widget.EditText";
        case R::ProgressBar: return "android.widget.ProgressBar";
        case R::ComboBox: return "android.widget.Spinner";
        case R::List:
        case R::Tree: return "android.widget.ListView";
        case R::Grid:
        case R::Table: return "android.widget.GridView";
        case R::Image: return "android.widget.ImageView";
        case R::ScrollArea: return "android.widget.ScrollView";
        case R::Text:
        case R::Status:
        case R::Alert:
        case R::Tooltip: return "android.widget.TextView";
        case R::TabList: return "android.widget.TabWidget";
        case R::Group:
        case R::Dialog:
        case R::Window:
        case R::Toolbar:
        case R::Menu:
        case R::MenuBar:
        case R::TabPanel: return "android.view.ViewGroup";
        default: return "android.view.View";
    }
}

namespace {

namespace aa = android_action;

struct ActionBit {
    AccessAction action;
    std::uint32_t bit;
};
// Increment and Decrement share the scroll bits; fromAndroidAction resolves them.
constexpr ActionBit kActionBits[] = {
    {AccessAction::Activate, aa::kClick},
    {AccessAction::ShowMenu, aa::kLongClick},
    {AccessAction::Focus, aa::kFocus},
    {AccessAction::Increment, aa::kScrollForward},
    {AccessAction::ScrollForward, aa::kScrollForward},
    {AccessAction::Decrement, aa::kScrollBackward},
    {AccessAction::ScrollBackward, aa::kScrollBackward},
    {AccessAction::Expand, aa::kExpand},
    {AccessAction::Collapse, aa::kCollapse},
    {AccessAction::Dismiss, aa::kDismiss},
    {AccessAction::SetText, aa::kSetText},
    {AccessAction::SetSelection, aa::kSetSelection},
};

}  // namespace

std::uint32_t androidActions(const AccessActions& a) {
    std::uint32_t bits = 0;
    for (const ActionBit& e : kActionBits)
        if (a.has(e.action)) bits |= e.bit;
    return bits;
}

std::optional<AccessAction> fromAndroidAction(int action) {
    if (action <= 0) return std::nullopt;
    const auto bit = static_cast<std::uint32_t>(action);
    switch (bit) {
        case aa::kClick: return AccessAction::Activate;
        case aa::kLongClick: return AccessAction::ShowMenu;
        case aa::kFocus: return AccessAction::Focus;
        case aa::kScrollForward: return AccessAction::ScrollForward;
        case aa::kScrollBackward: return AccessAction::ScrollBackward;
        case aa::kExpand: return AccessAction::Expand;
        case aa::kCollapse: return AccessAction::Collapse;
        case aa::kDismiss: return AccessAction::Dismiss;
        case aa::kSetText: return AccessAction::SetText;
        case aa::kSetSelection: return AccessAction::SetSelection;
        default: return std::nullopt;
    }
}

std::optional<AccessAction> fromAndroidAction(int action, const AccessActions& has) {
    std::optional<AccessAction> a = fromAndroidAction(action);
    if (a == AccessAction::ScrollForward && !has.has(AccessAction::ScrollForward) && has.has(AccessAction::Increment))
        return AccessAction::Increment;
    if (a == AccessAction::ScrollBackward && !has.has(AccessAction::ScrollBackward) &&
        has.has(AccessAction::Decrement))
        return AccessAction::Decrement;
    if (a == AccessAction::Activate && !has.has(AccessAction::Activate) && has.has(AccessAction::Focus))
        return AccessAction::Focus;
    return a;
}

IosTraits iosTraits(const AccessInfo& info) {
    using R = AccessRole;
    IosTraits t;
    switch (info.role) {
        case R::Button:
        case R::Checkbox:
        case R::Radio:
        case R::Tab:
        case R::MenuItem:
        case R::ComboBox: t.button = true; break;
        case R::Text:
        case R::Status:
        case R::Alert:
        case R::Tooltip: t.staticText = true; break;
        case R::Image: t.image = true; break;
        case R::ProgressBar: t.updatesFrequently = true; break;
        case R::TabList: t.tabBar = true; break;
        case R::ColumnHeader: t.header = true; break;
        default: break;
    }
    t.adjustable = info.actions.has(AccessAction::Increment) || info.actions.has(AccessAction::Decrement);
    t.selected = info.states.selected || (info.states.checkable && info.states.checked);
    t.notEnabled = info.states.disabled;
    return t;
}

// ---- iOS ----

bool iosIsCollapsedContainer(const AccessNode& n) {
    if (n.children.empty() || n.id.part != 0) return false;
    using R = AccessRole;
    switch (n.info.role) {
        case R::Window:
        case R::Group:
        case R::List:
        case R::Tree:
        case R::Table:
        case R::Grid:
        case R::TabList:
        case R::TabPanel:
        case R::Toolbar:
        case R::Menu:
        case R::MenuBar:
        case R::Dialog:
        case R::ScrollArea: return true;
        default: return false;
    }
}

std::vector<AccessNodeId> iosElementOrder(const AccessNode& root, const AccessLookup& lookup) {
    std::vector<AccessNodeId> order;
    // Preorder without recursion: the nodes still to visit, the next one last.
    std::vector<const AccessNode*> stack{&root};
    while (!stack.empty()) {
        const AccessNode* n = stack.back();
        stack.pop_back();
        if (!iosIsCollapsedContainer(*n)) order.push_back(n->id);
        for (auto it = n->children.rbegin(); it != n->children.rend(); ++it)
            if (const AccessNode* child = lookup(*it)) stack.push_back(child);
    }
    return order;
}

std::vector<AccessNodeId> iosElementOrder(AccessTree& tree, WindowId w) {
    const AccessNode* root = tree.root(w);
    if (!root) return {};
    return iosElementOrder(*root, [&tree](AccessNodeId n) { return tree.node(n); });
}

std::optional<AccessAction> iosActivateAction(const AccessActions& a) {
    if (a.has(AccessAction::Activate)) return AccessAction::Activate;
    if (a.has(AccessAction::Focus)) return AccessAction::Focus;
    return std::nullopt;
}

std::string iosValueText(const AccessInfo& info) {
    if (!info.value.empty() || !info.range) return info.value;
    const AccessRange r = floatSafeRange(*info.range);
    const double span = r.max - r.min;  // finite: both are within float
    const double f = span > 0 ? (r.now - r.min) / span : 0;
    const long pct = std::lround(std::clamp(f, 0.0, 1.0) * 100);
    return std::to_string(pct) + "%";
}

std::optional<AccessAction> iosScrollAction(int direction) {
    namespace is = ios_scroll;
    switch (direction) {
        case is::kDown:
        case is::kLeft:
        case is::kNext: return AccessAction::ScrollForward;
        case is::kUp:
        case is::kRight:
        case is::kPrevious: return AccessAction::ScrollBackward;
        default: return std::nullopt;
    }
}

std::optional<AccessNodeId> iosActionTarget(AccessNodeId from, AccessAction a, const AccessLookup& lookup) {
    // Bounded: a malformed lookup whose parents loop ends the walk.
    constexpr int kMaxDepth = 1 << 16;
    const AccessNode* n = lookup(from);
    for (int depth = 0; n && depth < kMaxDepth; ++depth) {
        if (n->info.actions.has(a)) return n->id;
        if (n->parent == AccessNodeId{}) break;
        n = lookup(n->parent);
    }
    return std::nullopt;
}

std::optional<AccessNodeId> iosActionTarget(AccessTree& tree, AccessNodeId from, AccessAction a) {
    return iosActionTarget(from, a, [&tree](AccessNodeId n) { return tree.node(n); });
}

std::vector<IosCustomAction> iosCustomActions(const AccessActions& a) {
    std::vector<IosCustomAction> out;
    constexpr IosCustomAction kCustom[] = {
        {AccessAction::Expand, "Expand"}, {AccessAction::Collapse, "Collapse"}, {AccessAction::ShowMenu, "Menu"}};
    for (const IosCustomAction& c : kCustom)
        if (a.has(c.action)) out.push_back(c);
    return out;
}

Rect iosPointRect(Rect layout, float userScale) {
    const float s = std::isfinite(userScale) && userScale > 0 ? userScale : 1.0f;
    auto scaled = [s](float v) {
        const float p = v * s;
        return std::isfinite(p) ? p : 0.0f;
    };
    return Rect{scaled(layout.x), scaled(layout.y), scaled(layout.w), scaled(layout.h)};
}

std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessNodeId node, const AccessLookup& lookup) {
    std::vector<IosCustomActionTarget> out;
    const AccessNode* n = lookup(node);
    if (!n) return out;
    for (const IosCustomAction& c : iosCustomActions(n->info.actions))
        out.push_back({c.action, n->id, std::string(c.name)});
    // Bounded: a malformed lookup whose parents loop ends the walk.
    constexpr int kMaxDepth = 1 << 16;
    for (int depth = 0; depth < kMaxDepth && n->parent != AccessNodeId{}; ++depth) {
        n = lookup(n->parent);
        if (!n) break;
        if (!iosIsCollapsedContainer(*n)) continue;  // an element of its own: its actions are there
        for (const IosCustomAction& c : iosCustomActions(n->info.actions)) {
            std::string name = n->info.name.empty() ? std::string(c.name) : n->info.name + ": " + std::string(c.name);
            out.push_back({c.action, n->id, std::move(name)});
        }
    }
    return out;
}

std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessTree& tree, AccessNodeId node) {
    return iosCustomActionTargets(node, [&tree](AccessNodeId n) { return tree.node(n); });
}

void IosAdjustments::adjusted(AccessNodeId node, double now) {
    for (Record& r : records_)
        if (r.node == node) {
            r.at = now;
            return;
        }
    records_.push_back({node, now});
}

std::vector<AccessNodeId> IosAdjustments::take(std::span<const AccessEvent> events, double now) {
    using K = AccessEvent::Kind;
    std::vector<AccessNodeId> out;
    std::erase_if(records_, [&](const Record& r) {
        const bool changed = std::any_of(events.begin(), events.end(), [&r](const AccessEvent& e) {
            return (e.kind == K::ValueChanged || e.kind == K::NodeChanged) && e.node == r.node;
        });
        if (changed) out.push_back(r.node);
        return changed || now - r.at > kExpirySeconds;
    });
    return out;
}

IosFlushPlan iosFlushPlan(std::span<const AccessEvent> events, IosAdjustments* adjusted, double now) {
    using K = AccessEvent::Kind;
    IosFlushPlan plan;
    bool treeChanged = false;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const AccessEvent& e = events[i];
        switch (e.kind) {
            case K::TreeChanged:
            case K::ScreenChanged:
                if (e.kind == K::TreeChanged) treeChanged = true;
                else plan.screenChanged = true;
                if (std::find(plan.rebuild.begin(), plan.rebuild.end(), e.window) == plan.rebuild.end())
                    plan.rebuild.push_back(e.window);
                break;
            case K::Announcement:
                if (!e.text.empty()) plan.announcements.push_back(i);
                break;
            default: break;
        }
    }
    plan.layoutChanged = treeChanged && !plan.screenChanged;
    if (adjusted) plan.speakValues = adjusted->take(events, now);
    return plan;
}

int AccessIdMap::idFor(AccessNodeId id) {
    if (auto it = ids_.find(id); it != ids_.end()) {
        it->second.pass = pass_;
        return it->second.id;
    }
    // The next id not in use, wrapping from INT_MAX to 1 (never 0 or -1). There are fewer live
    // nodes than positive ints, so this ends.
    int v = next_;
    while (v <= 0 || nodes_.contains(v)) v = (v <= 0 || v == INT_MAX) ? 1 : v + 1;
    next_ = v == INT_MAX ? 1 : v + 1;
    ids_.emplace(id, Entry{v, pass_});
    nodes_.emplace(v, id);
    return v;
}

std::optional<AccessNodeId> AccessIdMap::nodeFor(int virtualId) const {
    const auto it = nodes_.find(virtualId);
    if (it == nodes_.end()) return std::nullopt;
    return it->second;
}

std::optional<int> AccessIdMap::find(AccessNodeId id) const {
    const auto it = ids_.find(id);
    if (it == ids_.end()) return std::nullopt;
    return it->second.id;
}

void AccessIdMap::forget(AccessNodeId id) {
    const auto it = ids_.find(id);
    if (it == ids_.end()) return;
    nodes_.erase(it->second.id);
    ids_.erase(it);
}

void AccessIdMap::endPass() {
    for (auto it = ids_.begin(); it != ids_.end();) {
        if (it->second.pass != pass_) {
            nodes_.erase(it->second.id);
            it = ids_.erase(it);
        } else {
            ++it;
        }
    }
}

namespace {

// The length of the valid UTF-8 sequence at s[i], its UTF-16 units and its code point; {1, 1,
// U+FFFD} for a byte that does not start one.
struct CodePoint {
    std::size_t bytes;
    int units;
    char32_t value = 0xFFFD;
};
CodePoint codePointAt(std::string_view s, std::size_t i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    std::size_t len = 0;
    if (b0 < 0x80) return {1, 1, b0};
    if (b0 >= 0xC2 && b0 <= 0xDF) len = 2;
    else if (b0 >= 0xE0 && b0 <= 0xEF) len = 3;
    else if (b0 >= 0xF0 && b0 <= 0xF4) len = 4;
    else return {1, 1};
    if (i + len > s.size()) return {1, 1};
    for (std::size_t k = 1; k < len; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return {1, 1};
    // Overlong three- and four-byte forms, surrogates and code points past U+10FFFF.
    const auto b1 = static_cast<unsigned char>(s[i + 1]);
    if (b0 == 0xE0 && b1 < 0xA0) return {1, 1};
    if (b0 == 0xED && b1 >= 0xA0) return {1, 1};
    if (b0 == 0xF0 && b1 < 0x90) return {1, 1};
    if (b0 == 0xF4 && b1 >= 0x90) return {1, 1};
    char32_t v = b0 & (len == 2 ? 0x1Fu : len == 3 ? 0x0Fu : 0x07u);
    for (std::size_t k = 1; k < len; ++k) v = (v << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
    return {len, len == 4 ? 2 : 1, v};
}

}  // namespace

int utf16Offset(std::string_view utf8, int byteOffset) {
    if (byteOffset < 0) return -1;
    const std::size_t end = static_cast<std::size_t>(byteOffset) < utf8.size() ? static_cast<std::size_t>(byteOffset)
                                                                               : utf8.size();
    int units = 0;
    for (std::size_t i = 0; i < end;) {
        const CodePoint cp = codePointAt(utf8, i);
        if (i + cp.bytes > end) break;  // inside this code point: count from its start
        units += cp.units;
        i += cp.bytes;
    }
    return units;
}

int utf8Offset(std::string_view utf8, int utf16Offset) {
    if (utf16Offset < 0) return -1;
    int units = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const CodePoint cp = codePointAt(utf8, i);
        if (units + cp.units > utf16Offset) break;  // reached, or inside a surrogate pair
        units += cp.units;
        i += cp.bytes;
    }
    return static_cast<int>(i);
}

std::u16string utf16Of(std::string_view utf8) {
    std::u16string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();) {
        const CodePoint cp = codePointAt(utf8, i);
        if (cp.value >= 0x10000) {
            const char32_t v = cp.value - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
        } else {
            out.push_back(static_cast<char16_t>(cp.value));
        }
        i += cp.bytes;
    }
    return out;
}

std::string utf8Of(std::u16string_view utf16) {
    std::string out;
    out.reserve(utf16.size());
    for (std::size_t i = 0; i < utf16.size(); ++i) {
        char32_t v = utf16[i];
        if (v >= 0xD800 && v <= 0xDBFF && i + 1 < utf16.size() && utf16[i + 1] >= 0xDC00 && utf16[i + 1] <= 0xDFFF) {
            v = 0x10000u + ((v - 0xD800u) << 10) + (static_cast<char32_t>(utf16[i + 1]) - 0xDC00u);
            ++i;
        } else if (v >= 0xD800 && v <= 0xDFFF) {
            v = 0xFFFD;  // a lone surrogate
        }
        if (v < 0x80) {
            out.push_back(static_cast<char>(v));
        } else if (v < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (v >> 6)));
            out.push_back(static_cast<char>(0x80 | (v & 0x3F)));
        } else if (v < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (v >> 12)));
            out.push_back(static_cast<char>(0x80 | ((v >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (v & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (v >> 18)));
            out.push_back(static_cast<char>(0x80 | ((v >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((v >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (v & 0x3F)));
        }
    }
    return out;
}

AccessRange floatSafeRange(AccessRange r) {
    constexpr double kMax = static_cast<double>(FLT_MAX);
    if (std::isnan(r.min) || r.min < -kMax) r.min = -kMax;
    else if (r.min > kMax) r.min = kMax;
    if (std::isnan(r.max) || r.max > kMax) r.max = kMax;
    else if (r.max < -kMax) r.max = -kMax;
    if (r.max < r.min) r.max = r.min;
    if (std::isnan(r.now) || r.now < r.min) r.now = r.min;
    else if (r.now > r.max) r.now = r.max;
    if (std::isnan(r.step) || r.step <= 0) r.step = 0;
    else if (r.step > kMax) r.step = kMax;
    return r;
}

}  // namespace wb::native::detail
