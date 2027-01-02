// PropertyGrid: rows, categories, search, the name column and the row menu. Edit transactions
// and undo are in property_edit.cpp, the built-in editors in property_editors.cpp.
#include "widgetbox/property_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <exception>
#include <limits>
#include <optional>
#include <utility>

#include "hold_hook.hpp"
#include "menu_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "property_grid_internal.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 3> kRowParts{"arrow", "grip", "insert"};
constexpr std::array<std::string_view, 1> kCategoryParts{"arrow"};
constexpr float kMinFraction = 0.15f, kMaxFraction = 0.85f;
constexpr float kNameGap = 4;    // between the name and the value column
constexpr float kSearchGap = 4;  // between the search field and the rows

using Scope = detail::PropertyScope;

// Turns the text drops of the text widgets in w (a row's editor) off or back on: a row with
// meta.acceptDrop takes every drag over its editor itself.
void setTextDrops(Widget& w, bool on) {
    if (auto* f = dynamic_cast<TextField*>(&w)) f->setDropEnabled(on);
    else if (auto* t = dynamic_cast<TextEdit*>(&w)) t->setDropEnabled(on);
    for (const auto& c : w.children()) setTextDrops(*c, on);
}
constexpr auto valueIndex = detail::propertyValueIndex;
constexpr auto branchType = detail::propertyBranchType;

bool hasTextForm(PropertyType t) {
    return t != PropertyType::Object && t != PropertyType::Array && t != PropertyType::Custom;
}

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether `needle` occurs in `hay`, ASCII case-insensitively.
bool containsNoCase(std::string_view hay, std::string_view needle) {
    if (needle.size() > hay.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        std::size_t k = 0;
        while (k < needle.size() && lowerAscii(hay[i + k]) == lowerAscii(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

// A chevron in `r`: pointing to the layout's end while collapsed, down while expanded, in s.foreground;
// or the part's mark (style s, slot `slot` of w) over the square around it (2a either way round).
void paintChevron(Painter& p, const Widget& w, detail::PartSlot slot, Rect r, bool expanded, const Style& s) {
    const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, a = std::min(r.w, r.h) * 0.25f;
    const Color c = s.foreground;
    const Rect box{cx - a, cy - a, 2 * a, 2 * a};
    if (expanded) {
        detail::paintMark(p, w, slot, box, s, [&] {
            const Vec2 pts[] = {{cx - a, cy - a * 0.5f}, {cx, cy + a * 0.5f}, {cx + a, cy - a * 0.5f}};
            p.strokePolyline(pts, 1.5f, c);
        });
    } else {
        detail::paintEndArrow(p, w, slot, box, s, [&] {
            const Vec2 pts[] = {{cx - a * 0.5f, cy - a}, {cx + a * 0.5f, cy}, {cx - a * 0.5f, cy + a}};
            p.strokePolyline(pts, 1.5f, c);
        });
    }
}

// The widget itself when focusable, else its first focusable descendant (visible, enabled).
Widget* firstFocusable(Widget& w) {
    if (w.isFocusable() && w.visible() && w.enabled()) return &w;
    for (const auto& c : w.children())
        if (c->visible())
            if (Widget* f = firstFocusable(*c)) return f;
    return nullptr;
}

// A row's editor speaks the row's name: an editor that is a node (not Generic) and names nothing
// itself is named `name`; a Generic one (a Row of fields) names its child nodes that have no name,
// or only a DragLabel's: `name` alone when there is one, else `name` and the component label
// ("Position X"; past the labels, the 1-based index). `names` lists them, so that they follow the
// row's name: an element's changes with the language.
void nameEditor(detail::OwnTextList& names, Widget& editor, const std::function<std::string()>& rowName,
                const std::array<std::string, 4>& components) {
    const auto give = [&names, &rowName](Widget& w, const std::string& part) {
        const auto apply = [&w, rowName, part](const Strings&) { detail::OwnText::name(w, rowName() + part); };
        apply(detail::stringsOf(w));
        names.add(w, apply);
    };
    AccessInfo info;
    editor.describeAccessibilityInto(info);
    if (info.role != AccessRole::Generic) {
        if (info.name.empty()) give(editor, {});
        return;
    }
    std::vector<Widget*> unnamed;
    for (const auto& c : editor.children()) {
        c->describeAccessibilityInto(info);
        // A DragLabel beside the field ("X") names it only within the row: described without it.
        if (Widget* drag = info.labeledBy ? dynamic_cast<DragLabel*>(c->labeledBy()) : nullptr) {
            c->setLabeledBy(nullptr);
            c->describeAccessibilityInto(info);
            c->setLabeledBy(drag);
        }
        if (info.role != AccessRole::Generic && info.name.empty()) unnamed.push_back(c.get());
    }
    for (std::size_t i = 0; i < unnamed.size(); ++i) {
        if (unnamed.size() == 1) {
            give(*unnamed[i], {});
            continue;
        }
        const std::string part = i < components.size() && !components[i].empty() ? components[i] : std::to_string(i + 1);
        give(*unnamed[i], " " + part);
    }
}

}  // namespace

// ---- PropertyRow ----

PropertyRow::PropertyRow(Passkey, PropertyGrid& grid, std::vector<std::string> path,
                         std::shared_ptr<const PropertyDesc> desc, std::size_t depth)
    : grid_(&grid), depth_(depth), ctx_(grid, std::move(path), std::move(desc)) {
    const PropertyDesc& d = ctx_.desc();
    editorKey_ = PropertyGrid::editorKeyOf(d);
    std::string name = grid.labelOf(d);
    if (d.type == PropertyType::Int || d.type == PropertyType::Float) name_ = &add<DragLabel>(std::move(name));
    else name_ = &add<Label>(std::move(name));
    name_->setElide(true);
    Widget::setTooltip(d.meta.tooltip);
}

PropertyRow::~PropertyRow() = default;

bool PropertyRow::expandable() const {
    return branchType(ctx_.desc().type) && depth_ + 1 < static_cast<std::size_t>(PropertyGrid::kMaxDepth);
}

bool PropertyRow::expanded() const { return grid_->expanded_.contains(ctx_.path()); }

void PropertyRow::setExpanded(bool on) {
    if (!expandable() || ctx_.orphaned_) return;
    grid_->setRowExpanded(ctx_.path(), on);
}

void PropertyRow::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (out.name.empty() && name_) out.name.assign(name_->text());
    if (const Widget* v = valueWidget(); v && v->visible()) {
        if (v == bar_ && count_) {
            out.value.assign(count_->text());
        } else {
            // Described into a reused scratch and copied (assign keeps out's capacity), so a
            // re-describe allocates nothing once warm (AccessTreeBuilder::nameInto's pattern); a
            // nested call (an editor describing a row in turn) gets its own.
            static thread_local AccessInfo scratch;
            static thread_local bool busy = false;
            AccessInfo own;
            AccessInfo& shown = busy ? own : scratch;
            struct Busy {
                bool& flag;
                bool was;
                ~Busy() { flag = was; }
            } guard{busy, busy};
            busy = true;
            v->describeAccessibilityInto(shown);
            // An editor named after this row (nameEditor) shows nothing by its name.
            if (!shown.value.empty()) out.value.assign(shown.value);
            else if (shown.name != out.name) out.value.assign(shown.name);
        }
    }
    out.states.readOnly = ctx_.readOnly();
    out.states.mixed = ctx_.mixed();
    if (expandable()) {
        const bool open = expanded();
        out.states.expandable = true;
        out.states.expanded = open;
        if (enabled()) out.actions.add(open ? AccessAction::Collapse : AccessAction::Expand);
    }
}

// Expand and Collapse are the keys that point to the end and to the start on the focused row: setExpanded.
bool PropertyRow::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Expand && action != AccessAction::Collapse)
        return Widget::performAccessibilityAction(action, args);
    const bool want = action == AccessAction::Expand;
    if (!enabled() || !expandable() || expanded() == want) return false;
    setExpanded(want);
    return true;
}

Widget* PropertyRow::valueWidget() const {
    if (error_ && error_->visible()) return error_;
    if (editor_) return editor_;
    if (bar_) return bar_;
    return note_;
}

float PropertyRow::nameStart() const {
    return style().padding.left + static_cast<float>(depth_) * PropertyGrid::kIndent +
           (branchType(ctx_.desc().type) ? PropertyGrid::kIndent : 0.f);
}

