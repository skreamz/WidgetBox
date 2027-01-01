// TestDriver: works a window through the public event queue, for an app's own tests.
#include "widgetbox/test_driver.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <locale>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "access_tree_builder.hpp"
#include "animation_detail.hpp"
#include "tree_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

using detail::AccessTreeBuilder;
using detail::within;

// What the call does with its target.
enum class TestDriver::Aim : std::uint8_t {
    Act,   // a press or a touch: enabled, scrolled into view, nothing on top of it
    Swipe,  // a swipe's start: as Act, perhaps disabled where a ScrollArea around it scrolls
    Look,  // a hover or the wheel: as Act, perhaps disabled
    Drop,  // a drag's end before the press: scrolled into view, perhaps disabled
    Held,  // a move with a button down: as it is, some of it showing
};

namespace {

constexpr double kFrame = 1.0 / 60;
constexpr int kSettleFrames = 120;  // 2 s
// The ids of the driver's fingers: with the touch bit of the SDL backend, so none is the mouse's 0.
constexpr std::uint64_t kFirstFinger = (std::uint64_t{1} << 63) | 1;
constexpr float kPinchReach = 50;  // from the middle of a pinch to each finger at its start

// What an error calls w: its accessible name, else its tag, else its type.
std::string nameOf(const Widget& w) {
    std::string name;
    AccessTreeBuilder::nameInto(w, name);
    if (name.empty()) name = w.tag();
    if (name.empty()) name = w.typeName();
    return name;
}

Window* findWindow(const Context& c, WindowId id) {
    for (Window* w : c.windows())
        if (w->id() == id) return w;
    return nullptr;
}

// The widget with this serial that is not awaiting removal, in any window of c.
Widget* findSerial(const Context& c, std::uint64_t serial) {
    for (Window* win : c.windows())
        for (Widget* top : {&win->root(), &win->overlay()}) {
            if (top->serial() == serial) return top;
            for (Widget* w : top->findChildren())
                if (w->serial() == serial) return w;
        }
    return nullptr;
}

// For w itself, or for a part of it called `name`.
void checkShown(const Widget& w, const std::string& name, bool part) {
    for (const Widget* x = &w; x; x = x->parent()) {
        if (x->visible()) continue;
        if (x == &w && !part) throw TestDriverError(name + " is hidden");
        throw TestDriverError(name + " is hidden, because " + nameOf(*x) + " around it is hidden");
    }
}

void checkEnabled(const Widget& w, const std::string& name, bool part) {
    if (w.enabled()) return;
    // The outermost disabled widget: enabled() counts the ancestors.
    const Widget* off = &w;
    while (off->parent() && !off->parent()->enabled()) off = off->parent();
    if (off == &w && !part) throw TestDriverError(name + " is disabled");
    throw TestDriverError(name + " is disabled, because " + nameOf(*off) + " around it is disabled");
}

// Whether a finger that comes down on w, which is disabled, may still scroll something around it
// (a find bar shields its editor: Window::armTouchScroll).
bool scrollsAround(const Widget& w) {
    for (const Widget* x = &w; x && !dynamic_cast<const TextFindBar*>(x); x = x->parent())
        if (x->enabled() && dynamic_cast<const ScrollArea*>(x)) return true;
    return false;
}

// Whether a ScrollArea from w up is scrolling by itself.
bool scrolling(const Widget* w) {
    for (const Widget* x = w; x; x = x->parent())
        if (const auto* s = dynamic_cast<const ScrollArea*>(x); s && (s->flinging() || s->scrollAnimating()))
            return true;
    return false;
}

// What the pointer hits where w is: w, or the one that holds it when w is not hit-test visible (a Label).
const Widget* standIn(const Widget& w) {
    const Widget* x = &w;
    while (x && !x->hitTestVisible()) x = x->parent();
    return x;
}

// Whether w or an ancestor ticks (Widget::startTicking), which moves it if at all in the next frame.
bool ticks(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (x->isTicking()) return true;
    return false;
}

// A point where `part` of w shows, a box in w's own frame, as visibleBounds() is, and that `good`
// accepts: its centre if possible. That may be outside what shows of a rotated widget (or one in a
// rotated clip), or be refused: then the middle of the points of a grid that will do, or if that will
// not, the one nearest to it.
std::optional<Vec2> visiblePoint(const Widget& w, Rect part, const std::function<bool(Vec2)>& good) {
    const Rect box = part.intersect(w.visibleBounds());
    if (box.empty()) return std::nullopt;
    const auto fits = [&](Vec2 p) { return w.visibleAt(p) && good(p); };
    if (const Vec2 p = w.mapToWindow(box.center()); fits(p)) return p;
    for (const int n : {8, 64}) {
        Vec2 sum{};
        std::vector<Vec2> found;
        for (int i = 0; i < n * n; ++i) {
            const Vec2 at{(static_cast<float>(i % n) + 0.5f) / static_cast<float>(n),
                          (static_cast<float>(i / n) + 0.5f) / static_cast<float>(n)};
            const Vec2 p = w.mapToWindow({box.x + at.x * box.w, box.y + at.y * box.h});
            if (!fits(p)) continue;
            sum = sum + p;
            found.push_back(p);
        }
        if (found.empty()) continue;
        const Vec2 middle = sum * (1.f / static_cast<float>(found.size()));
        if (fits(middle)) return middle;
        return *std::ranges::min_element(found, {}, [&](Vec2 p) { return std::hypot(p.x - middle.x, p.y - middle.y); });
    }
    return std::nullopt;
}

// What to do about a part that its own view does not show.
std::string howToShow(const Widget& view) {
    if (dynamic_cast<const TabBar*>(&view))
        return "choose it from the overflow menu of " + nameOf(view) + ", or call setCurrent";
    const Widget* scrolls = &view;
    // The header follows its table's scrolling.
    if (dynamic_cast<const TableHeader*>(&view))
        while (scrolls->parent() && !dynamic_cast<const TableView*>(scrolls)) scrolls = scrolls->parent();
    return "scroll " + nameOf(*scrolls) + " to it first";
}

// Whether a press on w does something of its own, disabled or not. A Button that takes no focus offers
// no action in its description, but its role says what it is.
bool actsOnPress(const Widget& w) {
    if (w.interactive() || w.isFocusable()) return true;
    AccessInfo info;
    w.describeAccessibilityInto(info);  // user code
    if (info.actions.has(AccessAction::Activate)) return true;
    switch (info.role) {
    case AccessRole::Button:
    case AccessRole::Checkbox:
    case AccessRole::Radio:
    case AccessRole::Switch:
    case AccessRole::Slider:
    case AccessRole::SpinButton:
    case AccessRole::TextField:
    case AccessRole::TextArea:
    case AccessRole::ComboBox:
    case AccessRole::List:
    case AccessRole::Tree:
    case AccessRole::Table:
    case AccessRole::Grid:
    case AccessRole::TabList:
    case AccessRole::MenuItem:
    case AccessRole::Link:
    case AccessRole::Splitter: return true;
    default: return false;
    }
}

Rect drawnRect(const Widget& w) { return w.mapRectToWindow(w.bounds()); }

// ---- Finding ----

// The window as a screen reader would get it now, and its nodes with a name in reading order.
// Described afresh each time: the Context has a tree only for an active reader, and that one is as
// old as the last update. A test asks right after it changed something, and one description costs
// it little.
struct Described {
    // First, so last to go: a description is user code, and what it removes stays until the end.
    Context::DispatchGuard guard;
    AccessTree tree;
    std::vector<const AccessNode*> named;

