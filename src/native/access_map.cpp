// The pure accessibility mappings (access_map.hpp). No OS call.
#include "access_map.hpp"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>

#include <widgetbox/context.hpp>

#include "utf8_decode.hpp"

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
        case R::Heading:
        case R::Link:
        case R::Tooltip: return "android.widget.TextView";
        case R::TabList: return "android.widget.TabWidget";
        case R::Group:
        case R::Dialog:
        case R::Window:
        case R::Toolbar:
        case R::Menu:
        case R::MenuBar:
        case R::TabPanel: return "android.view.ViewGroup";
        case R::Switch: return "android.widget.Switch";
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
    {AccessAction::Refresh, aa::kRefresh},
    {AccessAction::Edit, aa::kEdit},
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
        case aa::kRefresh: return AccessAction::Refresh;
        case aa::kEdit: return AccessAction::Edit;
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

std::string_view androidClassName(const AccessInfo& info) {
    if (info.role == AccessRole::Button && info.states.checkable) return "android.widget.ToggleButton";
    return androidClassName(info.role);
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
        case R::Switch: t.button = t.toggleButton = true; break;
        case R::Text:
        case R::Status:
        case R::Alert:
        case R::Tooltip: t.staticText = true; break;
        case R::Image: t.image = true; break;
        case R::ProgressBar: t.updatesFrequently = true; break;
        case R::TabList: t.tabBar = true; break;
        case R::ColumnHeader:
        case R::Heading: t.header = true; break;
        case R::Link: t.link = true; break;
        default: break;
    }
    t.adjustable = info.actions.has(AccessAction::Increment) || info.actions.has(AccessAction::Decrement);
    t.selected = info.states.selected || (info.states.checkable && info.states.checked);
    t.notEnabled = info.states.disabled;
    return t;
}

const std::string* androidActionLabel(int action, const Strings& strings) {
    switch (static_cast<std::uint32_t>(action)) {
        case aa::kRefresh: return &strings.get(StringId::AccessActionRefresh);
        case aa::kEdit: return &strings.get(StringId::AccessActionEdit);
        default: return nullptr;
    }
}

bool androidEditableText(AccessRole role) {
    using R = AccessRole;
    return role == R::TextField || role == R::TextArea || role == R::SpinButton;
}

std::string androidHintText(const AccessInfo& info, const Strings& strings) {
    if (!androidEditableText(info.role) || info.name.empty()) return info.description;
    if (info.description.empty()) return info.name;
    return strings.format(StringId::AccessNameAndDescription,
                          {{"name", info.name}, {"description", info.description}});
}

std::string_view androidRoleDescription(const AccessInfo& info, const Strings& strings) {
    return info.role == AccessRole::Link ? std::string_view(strings.get(StringId::AccessRoleLink)) : std::string_view{};
}

namespace {

// `text`, then the node's max length in words.
std::string withMaxLength(std::string text, const AccessInfo& info, const Strings& strings) {
    if (info.maxLength < 0) return text;
    std::string limit = strings.plural(StringId::AccessMaxLength, static_cast<std::uint64_t>(info.maxLength), {});
    if (text.empty()) return limit;
    return strings.format(StringId::AccessNameAndDescription, {{"name", text}, {"description", limit}});
}

}  // namespace

std::string descriptionText(const AccessInfo& info, const Strings& strings) {
    return withMaxLength(info.description, info, strings);
}