Size PropertyRow::measure(Size available) {
    const Style& s = style();
    const float w = std::isfinite(available.w) ? std::max(0.f, available.w) : 0.f;
    const float nameW = grid_->nameWidth(w);
    const float inf = std::numeric_limits<float>::infinity();
    float h = name_ ? name_->measureCached({std::max(0.f, nameW - nameStart() - kNameGap), inf}).h : 0.f;
    const float valueW = std::max(0.f, w - nameW - s.padding.right);
    if (Widget* v = valueWidget(); v && v->visible()) h = std::max(h, v->measureCached({valueW, inf}).h);
    if (refusal_ && refusal_->visible()) h += refusal_->measureCached({valueW, inf}).h;  // under the line
    return {w, h + s.padding.top + s.padding.bottom};
}

Rect PropertyRow::placed(Rect r) const { return detail::mirrorIf(fromRight_, bounds(), r); }

float PropertyRow::fromStart(float x) const {
    const Rect b = bounds();
    return fromRight_ ? b.x + b.w - x : x - b.x;
}

void PropertyRow::followStart(Rect before) {
    const Rect b = bounds();
    const bool turned = fromRight_ != detail::rtl(*this);
    if (turned) {
        fromRight_ = !fromRight_;
        if (hoverDivider_ && !drag_) {  // no longer under the pointer, which a drag would bring it to
            hoverDivider_ = false;
            refreshCursor();
        }
    }
    // Right to left a resized window moves the side that the name column stands at.
    const bool moved = fromRight_ && (before.x + before.w != b.x + b.w || before.w != b.w);
    if (!drag_ || !(turned || moved) || !(b.w > 0)) return;
    // From here on the pointer has the divider as far from it as at the press.
    drag_->startFraction = (fromStart(drag_->startX) - drag_->hold) / b.w;
}

void PropertyRow::arrange(Rect r) {
    const Rect before = bounds();
    Widget::arrange(r);
    followStart(before);
    const Style& s = style();
    const float inf = std::numeric_limits<float>::infinity();
    const float nameW = grid_->nameWidth(r.w);
    const float top = r.y + s.padding.top;
    const float valueW = std::max(0.f, r.w - nameW - s.padding.right);
    // A refusal's message takes the bottom of the row, under the value column.
    const float noteH = refusal_ && refusal_->visible() ? refusal_->measureCached({valueW, inf}).h : 0.f;
    const float h = std::max(0.f, r.h - s.padding.top - s.padding.bottom - noteH);
    const auto place = [&](Widget& c, float x, float w) {
        const Size m = c.measureCached({w, inf});
        const float cw = c.layout().crossAlign == Align::Fill ? w : std::min(m.w, w);
        const float ch = std::min(m.h, h);
        c.arrangeCached(placed({x, top + (h - ch) * 0.5f, std::max(0.f, cw), ch}));
    };
    const float x0 = nameStart();
    if (name_) place(*name_, r.x + x0, std::max(0.f, nameW - x0 - kNameGap));
    for (Widget* c : {editor_.get(), bar_.get(), static_cast<Widget*>(note_), static_cast<Widget*>(error_)})
        if (c && c->visible()) place(*c, r.x + nameW, valueW);
    if (noteH > 0) refusal_->arrangeCached(placed({r.x + nameW, top + h, valueW, noteH}));
}

float PropertyRow::dividerX() const {
    const Rect b = bounds();
    return placed({b.x + grid_->nameWidth(b.w), b.y, 0, b.h}).x;
}

bool PropertyRow::nearDivider(float x) const {
    return std::abs(x - dividerX()) <= PropertyGrid::kDividerZone;
}

Rect PropertyRow::arrowRect() const {
    const Rect b = bounds();
    const float x = b.x + style().padding.left + static_cast<float>(depth_) * PropertyGrid::kIndent;
    return placed({x, b.y, PropertyGrid::kIndent, b.h});
}

bool PropertyRow::claimsPointerAt(Vec2 p, PointerType) const { return nearDivider(p.x); }

PlatformBackend::Cursor PropertyRow::cursor() const {
    return drag_ || hoverDivider_ ? PlatformBackend::Cursor::ResizeH : PlatformBackend::Cursor::Arrow;
}

bool PropertyRow::handleEvent(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        // Escape from the editor (one it did not consume) ends a refusal: the value shows again.
        if (k->down && k->key == Key::Escape && ctx_.refusal_ && !ctx_.orphaned_ && !k->mods.ctrl && !k->mods.alt &&
            !k->mods.super && !k->mods.shift) {
            grid_->revertRefusal(*this);
            return true;
        }
        if (!k->down || !expandable() || !hasFocus() || k->mods.ctrl || k->mods.alt || k->mods.super ||
            k->mods.shift)
            return false;
        switch (detail::sided(k->key, detail::rtl(*this))) {  // they go the way they point
        case Key::Left:
            if (!expanded()) return false;
            setExpanded(false);
            return true;
        case Key::Right:
            if (expanded()) return false;
            setExpanded(true);
            return true;
        case Key::Enter:
        case Key::Space:
            if (!k->repeat) setExpanded(!expanded());
            return true;
        default: return false;
        }
    }
    auto* p = std::get_if<PointerEvent>(&e);
    if (!p) return false;
    const bool ours = drag_ && drag_->type == p->type && drag_->id == p->pointerId;
    switch (p->action) {
    case PointerAction::Down:
        if (p->button != 0 || drag_) return false;
        if (nearDivider(p->pos.x)) {
            if (p->clicks >= 2) {
                grid_->dragNameFraction(PropertyGrid::kDefaultNameFraction);
                return true;
            }
            capturePointer(*p);
            detail::HoldHook::continuousDrag(*this);  // held still then dragged, it keeps dragging
            drag_ = Drag{p->type, p->pointerId, p->pos.x, grid_->nameFraction(),
                         fromStart(p->pos.x) - fromStart(dividerX())};
            refreshCursor();
            return true;
        }
        if (std::optional<Rect> g = grip(); g && g->contains(p->pos) && !gripPress_) {
            capturePointer(*p);
            gripPress_ = GripPress{p->type, p->pointerId, p->pos};
            return true;
        }
        if (expandable() && arrowRect().contains(p->pos)) {
            setExpanded(!expanded());
            return true;
        }
        return false;
    case PointerAction::Move:
        if (gripPress_ && gripPress_->type == p->type && gripPress_->id == p->pointerId) {
            const float dx = p->pos.x - gripPress_->start.x, dy = p->pos.y - gripPress_->start.y;
            if (dx * dx + dy * dy <= kDragThreshold * kDragThreshold) return true;
            gripPress_.reset();
            // The element drag (no user code until the session asks the targets).
            const PropertyRow* array = arrayRow();
            if (!array || !elementIndex_ || !grip()) return true;
            DragData data;
            data.setValue(std::string(kPropertyElementFormat),
                          detail::PropertyElementDrag{grid_, array->path(), *elementIndex_});
            DragOptions options;
            options.allowed = static_cast<std::uint8_t>(DropAction::Move);
            options.label = name_ ? name_->text() : grid_->labelOf(ctx_.desc());
            startDrag(*p, std::move(data), std::move(options));
            return true;
        }
        if (ours) {
            const float w = bounds().w, dx = p->pos.x - drag_->startX;
            if (w > 0) grid_->dragNameFraction(drag_->startFraction + (fromRight_ ? -dx : dx) / w);
            return true;
        }
        if (!drag_) {
            const bool near = bounds().contains(p->pos) && nearDivider(p->pos.x);
            if (near != hoverDivider_) {
                hoverDivider_ = near;
                refreshCursor();
            }
        }
        return false;
    case PointerAction::Up:
    case PointerAction::Cancel:
        if (gripPress_ && gripPress_->type == p->type && gripPress_->id == p->pointerId) {
            gripPress_.reset();
            return true;
        }
        if (!ours) return false;
        drag_.reset();
        refreshCursor();
        return true;
    case PointerAction::Leave:
        if (hoverDivider_) {
            hoverDivider_ = false;
            refreshCursor();
        }
        return false;
    }
    return false;
}

void PropertyRow::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (drag_ && drag_->type == type && drag_->id == pointerId) drag_.reset();
    if (gripPress_ && gripPress_->type == type && gripPress_->id == pointerId) gripPress_.reset();
}

void PropertyRow::clearDrop() {
    dropValue_.reset();
    if (!dropTagged_) return;
    dropTagged_ = false;
    // The host's tag returns (unless the host set another one meanwhile).
    if (tag() == "drop") setTag(std::exchange(hostTag_, {}));
    else hostTag_.clear();
}