    Described(Context& c, Window& w) : guard(c), tree(c) {
        AccessTreeBuilder::describeOnce(tree, w);
        add(tree.root(w.id()), w);
    }
    std::vector<const AccessNode*> called(std::string_view name, std::optional<AccessRole> role) const {
        std::vector<const AccessNode*> found;
        for (const AccessNode* n : named)
            if (n->info.name == name && (!role || n->info.role == *role)) found.push_back(n);
        return found;
    }

private:
    void add(const AccessNode* n, const Window& w) {
        if (!n) return;
        const Widget* const owner = AccessTreeBuilder::ownerOf(tree, n->id);
        if (!owner || owner->window() != &w) return;  // a world screen's
        if (!n->info.name.empty()) named.push_back(n);
        for (const AccessNodeId& c : n->children) add(tree.node(c), w);
    }
};

// What labels a control or holds it, and so may share its name.
bool stepsBack(AccessRole r) {
    switch (r) {
    case AccessRole::Text:
    case AccessRole::Heading:
    case AccessRole::Generic:
    case AccessRole::Group:
    case AccessRole::Image:
    case AccessRole::Tooltip:
    case AccessRole::Row:
    case AccessRole::TabPanel:
    case AccessRole::Menu:
    case AccessRole::Dialog:
    case AccessRole::Window:
    case AccessRole::ScrollArea: return true;
    default: return false;
    }
}

// A name for a message: on one line, and cut when it is long.
std::string quoted(std::string_view name) {
    constexpr std::size_t kLongest = 40;
    std::size_t end = name.size();
    if (end > kLongest) {
        end = kLongest;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
    }
    std::string out = "\"";
    for (const char c : name.substr(0, end)) out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    out += end < name.size() ? "...\"" : "\"";
    return out;
}

std::string roleAndName(const AccessNode& n) {
    return std::string(accessRoleName(n.info.role)) + " " + quoted(n.info.name);
}

// Where something shows, from its rect in the window.
std::string placeText(Rect r) {
    if (r.empty()) return " out of view";
    const auto whole = [](float v) { return std::to_string(std::lround(v)); };
    return " at (" + whole(r.x) + ", " + whole(r.y) + ") " + whole(r.w) + " x " + whole(r.h);
}

std::string listed(const std::vector<std::string>& things) {
    constexpr std::size_t kMost = 30;
    std::string out;
    for (std::size_t i = 0; i < things.size() && i < kMost; ++i) {
        if (i > 0) out += ", ";
        out += things[i];
    }
    if (things.size() > kMost) out += " and " + std::to_string(things.size() - kMost) + " more";
    return out;
}

std::string listed(const std::vector<const AccessNode*>& nodes) {
    std::vector<std::string> things;
    for (const AccessNode* n : nodes) things.push_back(roleAndName(*n) + placeText(n->rect));
    return listed(things);
}

// Each text once, in the order they came.
void addOnce(std::vector<std::string>& to, std::set<std::string>& seen, std::string text) {
    if (seen.insert(text).second) to.push_back(std::move(text));
}

std::string numberText(double v) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << v;
    return out.str();
}

std::string secondsText(double s) { return numberText(s) + " s"; }

void checkSeconds(const char* call, double s) {
    if (std::isfinite(s) && s >= 0) return;
    throw TestDriverError(std::string(call) + " needs a time that is finite and not negative, not " + secondsText(s));
}

void ignoringErrors(const std::function<void()>& act) {
    try {
        act();
    } catch (...) {
    }
}

// Runs `act`. If it throws, runs `undo` and throws on: the first error is the one to report.
void orUndo(const std::function<void()>& act, const std::function<void()>& undo) {
    try {
        act();
    } catch (...) {
        ignoringErrors(undo);
        throw;
    }
}

}  // namespace

// ---- TestTarget ----

TestTarget::TestTarget(Widget& w)
    : kind_(Kind::Widget), ctx_(w.context()), serial_(w.serial()), name_(nameOf(w)) {}

TestTarget::TestTarget(Vec2 point) : point_(point) {}

TestTarget::TestTarget(Rect area) : point_(area.center()) {}

Widget* TestTarget::widget() const {
    Widget* const w = kind_ != Kind::Point && ctx_ ? findSerial(*ctx_, serial_) : nullptr;
    return w && (kind_ != Kind::Part || partIn(*w) > 0) ? w : nullptr;
}