int headingLevel(const AccessInfo& info) {
    return info.role == AccessRole::Heading ? std::clamp(info.level, 0, 9) : 0;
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

std::string iosValueText(const AccessInfo& info, const Strings& strings) {
    if (!info.value.empty() || !info.range) return info.value;
    const AccessRange r = floatSafeRange(*info.range);
    const double span = r.max - r.min;  // finite: both are within float
    const double f = span > 0 ? (r.now - r.min) / span : 0;
    const long pct = std::lround(std::clamp(f, 0.0, 1.0) * 100);
    const std::string digits = std::to_string(pct);
    return strings.format(StringId::ValuePercent, {{"number", digits}});
}

std::string iosHintText(const AccessInfo& info, const Strings& strings) {
    if (!info.states.invalid) return descriptionText(info, strings);
    return withMaxLength(info.description.empty()
                             ? strings.get(StringId::AccessInvalid)
                             : strings.format(StringId::AccessDescriptionInvalid, {{"description", info.description}}),
                         info, strings);
}

std::optional<AccessAction> iosScrollAction(int direction, bool fromRight) {
    namespace is = ios_scroll;
    if (fromRight && direction == is::kLeft) direction = is::kRight;
    else if (fromRight && direction == is::kRight) direction = is::kLeft;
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

namespace {

// `from`, or its nearest ancestor for which `takes` holds.
template <class Takes>
std::optional<AccessNodeId> nearest(AccessNodeId from, const AccessLookup& lookup, const Takes& takes) {
    // Bounded: a malformed lookup whose parents loop ends the walk.
    constexpr int kMaxDepth = 1 << 16;
    const AccessNode* n = lookup(from);
    for (int depth = 0; n && depth < kMaxDepth; ++depth) {
        if (takes(n->info)) return n->id;
        if (n->parent == AccessNodeId{}) break;
        n = lookup(n->parent);
    }
    return std::nullopt;
}

}  // namespace

std::optional<AccessNodeId> iosActionTarget(AccessNodeId from, AccessAction a, const AccessLookup& lookup) {
    return nearest(from, lookup, [a](const AccessInfo& info) { return info.actions.has(a); });
}

std::optional<AccessNodeId> iosActionTarget(AccessTree& tree, AccessNodeId from, AccessAction a) {
    return iosActionTarget(from, a, [&tree](AccessNodeId n) { return tree.node(n); });
}

std::vector<IosCustomAction> iosCustomActions(const AccessActions& a, const Strings& strings) {
    std::vector<IosCustomAction> out;
    struct Custom {
        AccessAction action;
        StringId name;
    };
    constexpr Custom kCustom[] = {
        {AccessAction::Expand, StringId::AccessActionExpand},
        {AccessAction::Collapse, StringId::AccessActionCollapse},
        {AccessAction::ShowMenu, StringId::AccessActionMenu},
        {AccessAction::Refresh, StringId::AccessActionRefresh},
        {AccessAction::Edit, StringId::AccessActionEdit}};
    for (const Custom& c : kCustom)
        if (a.has(c.action)) out.push_back({c.action, strings.get(c.name)});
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

namespace {

// Appends the custom actions of the collapsed containers from `from` up to the root.
void appendContainerActions(std::vector<IosCustomActionTarget>& out, AccessNodeId from, const AccessLookup& lookup,
                            const Strings& strings) {
    // Bounded: a malformed lookup whose parents loop ends the walk.
    constexpr int kMaxDepth = 1 << 16;
    for (int depth = 0; depth < kMaxDepth && from != AccessNodeId{}; ++depth) {
        const AccessNode* n = lookup(from);
        if (!n) break;
        from = n->parent;
        if (!iosIsCollapsedContainer(*n)) continue;  // an element of its own: its actions are there
        const std::vector<IosCustomAction> custom = iosCustomActions(n->info.actions, strings);
        for (const IosCustomAction& c : custom) {
            std::string name(c.name);
            if (!n->info.name.empty())
                name = strings.format(StringId::AccessActionOf, {{"name", n->info.name}, {"action", c.name}});
            out.push_back({c.action, n->id, std::move(name)});
        }
    }
}

}  // namespace

std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessNodeId node, const AccessLookup& lookup,
                                                          const Strings& strings) {
    std::vector<IosCustomActionTarget> out;
    const AccessNode* n = lookup(node);
    if (!n) return out;
    const std::vector<IosCustomAction> custom = iosCustomActions(n->info.actions, strings);
    for (const IosCustomAction& c : custom) out.push_back({c.action, n->id, std::string(c.name)});
    appendContainerActions(out, n->parent, lookup, strings);
    return out;
}

std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessTree& tree, AccessNodeId node,
                                                          const Strings& strings) {
    return iosCustomActionTargets(node, [&tree](AccessNodeId n) { return tree.node(n); }, strings);
}

ElementPress pressElement(Context& c, const wb::detail::AccessBinding& element) {
    const std::optional<AccessActions> actions = element.actions(c);
    if (!actions) return ElementPress::Gone;
    const std::optional<AccessAction> action = iosActivateAction(*actions);
    if (!action) return ElementPress::NoAction;
    return element.request(c, *action) ? ElementPress::Posted : ElementPress::Gone;
}

namespace {

// What an action found at node `at` goes to: the element itself (at node `from`, none when it is
// gone), or an ancestor bound now.
wb::detail::AccessBinding bindingAt(Context& c, const wb::detail::AccessBinding& element,
                                    std::optional<AccessNodeId> from, AccessNodeId at) {
    if (at == from) return element;
    wb::detail::AccessBinding out;
    out.bind(c, at);
    return out;
}

// The tree's widgets only: a part answers with the widget that has it. What is looked for from the
// widget of a row that is gone must not end at another row.
AccessLookup widgetsOf(AccessTree& tree) {
    return [&tree](AccessNodeId id) { return tree.node({id.widget, 0}); };
}

}  // namespace

bool requestElementUp(Context& c, const wb::detail::AccessBinding& element, AccessAction action) {
    if (const std::optional<AccessActions> own = element.actions(c); own && own->has(action))
        return element.request(c, action);
    AccessTree* tree = c.accessibilityTree();
    if (!tree) return false;
    std::optional<AccessNodeId> from = element.node(c), at;
    if (from) {
        at = iosActionTarget(*tree, *from, action);
    } else {
        // Its row is gone, the widget may not be. An action the row had was asked of the row.
        from = element.owner(c);
        if (!from || element.listed(action)) return false;
        at = iosActionTarget(*from, action, widgetsOf(*tree));
        from.reset();
    }
    return at && bindingAt(c, element, from, *at).request(c, action);
}

bool scrollElement(Context& c, const wb::detail::AccessBinding& element, int direction) {
    const std::optional<AccessAction> action = iosScrollAction(direction), turned = iosScrollAction(direction, true);
    if (!action) return false;
    AccessTree* tree = c.accessibilityTree();
    if (action == turned || !tree) return requestElementUp(c, element, *action);
    // Whichever comes first on the way up takes the action that the direction means for it. A row that is
    // gone has its widget looked at first (requestElementUp does the same).
    const std::optional<AccessNodeId> node = element.node(c), from = node ? node : element.owner(c);
    if (!from) return false;
    const AccessLookup lookup = node ? AccessLookup([tree](AccessNodeId id) { return tree->node(id); }) : widgetsOf(*tree);
    const auto meant = [&](const AccessInfo& info) { return info.scrollsFromRight ? *turned : *action; };
    const std::optional<AccessNodeId> at =
        nearest(*from, lookup, [&](const AccessInfo& info) { return info.actions.has(meant(info)); });
    const AccessNode* n = at ? lookup(*at) : nullptr;
    if (!n) return false;
    const AccessAction asked = meant(n->info);
    if (!node && element.listed(asked)) return false;
    return bindingAt(c, element, node, *at).request(c, asked);
}

std::vector<ElementAction> elementActions(Context& c, const wb::detail::AccessBinding& element) {
    std::vector<ElementAction> out;
    const std::optional<AccessNodeId> from = element.node(c);
    AccessTree* tree = c.accessibilityTree();
    if (!tree) return out;
    std::vector<IosCustomActionTarget> targets;
    if (from) targets = iosCustomActionTargets(*tree, *from, c.strings());
    else if (const std::optional<AccessNodeId> owner = element.owner(c))
        appendContainerActions(targets, *owner, widgetsOf(*tree), c.strings());
    for (IosCustomActionTarget& t : targets)
        out.push_back({t.action, std::move(t.name), bindingAt(c, element, from, t.target)});
    return out;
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