// One handler for both drops: an element drag of this row's array moves the element; every
// other drag is the field's (meta.acceptDrop).
DropAction PropertyRow::dragOver(const DragEvent& e) {
    if (elementDrag(e)) {
        clearDrop();
        if (!allowsAction(e.allowed, DropAction::Move)) {
            clearInsertLine();
            return DropAction::Ignore;
        }
        // No line where the drop would leave the element in place.
        const std::size_t i = insertionIndex(e), from = elementDrag(e)->index;
        if ((i > from ? i - 1 : i) == from) clearInsertLine();
        else grid_->showInsertLine(*this, i == *elementIndex_);
        return DropAction::Move;
    }
    clearInsertLine();
    const std::shared_ptr<const PropertyDesc> d = ctx_.desc_;  // acceptDrop stays alive while it runs
    DropAction action = DropAction::Ignore;
    for (DropAction a : {DropAction::Link, DropAction::Copy, DropAction::Move})
        if (allowsAction(e.allowed, a)) {
            action = a;
            break;
        }
    if (!d->meta.acceptDrop || action == DropAction::Ignore || ctx_.readOnly()) {
        clearDrop();
        return DropAction::Ignore;
    }
    const std::shared_ptr<bool> self = ctx_.alive_;
    const Scope scope(*this);
    std::optional<PropertyValue> v;
    try {
        v = d->meta.acceptDrop(e);
    } catch (...) {
        if (!PropertyEditorContext::lost(&ctx_, self)) clearDrop();
        throw;
    }
    if (PropertyEditorContext::lost(&ctx_, self)) return DropAction::Ignore;
    if (!v || v->index() != valueIndex(d->type) || ctx_.readOnly()) {
        clearDrop();
        return DropAction::Ignore;
    }
    dropValue_ = std::move(*v);
    if (!dropTagged_) {
        hostTag_ = tag();
        dropTagged_ = true;
        setTag("drop");
    }
    return action;
}

void PropertyRow::dragLeave() {
    clearDrop();
    clearInsertLine();
}

bool PropertyRow::drop(const DragEvent& e, DropAction) {
    if (const detail::PropertyElementDrag* el = elementDrag(e)) {
        clearInsertLine();
        // Insertion index i (0 .. size) to the index the element ends at (PropertyArray::move).
        const std::size_t i = insertionIndex(e);
        const std::size_t from = el->index;
        const std::size_t to = i > from ? i - 1 : i;
        if (to == from) return false;
        PropertyGrid* const grid = grid_;
        const std::vector<std::string> array = el->array;
        return grid->moveElement(array, from, to);
    }
    std::optional<PropertyValue> v = std::move(dropValue_);
    clearDrop();
    if (!v || ctx_.readOnly()) return false;
    ctx_.applyWith(*v, detail::propertyEditLabel(*this, StringId::PropertyUndoDrop, ctx_.label()));
    return true;
}

void PropertyRow::paintContent(Painter& p) {
    const Style& s = style();
    if (expandable()) {
        const Rect a = arrowRect();
        // The parts' slots: arrow 1, grip 2, insert 3.
        paintChevron(p, *this, 1,
                     {a.x, a.y + s.padding.top, a.w, std::max(0.f, a.h - s.padding.top - s.padding.bottom)},
                     shownExpanded_, partStyle(0));
    }
    if (const std::optional<Rect> g = grip()) {
        // Two columns of three dots (6 x 10), or the grip's mark over the square around them.
        const Style& gs = partStyle(1);
        const Color c = gs.foreground;
        const Vec2 m = g->center();
        detail::paintMark(p, *this, 2, detail::markBox({m.x - 3.f, m.y - 5.f, 6, 10}), gs, [&] {
            for (int col = 0; col < 2; ++col)
                for (int row = 0; row < 3; ++row) {
                    const float x = m.x - 3.f + 4.f * static_cast<float>(col);
                    p.fillRect({x, m.y - 5.f + 4.f * static_cast<float>(row), 2, 2}, c);
                }
        });
    }
    if (const auto& line = grid_->insertLine_; line && line->row == ctx_.path()) {
        const Rect b = bounds();
        const Rect bar{b.x, line->above ? b.y : b.y + b.h - 2, b.w, 2};
        const Style& is = partStyle(2);
        detail::PartEffects fx(p, *this, 3, bar, is);
        detail::paintSkinOrFill(p, *this, 3, bar, is, 0);
    }
}

std::span<const std::string_view> PropertyRow::styleParts() const { return kRowParts; }

// ---- PropertyCategory ----

PropertyCategory::PropertyCategory(Passkey, PropertyGrid& grid, std::string name)
    : grid_(&grid), name_(std::move(name)) {}

bool PropertyCategory::expanded() const { return grid_->categoryExpanded(name_); }

void PropertyCategory::setExpanded(bool on) {
    if (on == expanded() || !grid_->categories_.contains(name_)) return;
    grid_->setCategoryExpanded(name_, on);
}

Size PropertyCategory::measure(Size available) {
    const Style& s = style();
    const Size t = detail::measureText(*this, name_, {});
    const float w = std::isfinite(available.w) ? available.w
                                               : t.w + PropertyGrid::kIndent + s.padding.left + s.padding.right;
    return {w, t.h + s.padding.top + s.padding.bottom};
}

void PropertyCategory::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = name_;
    const bool open = expanded();
    out.states.expandable = true;
    out.states.expanded = open;
    if (enabled()) out.actions.add(open ? AccessAction::Collapse : AccessAction::Expand);
}

// Activate is Widget's (activate(): a click toggles). Expand and Collapse are the arrow keys'.
bool PropertyCategory::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Expand && action != AccessAction::Collapse)
        return Widget::performAccessibilityAction(action, args);
    const bool want = action == AccessAction::Expand;
    if (!enabled() || expanded() == want) return false;
    setExpanded(want);
    return true;
}

bool PropertyCategory::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    const Key key = detail::sided(k->key, detail::rtl(*this));  // they go the way they point
    if (key == Key::Left && expanded()) {
        setExpanded(false);
        return true;
    }
    if (key == Key::Right && !expanded()) {
        setExpanded(true);
        return true;
    }
    return false;
}

void PropertyCategory::paintContent(Painter& p) {
    const Rect c = bounds().inset(style().padding);
    paintChevron(p, *this, 1, mirrored({c.x, c.y, PropertyGrid::kIndent, c.h}), shownExpanded_, partStyle(0));
    const Rect text = mirrored({c.x + PropertyGrid::kIndent, c.y, std::max(0.f, c.w - PropertyGrid::kIndent), c.h});
    detail::paintText(p, *this, name_, text, style().foreground, {}, Align::Start, bounds());
}

std::span<const std::string_view> PropertyCategory::styleParts() const { return kCategoryParts; }

// ---- PropertyGrid ----

PropertyGrid::PropertyGrid() : editors_(detail::builtinPropertyEditors()) {
    search_ = &add<TextField>();
    search_->setInputKind(TextInputKind::Search);  // a phone shows its search keyboard
    search_->onChange([this](const std::string& text) { setFilterText(text); });
    area_ = &add<ScrollArea>();
    refreshTexts();
}

void PropertyGrid::refreshTexts() {
    using Own = detail::OwnText;
    detail::noteTable(textsFrom_, *this);
    const Strings& strings = detail::stringsOf(*this);
    if (search_) Own::placeholder(*search_, strings.get(StringId::PropertySearch));
    if (area_) Own::name(*area_, strings.get(StringId::PropertyName));
    // The elements first: the rows are named after them.
    for (const auto& [path, read] : filterKids_)
        for (const auto& e : read.elems) e->refreshLabel(strings);
    for (const auto& [path, row] : rows_)
        for (const auto& e : row->elems_) e->refreshLabel(strings);
    for (const auto& [path, row] : rows_) refreshRowTexts(*row);
    for (const auto& [path, footer] : footers_) refreshFooterText(path);
}

void PropertyGrid::refreshRowTexts(PropertyRow& row) {
    using Own = detail::OwnText;
    const Strings& strings = detail::stringsOf(*this);
    if (row.name_) Own::text(*row.name_, labelOf(row.desc()));
    if (row.editorNames_) row.editorNames_->refresh(strings);
    if (row.editor_) detail::propertyEditorStringsChanged(*row.editor_);
    if (row.bar_) showArrayCount(row);
    if (row.note_ && row.noteText_) Own::ruledText(*row.note_, row.noteText_(strings));
    const std::optional<detail::PropertyError>& error = row.ctx_.error_ ? row.ctx_.error_ : row.kidsError_;
    if (row.error_ && error) Own::ruledText(*row.error_, detail::propertyErrorText(*error, strings));
    row.invalidateLayout();
}