std::uint32_t TestTarget::partIn(const Widget& owner) const {
    if (item_) return AccessTreeBuilder::partOf(owner, *item_);
    const bool same = AccessTreeBuilder::partsChangeOf(owner) == partsChange_;
    return same && AccessTreeBuilder::partInRange(owner, part_) ? part_ : 0;
}

Rect TestTarget::boxIn(const Widget& w) const {
    if (kind_ != Kind::Part) return w.bounds();
    const std::uint32_t part = partIn(w);
    return part > 0 ? AccessTreeBuilder::partRect(w, part) : Rect{};
}

std::string TestTarget::nameIn(const Widget& w) const { return kind_ == Kind::Part ? name_ : nameOf(w); }

// ---- TestDriver ----

TestDriver::TestDriver(Window& window) : ctx_(&window.context()), id_(window.id()) {
    if (!AccessTreeBuilder::isOsWindow(window))
        throw TestDriverError(
            "a TestDriver cannot drive a drag preview's window or a WorldScreen's, whose input does not come from the "
            "event queue");
}

Window& TestDriver::window() const {
    if (Window* w = findWindow(*ctx_, id_)) return *w;
    throw TestDriverError("the driven window is gone");
}

// ---- TestDriver: finding by name and tag ----

TestTarget TestDriver::findOne(std::string_view name, std::optional<AccessRole> role) const {
    Window& win = window();
    if (name.empty()) throw TestDriverError("find needs a name, not an empty text");
    std::string owner;
    // A description is user code: it may give the parts other numbers than those described.
    for (int tries = 0; tries < 5; ++tries) {
        const Described now(*ctx_, win);
        std::vector<const AccessNode*> found = now.called(name, role);
        // A dialog and its title are one thing: the title, a part of the dialog, is not a second one.
        std::erase_if(found, [all = found](const AccessNode* n) {
            return n->info.role == AccessRole::Heading && n->id.part > 0 &&
                   std::ranges::any_of(all, [n](const AccessNode* o) {
                       return o->id == AccessNodeId{n->id.widget, 0};
                   });
        });
        if (found.size() > 1 && std::ranges::count_if(found, [](auto* n) { return !stepsBack(n->info.role); }) == 1)
            std::erase_if(found, [](auto* n) { return stepsBack(n->info.role); });
        const std::string with = role ? " with the role " + std::string(accessRoleName(*role)) : "";
        if (found.size() > 1)
            throw TestDriverError(std::to_string(found.size()) + " things" + with + " are called " + quoted(name) +
                                  ": " + listed(found));
        if (found.empty()) {
            if (const auto others = now.called(name, std::nullopt); !others.empty())
                throw TestDriverError("nothing" + with + " is called " + quoted(name) + "; what has that name: " +
                                      listed(others));
            std::vector<std::string> names;
            std::set<std::string> seen;
            for (const AccessNode* n : now.named) addOnce(names, seen, roleAndName(*n));
            throw TestDriverError("nothing is called " + quoted(name) +
                                  (names.empty() ? ", and nothing here has a name"
                                                 : "; what is here: " + listed(names)));
        }
        const AccessNode& n = *found.front();
        Widget& w = *AccessTreeBuilder::ownerOf(now.tree, n.id);
        TestTarget t(w);
        if (n.id.part == 0) return t;
        t.name_ = n.info.name;
        owner = nameOf(w);
        if (!AccessTreeBuilder::partsDescribed(now.tree, n.id)) continue;
        t.kind_ = TestTarget::Kind::Part;
        t.part_ = n.id.part;
        t.partsChange_ = n.partsChange;
        t.item_ = AccessTreeBuilder::partTarget(now.tree, n.id);
        return t;
    }
    throw TestDriverError(std::string(name) + " cannot be found for certain: describing the window changes the parts " +
                          "of " + owner + " each time");
}

TestTarget TestDriver::find(std::string_view name) const { return findOne(name, std::nullopt); }

TestTarget TestDriver::find(std::string_view name, AccessRole role) const { return findOne(name, role); }

bool TestDriver::exists(std::string_view name) const {
    Window& win = window();
    return !Described(*ctx_, win).called(name, std::nullopt).empty();
}

bool TestDriver::exists(std::string_view name, AccessRole role) const {
    Window& win = window();
    return !Described(*ctx_, win).called(name, role).empty();
}

Widget& TestDriver::findByTag(std::string_view tag) const {
    Window& win = window();
    if (tag.empty()) throw TestDriverError("findByTag needs a tag, not an empty text");
    std::vector<Widget*> found;
    std::vector<std::string> tags;
    std::set<std::string> seen;
    const auto look = [&](Widget& w) {
        if (w.tag() == tag) found.push_back(&w);
        if (!w.tag().empty()) addOnce(tags, seen, quoted(w.tag()));
    };
    for (Widget* top : {&win.root(), &win.overlay()}) {
        look(*top);
        for (Widget* w : top->findChildren()) look(*w);
    }
    if (found.empty())
        throw TestDriverError("no widget has the tag " + quoted(tag) +
                              (tags.empty() ? ", and no widget here has one" : "; the tags here: " + listed(tags)));
    if (found.size() > 1) {
        std::vector<std::string> things;
        for (const Widget* w : found)
            things.push_back(std::string(w->typeName()) + " " + quoted(nameOf(*w)) +
                             placeText(w->mapRectToWindow(w->visibleBounds())));
        throw TestDriverError(std::to_string(found.size()) + " widgets have the tag " + quoted(tag) + ": " +
                              listed(things));
    }
    return *found.front();
}

// ---- TestDriver: finding the point ----

Widget& TestDriver::widgetOf(const TestTarget& at) const {
    const Window& win = window();
    Widget* const w = at.widget();
    if (!w && at.kind_ == TestTarget::Kind::Part && findSerial(*ctx_, at.serial_))
        throw TestDriverError(at.name_ + " is gone: it was removed or is no longer shown");
    if (!w && at.ctx_) throw TestDriverError(at.name_ + " is gone: it was destroyed or removed");
    if (!w || w->window() != &win) throw TestDriverError(at.name_ + " is not in this window");
    return *w;
}