// Nothing here closes an editor or ends an edit: the text typed, the filter and the expanded rows stay.
void PropertyGrid::followStrings() {
    refreshTexts();
    if (filter_.empty() || inTeardownHook_ || entryPending()) return;
    const Scope scope(*this);
    reconcile(false, false);
}

bool PropertyGrid::entryPending() const {
    if (openEdit_ || structuralOpen_) return true;
    return std::any_of(rows_.begin(), rows_.end(), [](const auto& r) {
        return r.second->editor_ && detail::propertyEditorPending(*r.second->editor_);
    });
}

void PropertyGrid::stringsChanged() { followStrings(); }

void PropertyGrid::forget(const PropertyRow& row) {
    auto it = rows_.find(row.path());
    if (it == rows_.end() || it->second != &row) return;  // dropped already, or replaced
    rows_.erase(it);
    if (row.desc().type != PropertyType::Array) return;
    for (const auto& [path, r] : rows_)
        if (r->arrayRow_ == &row) r->arrayRow_ = nullptr;
}

void PropertyGrid::forget(const PropertyCategory& c) {
    if (auto it = categories_.find(c.name()); it != categories_.end() && it->second == &c) categories_.erase(it);
}

void PropertyGrid::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::PropertyName);
}

PropertyGrid::~PropertyGrid() {
    // Destroyed outside a teardown (its rows still exist): the open edit ends here.
    if (openEdit_) endEditAtTeardown(*openEdit_);
    *alive_ = false;
    if (Context* c = context()) c->cancelTimer(timer_);
    menuOpen_.disconnect();
    if (menu_) {
        menuGone_.disconnect();
        std::exchange(menu_, nullptr)->remove(Transition::Immediate);
    }
}

bool PropertyGrid::lost(const PropertyGrid* grid, const std::shared_ptr<bool>& alive) {
    return !*alive || grid->removalPendingFor(*grid);
}

const PropertySet& PropertyGrid::properties() const {
    static const PropertySet kEmpty{};
    return set_ ? *set_ : kEmpty;
}

std::string PropertyGrid::editorKeyOf(const PropertyDesc& d) {
    if (!d.editor.empty()) return d.editor;
    switch (d.type) {
    case PropertyType::Bool: return "bool";
    case PropertyType::Int: return "int";
    case PropertyType::Float: return "float";
    case PropertyType::String: return "string";
    case PropertyType::Enum: return "enum";
    case PropertyType::Flags: return "flags";
    case PropertyType::Color: return "color";
    case PropertyType::Vector: return "vector";
    case PropertyType::Path: return "path";
    case PropertyType::Object:
    case PropertyType::Array:
    case PropertyType::Custom: return {};
    }
    return {};
}

std::string PropertyGrid::labelOf(const PropertyDesc& d) const {
    return d.label.empty() ? nicifyPropertyName(d.id) : d.label;
}

bool PropertyGrid::matches(const PropertyDesc& d) const { return containsNoCase(labelOf(d), filter_); }

std::shared_ptr<const PropertyEditorFactory> PropertyGrid::factoryFor(const std::string& key) const {
    auto it = editors_.find(key);
    return it == editors_.end() ? nullptr : it->second;
}

std::shared_ptr<const PropertyEditorFactory> PropertyGrid::factoryOf(const PropertyDesc& d) const {
    if (d.editorFactory && d.editorFactory->create) return d.editorFactory;
    return factoryFor(editorKeyOf(d));
}

float PropertyGrid::nameWidth(float width) const { return std::max(kMinNameWidth, nameFraction_ * width); }

void PropertyGrid::invalidateRows() {
    for (const auto& [path, row] : rows_) row->invalidateLayout();
}

PropertyGrid& PropertyGrid::setNameFraction(float f) {
    if (std::isnan(f) || inTeardownHook_) return *this;
    f = std::clamp(f, kMinFraction, kMaxFraction);
    if (f == nameFraction_) return *this;
    nameFraction_ = f;
    invalidateRows();
    return *this;
}

void PropertyGrid::dragNameFraction(float f) {
    const float before = nameFraction_;
    setNameFraction(f);
    if (nameFraction_ != before) nameFractionChanged.emit(nameFraction_);
}

PropertyGrid& PropertyGrid::setProperties(PropertySet set) {
    if (inTeardownHook_) return *this;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr) || !commitOpenEdit()) return *this;
    set_ = std::make_shared<const PropertySet>(std::move(set));
    filterKids_.clear();
    reconcile(true, true);
    return *this;
}

void PropertyGrid::refresh() {
    if (inTeardownHook_) return;
    const Scope scope(*this);
    refreshAll();
}

void PropertyGrid::rebuild() {
    if (inTeardownHook_) return;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr) || !commitOpenEdit()) return;
    filterKids_.clear();
    reconcile(true, true);
}

PropertyGrid& PropertyGrid::setRefreshInterval(double seconds) {
    if (inTeardownHook_) return *this;
    refreshInterval_ = std::isfinite(seconds) && seconds > 0 ? seconds : 0;
    armTimer();
    return *this;
}

void PropertyGrid::armTimer() {
    Context* c = context();
    if (c) c->cancelTimer(timer_);
    timer_ = TimerId::Invalid;
    if (refreshInterval_ <= 0 || !c) return;
    timer_ = c->addTimer(refreshInterval_, [this, alive = alive_] {
        if (!*alive) return;
        timer_ = TimerId::Invalid;
        armTimer();  // first: a throwing refresh keeps the timer
        if (!lost(this, alive)) refresh();
    });
}

PropertyGrid& PropertyGrid::setReadOnly(bool on) {
    if (on == readOnly_ || inTeardownHook_) return *this;
    readOnly_ = on;
    for (const auto& [path, row] : rows_) {
        if (row->editor_) {
            row->editor_->setEnabled(!row->ctx_.readOnly());
            detail::propertyEditorReadOnlyChanged(*row->editor_, row->ctx_.readOnly());
        }
        if (row->bar_) showArrayCount(*row);
        row->invalidatePaint();  // the grips
    }
    return *this;
}

PropertyGrid& PropertyGrid::setCategoriesShown(bool on) {
    if (on == categoriesShown_ || inTeardownHook_) return *this;
    const Scope scope(*this);
    // Text owed by a blur commits before its row may go.
    if (!flushOwedCommits(nullptr) || on == categoriesShown_) return *this;
    categoriesShown_ = on;
    reconcile(false, false);
    return *this;
}

PropertyGrid& PropertyGrid::setSearchVisible(bool on) {
    if (inTeardownHook_) return *this;
    if (search_) search_->setVisible(on, Transition::Immediate);
    invalidateLayout();
    return *this;
}

PropertyGrid& PropertyGrid::setFilterText(std::string text) {
    if (text == filter_ || inTeardownHook_) return *this;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr) || text == filter_) return *this;
    filter_ = std::move(text);
    if (filter_.empty()) filterKids_.clear();  // the search session ends
    if (search_ && search_->text() != filter_) search_->setText(filter_);
    reconcile(false, false);
    return *this;
}

PropertyGrid& PropertyGrid::setEditor(std::string key, PropertyEditorFactory factory) {
    if (inTeardownHook_) return *this;
    if (factory.create) {
        editors_.insert_or_assign(std::move(key), std::make_shared<const PropertyEditorFactory>(std::move(factory)));
        return *this;
    }
    // The running factory (a create that calls this) stays alive through its caller's copy.
    const detail::PropertyEditorTable& builtins = detail::builtinPropertyEditors();
    if (auto b = builtins.find(key); b != builtins.end()) editors_.insert_or_assign(std::move(key), b->second);
    else if (auto it = editors_.find(key); it != editors_.end()) editors_.erase(it);
    return *this;
}

bool PropertyGrid::hasEditor(std::string_view key) const { return editors_.find(key) != editors_.end(); }

PropertyGrid& PropertyGrid::setFileSystem(std::shared_ptr<FileSystem> fs) {
    if (inTeardownHook_) return *this;
    fs_ = std::move(fs);
    for (const auto& [path, row] : rows_)
        if (row->editor_) detail::propertyEditorFileSystemChanged(*row->editor_, fs_ != nullptr);
    return *this;
}

PropertyRow* PropertyGrid::rowFor(std::span<const std::string> path) const {
    auto it = rows_.find(Path(path.begin(), path.end()));
    return it == rows_.end() ? nullptr : it->second;
}

PropertyCategory* PropertyGrid::category(std::string_view name) const {
    auto it = categories_.find(name);
    return it == categories_.end() ? nullptr : it->second;
}

void PropertyGrid::setRowExpanded(const Path& rowPath, bool on) {
    // A copy: the caller may pass a row's own path, and the flush below runs host code.
    const Path path = rowPath;
    if (on == expanded_.contains(path) || inTeardownHook_) return;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr) || on == expanded_.contains(path)) return;
    if (on) expanded_.insert(path);
    else expanded_.erase(path);
    reconcile(false, false);
}

bool PropertyGrid::categoryExpanded(const std::string& name) const { return !collapsed_.contains(name); }

void PropertyGrid::setCategoryExpanded(const std::string& categoryName, bool on) {
    // A copy: the caller may pass a header's own name, and the flush below runs host code.
    const std::string name = categoryName;
    if (on == categoryExpanded(name) || inTeardownHook_) return;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr) || on == categoryExpanded(name)) return;
    if (on) collapsed_.erase(name);
    else collapsed_.insert(name);
    reconcile(false, false);
}

bool PropertyGrid::commitOpenEdit() {
    const std::shared_ptr<bool> alive = alive_;
    if (openEdit_) openEdit_->commit();
    return !lost(this, alive);
}

bool PropertyGrid::flushOwedCommits(const PropertyEditorContext* except) {
    const std::shared_ptr<bool> alive = alive_;
    std::vector<std::pair<PropertyEditorContext*, std::shared_ptr<bool>>> owed;
    for (const auto& [path, row] : rows_)
        if (&row->ctx_ != except && row->ctx_.flush_) owed.emplace_back(&row->ctx_, row->ctx_.alive_);
    for (auto& [c, token] : owed) {
        if (!*token || c->orphaned_ || !c->flush_) continue;
        const std::function<void()> flush = c->flush_;  // stays alive while it runs
        flush();
        if (lost(this, alive)) return false;
    }
    return true;
}

void PropertyGrid::endEditAtTeardown(PropertyEditorContext& c) {
    c.open_ = false;
    if (openEdit_ == &c) openEdit_ = nullptr;
    if (inTeardownHook_) return;
    if (removedByHook_) {
        // Removed from this edit's own hooks: no further hook runs, but the values set stay and
        // are one undo entry.
        if (std::exchange(c.setRan_, false)) {
            const HistoryQuiet quiet(*this);
            try {
                pushValueUndo(c.edit_, c.desc_, std::move(c.before_), std::move(c.after_));
            } catch (...) {
                // Teardown cannot report it.
            }
        }
        return;
    }
    // The grid is dying: rows and headers may already be destroyed, so the hook finds none.
    rows_.clear();
    categories_.clear();
    footers_.clear();
    const std::shared_ptr<const PropertySet> set = set_;
    const PropertyEdit edit = c.edit_;
    const bool ran = std::exchange(c.setRan_, false);
    inTeardownHook_ = true;
    {
        const HistoryQuiet quiet(*this);
        if (set && set->endEdit) {
            try {
                set->endEdit(edit, true);
            } catch (...) {
                // Teardown cannot report it.
            }
        }
        // The values set stay: the edit is one undo entry, as a commit would push.
        if (ran) {
            try {
                pushValueUndo(edit, c.desc_, std::move(c.before_), std::move(c.after_));
            } catch (...) {
                // Teardown cannot report it.
            }
        }
    }
    inTeardownHook_ = false;
}

// ---- Building ----

bool PropertyGrid::collect(const std::shared_ptr<const PropertyDesc>& desc, const Path& parent, std::size_t depth,
                           bool rereadKids, std::vector<Node>& out, std::uint64_t gen) {
    const std::shared_ptr<bool> alive = alive_;
    const bool filtering = !filter_.empty();
    // Past the search budget, nothing below the top level is explored (no match there); top-level
    // properties still match by their label.
    if (filtering && searchVisited_++ >= kSearchNodeLimit && depth > 0) return false;
    Path path = parent;
    path.push_back(desc->id);
    const std::size_t mark = out.size();
    Node n;
    n.path = path;
    n.desc = desc;
    n.depth = depth;
    out.push_back(std::move(n));
    bool kidMatch = false;
    const bool expandable = branchType(desc->type) && depth + 1 < static_cast<std::size_t>(kMaxDepth);
    if (desc->type == PropertyType::Object && expandable && desc->children) {
        const bool open = expanded_.contains(path);
        if (open || filtering) {
            std::shared_ptr<const std::vector<PropertyDesc>> kids;
            std::optional<detail::PropertyError> error;
            auto it = rows_.find(path);
            PropertyRow* existing = it != rows_.end() && it->second->desc().type == PropertyType::Object
                                        ? it->second
                                        : nullptr;
            auto cached = filtering ? filterKids_.find(path) : filterKids_.end();
            if (existing && existing->kidsRead_ && !rereadKids) {
                kids = existing->kids_;
                error = existing->kidsError_;
            } else if (cached != filterKids_.end()) {
                kids = cached->second.kids;
                error = cached->second.error;
            } else if (!filtering || searchVisited_ < kSearchNodeLimit) {
                const std::shared_ptr<const PropertyDesc> keep = desc;  // children() stays alive
                try {
                    kids = std::make_shared<const std::vector<PropertyDesc>>(keep->children());
                } catch (...) {
                    error = detail::propertyError(std::current_exception());
                }
                if (lost(this, alive) || generation_ != gen) return false;
                if (filtering) filterKids_[path] = KidsRead{kids, {}, {}, error};
            }
            out[mark].kids = kids;
            out[mark].kidsRead = true;
            out[mark].kidsError = error;
            if (kids) {
                for (const PropertyDesc& k : *kids) {
                    const std::size_t before = out.size();
                    const std::shared_ptr<const PropertyDesc> kd(kids, &k);
                    if (!collect(kd, path, depth + 1, rereadKids, out, gen)) {
                        if (lost(this, alive) || generation_ != gen) return false;
                    }
                    if (out.size() > before) kidMatch = true;
                }
            }
            out[mark].shownExpanded = filtering ? kidMatch : open;
        }
    }
    if (desc->type == PropertyType::Array && expandable && desc->array) {
        const bool open = expanded_.contains(path);
        if (open || filtering) {
            if (!collectArray(desc, path, depth, rereadKids, out, mark, gen, kidMatch)) return false;
            out[mark].shownExpanded = filtering ? kidMatch : open;
        }
    }
    if (filtering && !kidMatch && !matches(*desc)) {
        out.resize(mark);
        return false;
    }
    return true;
}