Rect TestDriver::targetRect(const TestTarget& at) const {
    const Widget& w = widgetOf(at);
    return w.mapRectToWindow(at.boxIn(w));
}

// Runs updates until the target stays where it is: of 0 s, then frames while something moves it, 2 s
// at most; false when it still moves then. `scrollsOnly`: waits for scrolling alone, for such a one.
bool TestDriver::settle(const TestTarget& at, bool scrollsOnly) {
    Rect was = targetRect(at);
    bool moved = false;
    // The second one only when the first laid it out elsewhere.
    for (int i = 0; i < 2 && (i == 0 || moved); ++i) {
        frame(0);
        const Rect now = targetRect(at);
        moved = !(now == was);
        was = now;
    }
    bool look = ticks(widgetOf(at));
    const auto wait = [&] {
        const Widget& w = widgetOf(at);
        // A part moves with its own view's scrolling too.
        return scrolling(at.kind_ == TestTarget::Kind::Part ? &w : w.parent()) ||
               (!scrollsOnly && (moved || look || detail::mayMove(w)));
    };
    for (int i = 0; wait(); ++i) {
        if (i == kSettleFrames) return false;
        frame(kFrame);
        const Rect now = targetRect(at);
        moved = !(now == was);
        was = now;
        look = false;
    }
    return true;
}

// A found part, looked up once for all the points of a search: finding a widget walks the whole window.
struct TestDriver::Part {
    // First, so last to go: a description is user code (actsOnPress), and what it removes stays until
    // the end. It may change what the number means: a press asks again, with a new Part, before it lands.
    Context::DispatchGuard guard;
    const Window& win;
    const Widget& w;
    std::uint32_t number;
    PointerType type;
    mutable std::unordered_map<const Widget*, bool> acts;  // each widget is described once

    Part(const TestDriver& d, const TestTarget& at, PointerType t)
        : guard(*d.ctx_), win(d.window()), w(d.widgetOf(at)), number(at.partIn(w)), type(t) {}

    // What takes a press at p inside the part, in place of the part: a button in a row, an open editor.
    // Null when nothing does, or p is not on the part.
    const Widget* controlAt(Vec2 p) const {
        const Widget* const hit = win.widgetAt(p, type);
        if (!hit || !within(hit, w) || !AccessTreeBuilder::partHolds(w, number, *hit)) return nullptr;
        for (const Widget* x = hit; x && x != &w; x = x->parent()) {  // a description may move it away
            const auto [known, added] = acts.try_emplace(x, false);
            if (added) known->second = actsOnPress(*x);
            if (known->second) return x;
        }
        return nullptr;
    }

    // Whether the pointer at p is on the part itself, not on something else its widget has there.
    // `press`: nor on a control in it.
    bool takes(Vec2 p, bool press) const {
        const std::optional<Vec2> own = w.mapFromWindow(p);
        return own && AccessTreeBuilder::partTakesPress(w, number, *own, type) && !(press && controlAt(p));
    }
};

// The middle of the part of the widget that shows; a point as it is. For a part of a widget, a point
// where `how` reaches the part: a drop and a move with the button down press nothing, so any will do.
Vec2 TestDriver::shownPoint(const TestTarget& at, Aim how, PointerType type) const {
    if (at.kind_ == TestTarget::Kind::Point) return at.point_;
    const auto any = [](Vec2) { return true; };
    if (at.kind_ == TestTarget::Kind::Part && (how == Aim::Act || how == Aim::Look)) {
        const Part part(*this, at, type);
        const Widget& w = part.w;
        const Rect box = at.boxIn(w);
        if (const auto p = visiblePoint(w, box, [&](Vec2 q) { return part.takes(q, how == Aim::Act); })) return *p;
        // Why not, where it does show.
        if (const auto p = visiblePoint(w, box, [&](Vec2 q) { return part.takes(q, false); }))
            if (const Widget* control = part.controlAt(*p))
                throw TestDriverError("a press on " + at.name_ + " lands on " + nameOf(*control) +
                                      " in it, wherever it shows");
        if (visiblePoint(w, box, any))
            throw TestDriverError(at.name_ + " shows only where a press on it goes to something else of " + nameOf(w) +
                                  ": " + howToShow(w));
    }
    const Widget& w = widgetOf(at);
    if (const std::optional<Vec2> p = visiblePoint(w, at.boxIn(w), any)) return *p;
    throw TestDriverError(at.nameIn(w) + " is out of view, and scrolling does not bring it in");
}

// Makes the target ready for `how` and gives the point to use, in layout units.
Vec2 TestDriver::aim(const TestTarget& at, Aim how, PointerType type) {
    const bool swipe = how == Aim::Swipe;
    if (swipe) how = Aim::Act;
    const Window& win = window();
    if (at.kind_ == TestTarget::Kind::Point) {
        if (!std::isfinite(at.point_.x) || !std::isfinite(at.point_.y))
            throw TestDriverError("the point to use is not finite");
        if (const Size s = win.layoutSize(); type == PointerType::Touch && (at.point_.x < 0 || at.point_.y < 0 ||
                                                                            at.point_.x > s.w || at.point_.y > s.h))
            throw TestDriverError("the point to touch, (" + numberText(at.point_.x) + ", " + numberText(at.point_.y) +
                                  "), is outside the window, which is " + numberText(s.w) + " x " + numberText(s.h));
        return at.point_;
    }
    if (detail::InputBlockHook::blocked(win))
        throw TestDriverError(at.name_ + " cannot be reached: a system dialog is open over the window");
    const bool part = at.kind_ == TestTarget::Kind::Part;
    const auto check = [&] {
        const Widget& w = widgetOf(at);
        const std::string name = at.nameIn(w);
        checkShown(w, name, part);
        if (how == Aim::Act && !(swipe && scrollsAround(w))) checkEnabled(w, name, part);
        if (!at.boxIn(w).empty()) return;
        throw TestDriverError(name + (part ? " is out of view: " + howToShow(w) : " has no size"));
    };
    const bool rests = settle(at);
    check();
    if (how != Aim::Held) {
        Widget& w = widgetOf(at);
        if (part) AccessTreeBuilder::revealPart(w, at.partIn(w));
        else w.scrollIntoView();
        settle(at, !rests);
        check();
    }
    if (part && how == Aim::Act) {
        // One of its own, as a day a Calendar does not offer.
        const Widget& w = widgetOf(at);
        AccessInfo info;
        AccessTreeBuilder::describePartNow(*ctx_, w, at.partIn(w), info);
        if (info.states.disabled) throw TestDriverError(at.name_ + " is disabled");
    }
    const Vec2 p = shownPoint(at, how, type);
    if (how == Aim::Act || how == Aim::Look) checkReached(at, p, type);
    return p;
}