bool PropertyGrid::reconcile(bool rereadKids, bool refreshReused) {
    if (!area_) return true;  // the app removed it: nowhere to show rows
    const std::shared_ptr<bool> alive = alive_;
    // Sizes read by this pass serve it only.
    struct FreshSizes {
        PropertyGrid* grid;
        std::shared_ptr<bool> alive;
        ~FreshSizes() {
            if (*alive) grid->clearFreshSizes();
        }
    } freshSizes{this, alive};
    const std::uint64_t gen = ++generation_;
    const std::shared_ptr<const PropertySet> set = set_;
    const bool filtering = !filter_.empty();
    searchVisited_ = 0;

    // What to show, in order (user code: children()).
    std::vector<Node> nodes;
    if (set) {
        const auto top = [&](const PropertyDesc& d) {
            const std::shared_ptr<const PropertyDesc> p(set, &d);
            collect(p, {}, 0, rereadKids, nodes, gen);
            return !lost(this, alive) && generation_ == gen;
        };
        if (!categoriesShown_) {
            for (const PropertyDesc& d : set->properties)
                if (!top(d)) return false;
        } else {
            std::vector<std::string> cats;
            for (const PropertyDesc& d : set->properties)
                if (!d.meta.category.empty() && std::find(cats.begin(), cats.end(), d.meta.category) == cats.end())
                    cats.push_back(d.meta.category);
            for (const PropertyDesc& d : set->properties)
                if (d.meta.category.empty() && !top(d)) return false;
            for (const std::string& c : cats) {
                const std::size_t mark = nodes.size();
                const bool open = filtering || categoryExpanded(c);
                Node h;
                h.category = c;
                h.shownExpanded = open;
                nodes.push_back(std::move(h));
                if (open)  // collapsed: the header alone
                    for (const PropertyDesc& d : set->properties)
                        if (d.meta.category == c && !top(d)) return false;
                if (filtering && nodes.size() == mark + 1) nodes.resize(mark);  // no match: no header
            }
        }
    }

    // Rows that go: an edit open in one is committed first (user code).
    std::set<Path> keep;
    for (const Node& n : nodes)
        if (n.desc) {
            auto it = rows_.find(n.path);
            if (it == rows_.end() || it->second->desc().type != n.desc->type) continue;
            const std::string key = editorKeyOf(*n.desc);
            // A row whose factory changed (setEditor, PropertyDesc::editorFactory) is built again.
            if (it->second->editorKey_ == key && it->second->factory_ == factoryOf(*n.desc)) keep.insert(n.path);
        }
    if (openEdit_ && !openEdit_->orphaned_ && !keep.contains(openEdit_->path())) {
        if (!commitOpenEdit() || generation_ != gen) return false;
    }

    // The widgets (no user code).
    std::map<Path, PropertyRow*> newRows;
    std::map<std::string, PropertyCategory*, std::less<>> newCats;
    std::map<Path, FooterWidget> newFooters;
    std::vector<PropertyRow*> created;
    std::vector<PropertyRow*> reused;
    std::size_t index = 0;
    const auto place = [&](Widget& w) {
        const auto kids = area_->children();
        if (index >= kids.size() || kids[index].get() != &w) w.moveTo(*area_, index);
        ++index;
    };
    for (const Node& n : nodes) {
        if (n.footer != Node::Footer::No) {
            const int kind = static_cast<int>(n.footer);
            Widget* w = nullptr;
            if (auto it = footers_.find(n.path); it != footers_.end() && it->second.kind == kind) {
                w = it->second.widget;
                place(*w);
            } else {
                w = &makeFooter(n, index++);
            }
            // The connection goes with the entry, so with the grid.
            newFooters.emplace(n.path, FooterWidget{w, kind, w->destroyed.connect([this, path = n.path, w] {
                if (auto it = footers_.find(path); it != footers_.end() && it->second.widget == w) footers_.erase(it);
            })});
            continue;
        }
        if (!n.desc) {
            PropertyCategory* c = nullptr;
            if (auto it = categories_.find(n.category); it != categories_.end()) {
                c = it->second;
                place(*c);
            } else {
                c = &area_->insert<PropertyCategory>(index++, PropertyCategory::Passkey{}, *this, n.category);
                c->gone_ = c->destroyed.connect([this, c, alive] {
                    if (*alive) forget(*c);
                });
            }
            c->shownExpanded_ = n.shownExpanded;
            c->invalidatePaint();
            newCats.emplace(n.category, c);
            continue;
        }
        if (newRows.contains(n.path)) continue;  // a duplicate id: its first property only
        PropertyRow* row = nullptr;
        if (keep.contains(n.path)) {
            row = rows_.at(n.path);
            place(*row);
            // A kept editor follows a change of meta.acceptDrop, as a new one would be built.
            const bool dropsBefore = static_cast<bool>(row->ctx_.desc_->meta.acceptDrop);
            if (row->editor_ && dropsBefore != static_cast<bool>(n.desc->meta.acceptDrop))
                setTextDrops(*row->editor_, dropsBefore);
            row->ctx_.desc_ = n.desc;
            if (row->name_) detail::OwnText::ruledText(*row->name_, labelOf(*n.desc));
            row->Widget::setTooltip(n.desc->meta.tooltip);
            // setProperties and rebuild show the values again: a refusal shown ends.
            if (refreshReused && row->ctx_.refusal_) row->ctx_.setRefusal(std::nullopt);
            reused.push_back(row);
        } else {
            row = &area_->insert<PropertyRow>(index++, PropertyRow::Passkey{}, *this, n.path, n.desc, n.depth);
            row->gone_ = row->destroyed.connect([this, row, alive] {
                if (*alive) forget(*row);
            });
            created.push_back(row);
        }
        row->kids_ = n.kids;
        row->kidsRead_ = n.kidsRead;
        row->elems_ = n.elems;
        row->builtSizes_ = n.sizes;
        if (n.sizesFresh) {  // its values read them no more
            row->sizes_ = n.sizes;
            row->sizesFresh_ = true;
        }
        row->elementIndex_ = n.element;
        if (row->kidsError_ != n.kidsError) {
            row->kidsError_ = n.kidsError;
            if (keep.contains(n.path)) showError(*row);  // a new row shows it with its values
        }
        if (row->shownExpanded_ != n.shownExpanded) {
            row->shownExpanded_ = n.shownExpanded;
            row->invalidatePaint();
        }
        newRows.emplace(n.path, row);
    }
    // The maps hold the new widgets first: in no window a removal destroys at once, and tells them.
    rows_.swap(newRows);
    categories_.swap(newCats);
    footers_.swap(newFooters);
    // What goes is listed before any of it does: a destroyed handler may change the rows again, or
    // remove others, and then the old maps point at widgets that are gone.
    std::vector<std::pair<PropertyRow*, std::shared_ptr<bool>>> oldRows;
    std::deque<detail::PartPtr<Widget>> oldParts;
    for (const auto& [path, row] : newRows)  // gone or replaced
        if (auto it = rows_.find(path); it == rows_.end() || it->second != row) oldRows.emplace_back(row, row->ctx_.alive_);
    for (const auto& [name, c] : newCats)
        if (!categories_.contains(name)) oldParts.emplace_back() = c;
    for (auto& [p, f] : newFooters) {
        f.gone.disconnect();
        if (auto it = footers_.find(p); it == footers_.end() || it->second.widget != f.widget)
            oldParts.emplace_back() = f.widget;
    }
    for (const auto& [row, token] : oldRows)
        if (*token) dropRow(*row);
    for (const auto& part : oldParts)
        if (part) part->remove(Transition::Immediate);
    if (lost(this, alive) || generation_ != gen) return false;
    // Each element row's array row (painting asks for it every frame).
    for (const auto& [p, row] : rows_) {
        row->arrayRow_ = nullptr;
        if (!row->elementIndex_ || p.size() < 2) continue;
        auto it = rows_.find(Path(p.begin(), p.end() - 1));
        if (it != rows_.end() && it->second->desc().type == PropertyType::Array) row->arrayRow_ = it->second;
    }
    ensureMenu();

    // The new rows' editors and values, then the reused rows' (user code). A factory's error
    // propagates once every row is built.
    std::vector<std::pair<PropertyRow*, std::shared_ptr<bool>>> todo;
    for (PropertyRow* r : created) todo.emplace_back(r, r->ctx_.alive_);
    if (refreshReused)
        for (PropertyRow* r : reused) todo.emplace_back(r, r->ctx_.alive_);
    std::exception_ptr createError;
    bool done = true;
    for (std::size_t i = 0; i < todo.size(); ++i) {
        auto& [row, token] = todo[i];
        if (!*token || row->ctx_.orphaned_) continue;
        if (i < created.size()) {
            std::exception_ptr e = buildEditor(*row);
            if (e && !createError) createError = std::move(e);
            if (lost(this, alive) || generation_ != gen) {
                done = false;
                break;
            }
            if (!*token || row->ctx_.orphaned_) continue;
        }
        if (!refreshRow(*row) || generation_ != gen) {
            done = false;
            break;
        }
    }
    if (createError) std::rethrow_exception(createError);
    return done;
}

std::exception_ptr PropertyGrid::buildEditor(PropertyRow& row, std::shared_ptr<const PropertyEditorFactory> factory) {
    const PropertyDesc& d = row.ctx_.desc();
    const std::string& key = row.editorKey_;
    if (branchType(d.type) && !row.expandable() && !row.note_) {
        row.note_ = &row.add<Label>("\u2026");
        row.note_->setTag("property-note");
    }
    const bool own = d.editorFactory && d.editorFactory->create;
    if (key.empty() && !own && branchType(d.type)) {  // an Object or Array row without an editor
        if (d.type == PropertyType::Array && row.expandable()) buildArrayBar(row);
        return nullptr;
    }
    const std::shared_ptr<const PropertyEditorFactory> f = factory ? std::move(factory) : factoryOf(d);
    const auto note = [&](std::function<std::string(const Strings&)> text, const char* tag) {
        if (!row.note_) row.note_ = &row.add<Label>("");
        row.noteText_ = std::move(text);
        detail::OwnText::ruledText(*row.note_, row.noteText_(detail::stringsOf(*this)));
        row.note_->setTag(tag);
    };
    if (!f || !f->create) {
        note([key](const Strings& s) { return s.format(StringId::PropertyNoEditor, {{"editor", key}}); },
             "property-note");
        return nullptr;
    }
    // Set first: a factory that throws is not run again until its key's factory changes.
    row.factory_ = f;
    Widget* e = nullptr;
    try {
        e = &f->create(row, row.ctx_);  // f keeps the factory alive should create replace it
    } catch (...) {
        std::exception_ptr error = std::current_exception();
        if (!*row.ctx_.alive_) return error;
        note([e2 = detail::propertyError(error)](const Strings& s) { return detail::propertyErrorText(e2, s); },
             "property-error");
        return error;
    }
    // Every editor built (a key's, a descriptor's own, a built-in built again) goes through here.
    row.editor_ = e;
    if (d.meta.acceptDrop) setTextDrops(*e, false);
    if (auto* nf = dynamic_cast<NumberField*>(e))
        if (auto* dl = dynamic_cast<DragLabel*>(row.name_.get())) dl->setTarget(nf);
    row.editorNames_ = std::make_unique<detail::OwnTextList>();
    const auto rowName = [this, &row] { return row.name_ ? row.name_->text() : labelOf(row.desc()); };
    nameEditor(*row.editorNames_, *e, rowName, d.meta.componentLabels);
    if (row.ctx_.refusal_) showRefusal(row);
    return nullptr;
}

namespace {

// Gives w the refusal's message as its invalid reason, unless another writer's reason is on it
// (a DateField's "Not a date": the refusal still shows in the row's note); an empty message
// clears only `previous` (the message the grid gave before). So the grid never overwrites, nor
// later clears, a reason it did not give.
void markInvalid(Widget& w, const std::string& message, const std::string& previous) {
    const std::string& now = w.invalidReason();
    if (!message.empty()) {
        if (now.empty() || now == previous) w.setInvalidReason(message);
    } else if (!previous.empty() && now == previous) {
        w.setInvalidReason({});
        detail::OwnText::reclaim(w, detail::OwnText::Reason);  // nobody's now: the field may give its own
    }
}

// Marks w's text fields (w itself, or those inside it) as markInvalid does. Whether there was
// one. A TextEdit's own parts (its find bar's fields) are not its text.
bool markTextFields(Widget& w, const std::string& message, const std::string& previous) {
    if (dynamic_cast<TextField*>(&w)) {
        markInvalid(w, message, previous);
        return true;
    }
    if (dynamic_cast<TextEdit*>(&w)) return false;
    bool any = false;
    for (const auto& c : w.children()) any = markTextFields(*c, message, previous) || any;
    return any;
}

}  // namespace

void PropertyGrid::showRefusal(PropertyEditorContext& c) {
    auto it = rows_.find(c.path());
    if (it != rows_.end() && &it->second->ctx_ == &c) showRefusal(*it->second);
}

void PropertyGrid::showRefusal(PropertyRow& row) {
    const std::optional<std::string>& refusal = row.ctx_.refusal_;
    if (refusal) {
        if (!row.refusal_) {
            row.refusal_ = &row.add<Label>("");
            row.refusal_->setTag("property-error");
            row.refusal_->setWrap(true);
        }
        row.refusal_->setText(*refusal);
        row.refusal_->setVisible(true, Transition::Immediate);
    } else if (row.refusal_) {
        row.refusal_->setVisible(false, Transition::Immediate);
    }
    row.invalidateLayout();
    Widget* e = row.editor_;
    if (!e) return;
    // Its text fields take the message as their invalid reason (the state and their
    // description); an editor without one takes it itself.
    std::string message = refusal ? *refusal : std::string();
    if (!markTextFields(*e, message, row.markedReason_)) markInvalid(*e, message, row.markedReason_);
    row.markedReason_ = std::move(message);
}

bool PropertyGrid::revertRefusal(PropertyRow& row) {
    const Scope scope(*this);
    row.ctx_.setRefusal(std::nullopt);
    // The values, read again, shown in the editor (getters and the factory's refresh are user code).
    return refreshRow(row);
}

void PropertyGrid::dropRow(PropertyRow& row) {
    row.ctx_.orphaned_ = true;
    row.arrayRow_ = nullptr;
    if (openEdit_ == &row.ctx_) openEdit_ = nullptr;
    row.remove(Transition::Immediate);
}

// ---- Values ----

bool PropertyGrid::readValues(PropertyRow& row) {
    if (row.ctx_.desc().type == PropertyType::Array) return readSizes(row);
    const std::shared_ptr<bool> alive = alive_;
    PropertyEditorContext& c = row.ctx_;
    const std::shared_ptr<bool> token = c.alive_;
    const std::shared_ptr<const PropertyDesc> d = c.desc_;  // the getter stays alive while it runs
    const std::size_t n = c.objectCount();
    const std::size_t want = valueIndex(d->type);
    std::vector<PropertyValue> values(n);
    std::optional<detail::PropertyError> error;
    if (want != std::variant_npos && d->get) {
        for (std::size_t o = 0; o < n; ++o) {
            try {
                PropertyValue v = d->get(o);
                if (v.index() == want) values[o] = std::move(v);
                else if (!error) error = detail::PropertyError{StringId::PropertyErrorWrongType};
            } catch (...) {
                if (!error) error = detail::propertyError(std::current_exception());
            }
            if (lost(this, alive)) return false;
            if (!*token || c.desc_ != d) return true;  // gone, or a getter replaced the set
        }
    }
    bool mixed = false;
    if (!error)
        for (std::size_t o = 1; o < n && !mixed; ++o) mixed = !propertyValuesEqual(*d, values[0], values[o]);
    c.values_ = std::move(values);
    c.error_ = std::move(error);
    c.mixed_ = mixed;
    return true;
}

bool PropertyGrid::showError(PropertyRow& row) {
    const std::optional<detail::PropertyError>& error = row.ctx_.error_ ? row.ctx_.error_ : row.kidsError_;
    if (error) {
        if (!row.error_) {
            row.error_ = &row.add<Label>("");
            row.error_->setTag("property-error");
            row.error_->setElide(true);
        }
        detail::OwnText::ruledText(*row.error_, detail::propertyErrorText(*error, detail::stringsOf(*this)));
        row.error_->setVisible(true, Transition::Immediate);  // a re-show of an internal part
        for (Widget* w : {row.editor_.get(), row.bar_.get(), static_cast<Widget*>(row.note_)})
            if (w) w->setVisible(false, Transition::Immediate);
        row.invalidateLayout();
        return true;
    }
    if (row.error_ && row.error_->visible()) {
        row.error_->setVisible(false, Transition::Immediate);
        row.invalidateLayout();
    }
    for (Widget* w : {row.editor_.get(), row.bar_.get(), static_cast<Widget*>(row.note_)})
        if (w) w->setVisible(true, Transition::Immediate);
    if (row.bar_) showArrayCount(row);
    return false;
}

bool PropertyGrid::showValues(PropertyRow& row) {
    PropertyEditorContext& c = row.ctx_;
    if (showError(row)) return true;
    if (!row.editor_) return true;
    // A built-in editor whose shape changed is built again by the factory that made it (a
    // built-in: no user code). A factory setEditor registered since waits for the next reconcile.
    if (row.factory_ && !detail::propertyEditorFits(*row.editor_, c)) {
        const std::shared_ptr<bool> alive = alive_;
        const std::shared_ptr<bool> token = c.alive_;
        // What was refused goes with the old editor: the new one shows the values.
        c.setRefusal(std::nullopt);
        Widget* old = row.editor_;
        row.editor_ = nullptr;
        bool hadFocus = false;
        if (Window* win = window())
            for (Widget* w = win->focusedWidget(); w && !hadFocus; w = w->parent()) hadFocus = w == old;
        c.flush_ = nullptr;
        if (auto* dl = dynamic_cast<DragLabel*>(row.name_.get()); dl && dl->target() == old) dl->setTarget(nullptr);
        old->remove(Transition::Immediate);
        if (std::exception_ptr e = buildEditor(row, row.factory_)) std::rethrow_exception(e);
        if (lost(this, alive) || !*token || c.orphaned_) return !lost(this, alive);
        if (!row.editor_) return true;
        // Focus moves to the new editor (focus handlers are user code).
        if (hadFocus) {
            if (Widget* target = firstFocusable(*row.editor_)) target->focus();
            if (lost(this, alive)) return false;
            if (!*token || c.orphaned_ || !row.editor_) return true;
        }
    }
    row.editor_->setVisible(true, Transition::Immediate);
    row.editor_->setEnabled(!c.readOnly());
    if (c.refusal_) return true;  // what was refused stays shown until the refusal ends
    if (!row.factory_ || !row.factory_->refresh) return true;
    const std::shared_ptr<bool> alive = alive_;
    const std::shared_ptr<const PropertyEditorFactory> f = row.factory_;  // stays alive while it runs
    f->refresh(*row.editor_, c);
    return !lost(this, alive);
}