// Whether a pointer that hits `hit` reaches the target, which is w or a part of it.
bool TestDriver::reaches(const TestTarget& at, const Widget& w, const Widget* hit) {
    if (!hit) return false;
    if (within(hit, w) &&
        (at.kind_ != TestTarget::Kind::Part || AccessTreeBuilder::partHolds(w, at.partIn(w), *hit)))
        return true;
    return hit != &w && hit == standIn(w);
}

// Throws unless the pointer at p reaches the target. `dragged`: what a drag to it takes along. When
// that, or what holds it, lies over the target now, gives the one that does: the drag must move it
// away. Else null.
Widget* TestDriver::checkReached(const TestTarget& at, Vec2 p, PointerType type, Widget* dragged) const {
    if (at.kind_ == TestTarget::Kind::Point) return nullptr;
    const Window& win = window();
    const Widget& w = widgetOf(at);
    const Widget* const hit = win.widgetAt(p, type);
    if (reaches(at, w, hit)) return nullptr;
    if (const Widget* modal = win.modal(); modal && !within(&w, *modal) && (!hit || within(hit, *modal)))
        throw TestDriverError(at.nameIn(w) + " is behind " + nameOf(*modal) + ", which is modal");
    if (!hit) {
        if (!standIn(w)) return nullptr;  // a Label on nothing: the pointer hits nothing there either
        throw TestDriverError(at.nameIn(w) + " does not take " +
                              (type == PointerType::Touch ? "a finger" : "the mouse") + " now, though it shows");
    }
    // Part of what holds the dragged widget and not the target (a floating dock window).
    for (Widget* x = dragged; x && !within(&w, *x); x = x->parent())
        if (within(hit, *x)) return x;
    throw TestDriverError(at.nameIn(w) + " is covered by " + nameOf(*hit));
}

// Throws unless a press at p, where the pointer is or comes down now, acts on the target.
void TestDriver::checkPress(const TestTarget& at, Vec2 p, PointerType type, bool swipe) const {
    checkReached(at, p, type);
    // A press on a disabled widget goes to nobody, not to the one around it; a swipe may scroll.
    if (at.kind_ != TestTarget::Kind::Point)
        if (const Widget* hit = window().widgetAt(p, type); hit && !hit->enabled() && !(swipe && scrollsAround(*hit)))
            throw TestDriverError("a press on " + at.nameIn(widgetOf(at)) + " lands on " + nameOf(*hit) +
                                  " in it, which is disabled");
}

void TestDriver::checkNotHeld() const {
    window();  // a button held when the window went is of no use to name
    if (held_) throw TestDriverError("a mouse button is already down: call release first");
}

// ---- TestDriver: events and time ----

void TestDriver::frame(double seconds) {
    if (ctx_->dispatching()) throw TestDriverError("a TestDriver cannot be used from inside an update");
    if (const auto run = frame_) (*run)(seconds);  // held here: it may call setFrame
    else ctx_->update(seconds);
}

// The Context drops an event for a window that is gone, so the rest of a click whose press closed
// the window goes nowhere.
void TestDriver::queue(Event e) {
    if (ctx_->dispatching()) throw TestDriverError("a TestDriver cannot be used from inside an update");
    // A US keyboard.
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->position == Key::Unknown) k->position = k->key;
    ctx_->queueEvent(id_, std::move(e));
}

void TestDriver::mouse(PointerAction action, Vec2 p, const Held& with, int clicks) {
    PointerEvent e{action, PointerType::Mouse, p * ctx_->userScale()};
    if (action != PointerAction::Move) e.button = with.button;
    e.clicks = clicks;
    e.mods = with.mods;
    queue(e);
    mouse_ = p;
    frame(0);
}

// Runs a part of a press. If it throws, the press is cancelled, so the button is up again.
void TestDriver::orCancel(const Held& with, const std::function<void()>& act) {
    orUndo(act, [&] { mouse(PointerAction::Cancel, mouse_, with); });
}

// Moves to p and presses `count` times; the last press stays down.
void TestDriver::pressAt(const TestTarget& at, Vec2 p, const Held& with, int count) {
    mouse(PointerAction::Move, p, with);
    if (at.kind_ == TestTarget::Kind::Part && !Part(*this, at, PointerType::Mouse).takes(p, true)) {
        // The mouse there brought something up in it, or moved it: another point, once.
        p = shownPoint(at, Aim::Act, PointerType::Mouse);
        mouse(PointerAction::Move, p, with);
        if (!Part(*this, at, PointerType::Mouse).takes(p, true))
            throw TestDriverError("a press on " + at.name_ + " would miss it: it changes as the mouse comes to it");
    }
    checkPress(at, p, PointerType::Mouse);  // the move may have opened, moved or closed something
    orCancel(with, [&] {
        for (int i = 1; i <= std::max(count, 1); ++i) {
            if (i > 1) mouse(PointerAction::Up, p, with);
            mouse(PointerAction::Down, p, with, i);
        }
    });
}

void TestDriver::glide(Vec2 to, int steps, const Held& with) {
    const Vec2 from = mouse_;
    const int n = std::max(steps, 1);
    for (int i = 1; i < n; ++i)
        mouse(PointerAction::Move, from + (to - from) * (static_cast<float>(i) / static_cast<float>(n)), with);
    mouse(PointerAction::Move, to, with);
}