bool PropertyGrid::refreshRow(PropertyRow& row) {
    if (row.ctx_.open_) return true;  // the edit shows its own values
    const std::shared_ptr<bool> token = row.ctx_.alive_;
    if (!readValues(row)) return false;
    if (!*token || row.ctx_.orphaned_ || row.ctx_.open_) return true;
    return showValues(row);
}

bool PropertyGrid::refreshAll() {
    const std::shared_ptr<bool> alive = alive_;
    if (lost(this, alive)) return false;
    // Sizes read by this pass serve it only.
    struct FreshSizes {
        PropertyGrid* grid;
        std::shared_ptr<bool> alive;
        ~FreshSizes() {
            if (*alive) grid->clearFreshSizes();
        }
    } freshSizes{this, alive};
    std::vector<std::pair<PropertyRow*, std::shared_ptr<bool>>> shown;
    shown.reserve(rows_.size());
    if (!area_) return true;
    for (const auto& c : area_->children())
        if (auto* r = dynamic_cast<PropertyRow*>(c.get()); r && !r->ctx_.orphaned_)
            shown.emplace_back(r, r->ctx_.alive_);
    for (auto& [row, token] : shown) {
        if (!*token || row->ctx_.orphaned_) continue;
        if (!refreshRow(*row)) return false;
    }
    return rebuildResizedArrays();
}

// ---- The row menu ----

void PropertyGrid::ensureMenu() {
    Window* win = window();
    if (menu_ || !win) return;
    Menu& m = win->overlay().add<Menu>();
    menu_ = &m;
    menuGone_ = m.destroyed.connect([this] {
        menu_ = nullptr;
        menuOpen_.disconnect();
    });
    menuOpen_ = m.aboutToOpen.connect([this](Widget& target, Vec2) { fillMenu(target); });
    setContextMenu(&m);
}

PropertyRow* PropertyGrid::rowOf(Widget* w) const {
    for (; w && w != this; w = w->parent())
        if (auto* r = dynamic_cast<PropertyRow*>(w); r && r->grid_ == this && !r->ctx_.orphaned_) return r;
    return nullptr;
}

void PropertyGrid::fillMenu(Widget& target) {
    if (!menu_) return;
    menu_->clear();
    PropertyRow* row = rowOf(&target);
    if (!row) {
        detail::OwnMenuItem::add(*menu_, StringId::PropertyMenuCopy, [] {}).setEnabled(false);
        detail::OwnMenuItem::add(*menu_, StringId::PropertyMenuPaste, [] {}).setEnabled(false);
        return;
    }
    fillRowItems(*menu_, *row, false, {});
}

void PropertyGrid::fillRowItems(Menu& m, PropertyRow& row, bool valueLabels, const std::function<void()>& before) {
    PlatformBackend* platform = context() ? context()->platform() : nullptr;
    const PropertyEditorContext& c = row.ctx_;
    const PropertyDesc& d = c.desc();
    const bool text = hasTextForm(d.type) && valueIndex(d.type) != std::variant_npos;
    const Path path = c.path();
    const std::shared_ptr<bool> alive = alive_;
    // The row of `path` when the action runs, after `before`, if the grid and the row are
    // still there.
    const auto rowNow = [this, alive, path, before]() -> PropertyRow* {
        if (before) before();
        if (!*alive || lost(this, alive)) return nullptr;
        return rowFor(path);
    };

    const bool copyable = text && platform && !c.error_ && !c.mixed() && c.objectCount() > 0;
    using Own = detail::OwnMenuItem;
    Own::add(m, valueLabels ? StringId::PropertyMenuCopyValue : StringId::PropertyMenuCopy, [this, rowNow] {
         PropertyRow* r = rowNow();
         PlatformBackend* pf = r && context() ? context()->platform() : nullptr;
         if (!r || !pf) return;
         pf->setClipboardText(propertyValueToText(r->desc(), r->ctx_.value()));
     }).setEnabled(copyable);

    // Paste: the clipboard's text read as this property's value (a Vector keeps its size).
    const auto parsed = [](const PropertyEditorContext& ctx, const std::string& clip) -> std::optional<PropertyValue> {
        std::optional<PropertyValue> v = propertyValueFromText(ctx.desc(), clip);
        if (!v || ctx.desc().type != PropertyType::Vector) return v;
        const PropertyValue cur = ctx.value();
        const auto* now = std::get_if<PropertyVector>(&cur);
        const auto* got = std::get_if<PropertyVector>(&*v);
        if (!now || !got || now->size != got->size) return std::nullopt;
        return v;
    };
    bool pasteable = false;
    if (text && platform && !c.readOnly() && !c.error_) pasteable = parsed(c, platform->clipboardText()).has_value();
    Own::add(m, valueLabels ? StringId::PropertyMenuPasteValue : StringId::PropertyMenuPaste, [this, rowNow, parsed] {
         PropertyRow* r = rowNow();
         PlatformBackend* pf = r && context() ? context()->platform() : nullptr;
         if (!r || !pf) return;
         const std::optional<PropertyValue> v = parsed(r->ctx_, pf->clipboardText());
         if (v) {
             const std::string label = labelOf(r->desc());
             r->ctx_.applyWith(*v, detail::propertyEditLabel(*this, StringId::PropertyUndoPaste, label));
         }
     }).setEnabled(pasteable);

    if (d.meta.defaultValue) {
        Own::add(m, StringId::PropertyMenuReset, [this, rowNow] {
             PropertyRow* r = rowNow();
             if (!r || !r->desc().meta.defaultValue) return;
             const PropertyValue v = *r->desc().meta.defaultValue;
             r->ctx_.applyWith(v, detail::propertyEditLabel(*this, StringId::PropertyUndoReset, labelOf(r->desc())));
         }).setEnabled(!c.readOnly());
    }
    fillArrayMenu(m, row, before);
}

// ---- Layout ----

Size PropertyGrid::measure(Size available) {
    const float inf = std::numeric_limits<float>::infinity();
    Size out{0, 0};
    if (search_ && search_->visible()) {
        const Size s = search_->measureCached({available.w, inf});
        out = {s.w, s.h + kSearchGap};
    }
    if (!area_) return out;
    const Size a = area_->measureCached({available.w, std::max(0.f, available.h - out.h)});
    return {std::max(out.w, a.w), out.h + a.h};
}

void PropertyGrid::arrange(Rect r) {
    Widget::arrange(r);
    float y = r.y;
    if (search_ && search_->visible()) {
        const float h = search_->measureCached({r.w, std::numeric_limits<float>::infinity()}).h;
        search_->arrangeCached({r.x, y, r.w, h});
        y += h + kSearchGap;
    }
    if (area_) area_->arrangeCached({r.x, y, r.w, std::max(0.f, r.y + r.h - y)});
    if (!menu_ || (refreshInterval_ > 0 && timer_ == TimerId::Invalid) || detail::textOutdated(textsFrom_, *this))
        requestAfterLayout();
}

void PropertyGrid::afterLayout() {
    ensureMenu();
    if (detail::textOutdated(textsFrom_, *this)) followStrings();  // filled before it was in a window
    if (refreshInterval_ > 0 && timer_ == TimerId::Invalid) armTimer();
}

void PropertyGrid::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!menu_ || !win || menu_->window() == win) return;
    if (!menu_->moveTo(win->overlay())) {  // the menu is being removed: forget it
        menuGone_.disconnect();
        menuOpen_.disconnect();
        setContextMenu(nullptr);
        std::exchange(menu_, nullptr)->remove(Transition::Immediate);
    }
}

}  // namespace wb