Modifiers TestDriver::resolved(Modifiers mods) const {
    if (mods.primary) (primaryIsCmd(ctx_->appleModifiers()) ? mods.super : mods.ctrl) = true;
    return mods;
}

// ---- TestDriver: the mouse ----

void TestDriver::click(const TestTarget& at, TestClick how) {
    checkNotHeld();
    const Vec2 p = aim(at, Aim::Act, PointerType::Mouse);
    const Held with{how.button, resolved(how.mods)};
    pressAt(at, p, with, how.count);
    orCancel(with, [&] { mouse(PointerAction::Up, mouse_, with); });
}

void TestDriver::doubleClick(const TestTarget& at, Modifiers mods) {
    click(at, {.button = 0, .mods = mods, .count = 2});
}

void TestDriver::rightClick(const TestTarget& at, Modifiers mods) {
    click(at, {.button = 2, .mods = mods, .count = 1});
}

void TestDriver::hover(const TestTarget& at) {
    if (held_) return moveTo(at);
    mouse(PointerAction::Move, aim(at, Aim::Look, PointerType::Mouse), {});
}

void TestDriver::press(const TestTarget& at, TestClick how) {
    checkNotHeld();
    const Vec2 p = aim(at, Aim::Act, PointerType::Mouse);
    const Held with{how.button, resolved(how.mods)};
    pressAt(at, p, with, how.count);
    held_ = with;
}

void TestDriver::moveTo(const TestTarget& at) {
    const Vec2 p = aim(at, held_ ? Aim::Held : Aim::Act, PointerType::Mouse);
    if (held_) glide(p, TestDrag{}.steps, *held_);
    else mouse(PointerAction::Move, p, {});
}

void TestDriver::release() {
    window();
    if (!held_) throw TestDriverError("no mouse button is down to release: call press first");
    const Held with = *std::exchange(held_, std::nullopt);
    orCancel(with, [&] { mouse(PointerAction::Up, mouse_, with); });
}

// The points a drag or a swipe goes from and to, once both show.
std::pair<Vec2, Vec2> TestDriver::ends(const TestTarget& from, const TestTarget& to, PointerType type) {
    const bool touch = type == PointerType::Touch;
    aim(to, Aim::Drop, type);
    aim(from, touch ? Aim::Swipe : Aim::Act, type);
    // Showing `from` may have scrolled `to` away.
    if (to.kind_ != TestTarget::Kind::Point) {
        settle(to);
        if (const Widget& w = widgetOf(to); to.boxIn(w).intersect(w.visibleBounds()).empty())
            throw TestDriverError(to.nameIn(w) + " does not show at the same time as " +
                                  (from.widget() ? from.nameIn(widgetOf(from))
                                                 : std::string("the start of the ") + (touch ? "swipe" : "drag")) +
                                  (touch ? ", so no finger can go from one to the other"
                                         : ", so nothing can be dragged between them"));
    }
    return {shownPoint(from, Aim::Act, type), shownPoint(to, Aim::Drop, type)};
}

void TestDriver::drag(const TestTarget& from, const TestTarget& to, TestDrag how) {
    checkNotHeld();
    const auto [a, b] = ends(from, to, PointerType::Mouse);
    const Widget* const over = checkReached(to, b, PointerType::Mouse, window().widgetAt(a));
    const std::uint64_t holder = over ? over->serial() : 0;
    const Held with{how.button, resolved(how.mods)};
    pressAt(from, a, with, 1);
    orCancel(with, [&] {
        const Widget* held = holder ? findSerial(*ctx_, holder) : nullptr;
        const Rect was = held ? drawnRect(*held) : Rect{};
        const auto stays = [&] {
            const Rect now = drawnRect(*held);
            return now.x == was.x && now.y == was.y;  // it may have another size
        };
        glide(b, how.steps, with);
        // What held the dragged widget still lies over the target. A drag and drop then ends on it
        // wherever it is; any other drag is meant to move it along.
        held = holder ? findSerial(*ctx_, holder) : nullptr;
        const Widget* const hit = held ? window().widgetAt(b) : nullptr;
        const Widget* const target = to.widget();
        if (hit && target && within(hit, *held) && !within(hit, *target) && (ctx_->dragActive() || stays()))
            throw TestDriverError(to.nameIn(*target) + " is covered by " + nameOf(*hit) +
                                  ", which the drag does not move away");
        mouse(PointerAction::Up, b, with);
    });
}

void TestDriver::wheel(const TestTarget& at, Vec2 notches, Modifiers mods) {
    const Vec2 p = aim(at, held_ ? Aim::Held : Aim::Look, PointerType::Mouse);
    // The turn itself can't say them: the Context takes them from the move.
    Held with = held_.value_or(Held{});
    const Modifiers more = resolved(mods);
    with.mods.shift = with.mods.shift || more.shift;
    with.mods.ctrl = with.mods.ctrl || more.ctrl;
    with.mods.alt = with.mods.alt || more.alt;
    with.mods.super = with.mods.super || more.super;
    mouse(PointerAction::Move, p, with);
    queue(ScrollEvent{p * ctx_->userScale(), notches});
    frame(0);
}

// ---- TestDriver: touch ----

// Queues a finger's event.
void TestDriver::finger(PointerAction action, std::size_t which, Vec2 p) {
    PointerEvent e{action, PointerType::Touch, p * ctx_->userScale()};
    e.pointerId = kFirstFinger + which;
    // Counted here, as the mouse's: two taps are never a double tap by the window's count.
    if (action == PointerAction::Down) e.clicks = 1;
    queue(e);
    fingers_[which] = p;
}

// Lifts a finger where it is. It counts as down until the event went through: a handler of an Up that
// throws leaves the window holding the finger, which then needs a Cancel.
void TestDriver::lift(std::size_t which) {
    finger(PointerAction::Up, which, *fingers_[which]);
    frame(0);
    fingers_[which].reset();
}

// Runs a part of a gesture. If it throws, the fingers that are down are lifted by a Cancel.
void TestDriver::orLift(const std::function<void()>& act) {
    orUndo(act, [&] {
        for (std::size_t i = 0; i < fingers_.size(); ++i)
            if (fingers_[i]) {
                finger(PointerAction::Cancel, i, *fingers_[i]);
                fingers_[i].reset();
            }
        // A handler that throws ends its update, and what is queued after its event waits for the next
        // one: until one goes through, which has then delivered them all.
        bool through = false;
        for (int i = 0; i < 16 && !through; ++i)
            ignoringErrors([&] {
                frame(0);
                through = true;
            });
    });
}

// Whether a touch at p might make a double tap with the last one. Then lets the time for that pass.
// Where a recogniser gets the touch the distance does not count: it measures in its widget's own
// units, which a transform may change between the two.
bool TestDriver::apartFromLast(Vec2 p) {
    if (!lastTouch_) return false;
    const GestureSettings& g = ctx_->gestureSettings();
    const double left = lastTouch_->lifted + g.doubleTapSeconds - ctx_->time();
    if (left < 0) return false;
    bool counts = std::hypot(p.x - lastTouch_->at.x, p.y - lastTouch_->at.y) <= g.doubleTapSlop;
    for (const Widget* w = window().widgetAt(p, PointerType::Touch); w && !counts; w = w->parent())
        counts = !w->gestures().empty();
    if (!counts) return false;
    run(left + kFrame, nullptr);  // past it: a second tap just then still counts
    return true;
}

// Whether a finger that goes from a to b is no tap for anything there: it passes the slop in the units
// of the window and of each widget under a.
bool TestDriver::passesSlop(Vec2 a, Vec2 b) const {
    const float slop = ctx_->gestureSettings().touchSlop;
    if (std::hypot(b.x - a.x, b.y - a.y) <= slop) return false;
    for (const Widget* w = window().widgetAt(a, PointerType::Touch); w; w = w->parent()) {
        const std::optional<Vec2> from = w->mapFromWindow(a), to = w->mapFromWindow(b);
        if (from && to && std::hypot(to->x - from->x, to->y - from->y) <= slop) return false;
    }
    return true;
}

// Puts one finger down at `at` after making it ready, runs `held` and lifts the finger.
void TestDriver::touch(const TestTarget& at, const std::function<void()>& held) {
    Vec2 p = aim(at, Aim::Act, PointerType::Touch);
    if (apartFromLast(p)) p = aim(at, Aim::Act, PointerType::Touch);
    touchFrom(at, p, std::nullopt, [&](Vec2) { held(); });
}

// The same from p, once ready. `held` gets where the finger came down, and moves it to `to` if set.
void TestDriver::touchFrom(const TestTarget& at, Vec2 p, std::optional<Vec2> to,
                           const std::function<void(Vec2)>& held) {
    if (at.kind_ == TestTarget::Kind::Part && !Part(*this, at, PointerType::Touch).takes(p, true)) {
        // Looking at it changed it: another point, once.
        p = shownPoint(at, Aim::Act, PointerType::Touch);
        if (!Part(*this, at, PointerType::Touch).takes(p, true))
            throw TestDriverError("a press on " + at.name_ + " would miss it: it changes each time it is looked at");
    }
    checkPress(at, p, PointerType::Touch, to.has_value());
    const bool tap = !to || !passesSlop(p, *to);
    orLift([&] {
        finger(PointerAction::Down, 0, p);
        frame(0);
        held(p);
        if (tap) lastTouch_ = {p, ctx_->time()};
        lift(0);
    });
}

void TestDriver::tap(const TestTarget& at) {
    touch(at, [] {});
}

void TestDriver::longPress(const TestTarget& at) {
    touch(at, [&] { run(ctx_->gestureSettings().longPressSeconds, nullptr); });
}

void TestDriver::swipe(const TestTarget& from, const TestTarget& to, double seconds) {
    checkSeconds("swipe", seconds);
    auto [a, b] = ends(from, to, PointerType::Touch);
    if (!passesSlop(a, b) && apartFromLast(a)) std::tie(a, b) = ends(from, to, PointerType::Touch);
    touchFrom(from, a, b, [&, end = b](Vec2 start) {
        run(seconds, nullptr, [&](float done) {
            finger(PointerAction::Move, 0, done < 1 ? start + (end - start) * done : end);
        });
    });
}

// From the middle of a pinch at `at` to its second finger as it goes down; the first is opposite. Both
// must land on the target, and stay in the window as the pinch opens.
Vec2 TestDriver::pinchReach(const TestTarget& at, Vec2 middle, float scale) const {
    const Window& win = window();
    const Size s = win.layoutSize();
    const float roomX = std::min(middle.x, s.w - middle.x), roomY = std::min(middle.y, s.h - middle.y);
    const float widest = std::max(scale, 1.f);
    const auto moves = [&](float r) { return 2 * r * std::abs(scale - 1) > ctx_->gestureSettings().touchSlop; };
    const auto lands = [&](Vec2 p) {
        if (at.kind_ == TestTarget::Kind::Point) return true;
        const Widget& w = widgetOf(at);
        const Widget* const hit = win.widgetAt(p, PointerType::Touch);
        if (!w.visibleAt(p) || !reaches(at, w, hit) || !hit->enabled()) return false;
        if (at.kind_ == TestTarget::Kind::Widget) return true;
        const std::optional<Vec2> own = w.mapFromWindow(p);
        return own && at.boxIn(w).contains(*own) && Part(*this, at, PointerType::Touch).takes(p, true);
    };
    for (float r = std::min(kPinchReach, std::max(roomX, roomY) / widest); r >= 1; r *= 0.9f) {
        // Closer together than usual, they must still move enough for a pinch, if this is to be one.
        if (moves(kPinchReach) && !moves(r)) break;
        for (const Vec2 d : {Vec2{r, 0}, Vec2{0, r}})
            if (r * widest <= (d.x > 0 ? roomX : roomY) && lands(middle - d) && lands(middle + d)) return d;
    }
    throw TestDriverError((at.kind_ == TestTarget::Kind::Point ? "the point" : at.nameIn(widgetOf(at))) +
                          " has no room around it for the two fingers of a pinch by " + numberText(scale));
}

void TestDriver::pinch(const TestTarget& at, float scale, double seconds) {
    checkSeconds("pinch", seconds);
    if (!std::isfinite(scale) || !(scale > 0))
        throw TestDriverError("pinch needs a scale that is finite and above 0, not " + numberText(scale));
    const Vec2 middle = aim(at, Aim::Act, PointerType::Touch);
    const Vec2 reach = pinchReach(at, middle, scale);
    orLift([&] {
        finger(PointerAction::Down, 0, middle - reach);
        frame(0);
        finger(PointerAction::Down, 1, middle + reach);
        frame(0);
        run(seconds, nullptr, [&](float done) {
            const Vec2 now = reach * (1 + (scale - 1) * done);
            finger(PointerAction::Move, 0, middle - now);
            finger(PointerAction::Move, 1, middle + now);
        });
        lift(0);
        lift(1);
    });
}

// ---- TestDriver: the gamepad ----

void TestDriver::connectPad(GamepadType type, int id) {
    window();
    if (ctx_->dispatching()) throw TestDriverError("a TestDriver cannot be used from inside an update");
    if (id == kVirtualGamepadId)
        throw TestDriverError("no pad can connect with the id " + std::to_string(id) +
                              ": it is that of the touch controls (kVirtualGamepadId)");
    ctx_->queueGamepadDevice({.gamepadId = id, .connected = true, .type = type, .name = "Test pad"});
    frame(0);
}

void TestDriver::pad(GamepadButton b, int id) {
    downUp(GamepadEvent{b, true, id}, GamepadEvent{b, false, id});
}

void TestDriver::padAxis(GamepadAxis a, float value, int id) { send(GamepadAxisEvent{a, value, id}); }

// ---- TestDriver: the keyboard ----

// Presses a key or a pad's button and lets go of it, also when the press throws.
void TestDriver::downUp(const Event& down, const Event& up) {
    window();
    const auto letGo = [&] {
        queue(up);
        frame(0);
    };
    queue(down);
    orUndo([&] { frame(0); }, letGo);
    letGo();
}

void TestDriver::key(Key k, Modifiers mods, Key position) {
    const Modifiers held = resolved(mods);
    downUp(KeyEvent{k, true, false, held, position}, KeyEvent{k, false, false, held, position});
}

void TestDriver::shortcut(std::string_view text) {
    const std::optional<Shortcut> s = Shortcut::parse(text);
    if (!s) throw TestDriverError("\"" + std::string(text) + "\" is not a shortcut: write it like \"Primary+Shift+S\"");
    key(s->key, {.shift = s->shift, .ctrl = s->ctrl, .alt = s->alt, .super = s->super, .primary = s->primary});
}

void TestDriver::type(std::string_view text) {
    window();
    for (std::size_t i = 0; i < text.size();) {
        // A character, with the marks, joiners and emoji modifiers that belong to it. CR LF is one.
        const std::size_t end = detail::nextGrapheme(text, i);
        const std::string_view one = text.substr(i, end - i);
        i = end;
        if (one == "\n" || one == "\r" || one == "\r\n" || one == "\t") {
            key(one == "\t" ? Key::Tab : Key::Enter);
            continue;
        }
        const Window& win = window();
        const Window* const reads = ctx_->inputRedirect() ? ctx_->inputRedirect() : &win;
        if (!reads->focusedWidget())
            throw TestDriverError("nothing has the keyboard focus, so \"" + std::string(one) +
                                  "\" cannot be typed: click a field first");
        queue(TextInputEvent{std::string(one)});
        frame(0);
    }
}

void TestDriver::send(Event e) {
    window();
    queue(std::move(e));
    frame(0);
}

// ---- TestDriver: time ----

// Frames until `seconds` have passed (one of 0 s for 0), or until `stop` holds after one. `input` queues
// what comes with each frame and gets the share of the time that has passed after it, 1 for the last.
void TestDriver::run(double seconds, const std::function<bool()>& stop, const std::function<void(float)>& input) {
    const double end = ctx_->time() + seconds;
    const double frames = std::max(std::ceil(seconds / kFrame - 1e-6), 1.0);
    for (double i = 1; i <= frames; ++i) {
        double dt = kFrame;
        if (i == frames) {
            // To the very end, so a timer due then is; unless setFrame's function keeps its own time.
            const double left = end - ctx_->time();
            dt = left > 0 && left < 2 * kFrame ? left : seconds - (frames - 1) * kFrame;
        }
        if (input) input(i < frames ? static_cast<float>(i * kFrame / seconds) : 1.f);
        frame(dt);
        if (stop && stop()) return;
    }
}

void TestDriver::wait(double seconds) {
    checkSeconds("wait", seconds);
    run(seconds, nullptr);
}

void TestDriver::waitUntil(const std::function<bool()>& condition, double timeoutSeconds, std::string_view what) {
    checkSeconds("waitUntil", timeoutSeconds);
    if (!condition) throw TestDriverError("waitUntil needs a condition");
    if (condition()) return;
    bool holds = false;
    run(timeoutSeconds, [&] { return holds = condition(); });
    if (holds) return;
    if (what.empty()) throw TestDriverError("the condition did not hold within " + secondsText(timeoutSeconds));
    throw TestDriverError("gave up waiting for " + std::string(what) + " after " + secondsText(timeoutSeconds));
}

void TestDriver::setFrame(std::function<void(double)> frame) {
    // The last one may be running, and frame() keeps it until it returns.
    frame_ = frame ? std::make_shared<const std::function<void(double)>>(std::move(frame)) : nullptr;
}

std::string TestDriver::tree() const {
    // Described afresh, as find does: a reader's tree is as old as the last update.
    return Described(*ctx_, window()).tree.dump(id_);
}

}  // namespace wb
