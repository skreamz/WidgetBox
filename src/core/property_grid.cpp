// PropertyGrid: rows, categories, search, the name column, edit transactions and the row menu.
// The built-in editors are in property_editors.cpp.
#include "widgetbox/property_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <limits>
#include <optional>
#include <utility>

#include "property_grid_internal.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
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
constexpr auto valueIndex = detail::propertyValueIndex;
constexpr auto branchType = detail::propertyBranchType;
constexpr auto errorText = detail::propertyErrorText;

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

// A chevron in `r`: pointing right while collapsed, down while expanded.
void paintChevron(Painter& p, Rect r, bool expanded, Color c) {
    const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, a = std::min(r.w, r.h) * 0.25f;
    if (expanded) {
        const Vec2 pts[] = {{cx - a, cy - a * 0.5f}, {cx, cy + a * 0.5f}, {cx + a, cy - a * 0.5f}};
        p.strokePolyline(pts, 1.5f, c);
    } else {
        const Vec2 pts[] = {{cx - a * 0.5f, cy - a}, {cx + a * 0.5f, cy}, {cx - a * 0.5f, cy + a}};
        p.strokePolyline(pts, 1.5f, c);
    }
}

// The widget itself when focusable, else its first focusable descendant (visible, enabled).
Widget* firstFocusable(Widget& w) {
    if (w.focusable() && w.visible() && w.enabled()) return &w;
    for (const auto& c : w.children())
        if (c->visible())
            if (Widget* f = firstFocusable(*c)) return f;
    return nullptr;
}

}  // namespace

// ---- PropertyEditorContext ----

PropertyEditorContext::PropertyEditorContext(PropertyGrid& grid, std::vector<std::string> path,
                                             std::shared_ptr<const PropertyDesc> desc)
    : grid_(&grid), gridAlive_(grid.alive_), path_(std::move(path)), desc_(std::move(desc)) {}

PropertyEditorContext::~PropertyEditorContext() {
    *alive_ = false;
    if (*gridAlive_ && grid_->openEdit_ == this) {
        grid_->openEdit_ = nullptr;
        if (open_) grid_->endEditAtTeardown(*this);
    }
}

std::size_t PropertyEditorContext::objectCount() const {
    return *gridAlive_ && grid_->set_ ? grid_->set_->objects : 0;
}

PropertyValue PropertyEditorContext::value(std::size_t object) const {
    return object < values_.size() ? values_[object] : PropertyValue{};
}

bool PropertyEditorContext::readOnly() const {
    return orphaned_ || !*gridAlive_ || grid_->inTeardownHook_ || !desc_->set || desc_->meta.readOnly ||
           grid_->readOnly_ || objectCount() == 0;
}

bool PropertyEditorContext::lost(const std::shared_ptr<bool>& self) const {
    if (!*self || !*gridAlive_) return true;
    if (grid_->lost(gridAlive_)) {
        // Removed from a hook of this edit: its teardown runs no further hook.
        if (open_) grid_->removedByHook_ = true;
        return true;
    }
    return orphaned_;
}

std::string PropertyEditorContext::label() const { return grid_->labelOf(*desc_); }

void PropertyEditorContext::begin() { beginWith("Edit " + label()); }

bool PropertyEditorContext::beginWith(std::string label) {
    if (open_) return true;
    closedInBegin_ = false;
    if (detached_ || readOnly()) return false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    // Text typed in another row and owed by its blur goes first.
    if (!grid_->flushOwedCommits(this) || lost(self)) return false;
    if (open_) return true;
    if (grid_->openEdit_ && grid_->openEdit_ != this) {
        grid_->commitOpenEdit();
        if (lost(self)) return false;
        if (open_) return true;
        if (readOnly()) return false;
    }
    // The snapshots, read fresh (the host may have changed values since the last refresh).
    const std::shared_ptr<const PropertyDesc> d = desc_;
    const std::size_t n = objectCount();
    std::vector<PropertyValue> before(n);
    if (d->get) {
        const std::size_t want = valueIndex(d->type);
        for (std::size_t o = 0; o < n; ++o) {
            try {
                PropertyValue v = d->get(o);
                if (v.index() == want) before[o] = std::move(v);
            } catch (...) {
                // Not restorable: left as monostate.
            }
            if (lost(self)) return false;
            if (open_) return true;  // a getter began this edit itself
            if (desc_ != d) return false;  // a getter replaced the set: these snapshots are stale
        }
    }
    before_ = std::move(before);
    setRan_ = false;
    begunEmitted_ = false;
    edit_ = PropertyEdit{PropertyEdit::Kind::Value, path_, std::move(label)};
    open_ = true;
    grid_->openEdit_ = this;
    const std::shared_ptr<const PropertySet> set = grid_->set_;  // keeps beginEdit alive while it runs
    const PropertyEdit edit = edit_;
    if (set && set->beginEdit) {
        try {
            set->beginEdit(edit);
        } catch (...) {
            // Not begun: closed without hooks, and the rest of the editor's session is ignored
            // (one gesture throws once).
            if (!lost(self)) {
                if (open_) {
                    open_ = false;
                    if (grid_->openEdit_ == this) grid_->openEdit_ = nullptr;
                }
                detached_ = true;
            }
            throw;
        }
        if (lost(self)) return false;
        if (!open_) {  // ended by a re-entrant call (setProperties): the session's next value is dropped
            closedInBegin_ = true;
            return false;
        }
    }
    begunEmitted_ = true;
    grid_->editBegun.emit(edit);
    if (lost(self)) return false;
    return open_;
}

void PropertyEditorContext::preview(const PropertyValue& v) {
    write([&v](std::size_t) { return v; });
}

void PropertyEditorContext::previewEach(
    const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn) {
    write([this, &fn](std::size_t o) { return fn(o < before_.size() ? before_[o] : PropertyValue{}, o); });
}

void PropertyEditorContext::write(const std::function<PropertyValue(std::size_t)>& value) {
    if (detached_ || readOnly()) return;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    if (!open_) {
        // The value of a session whose edit ended while it began is dropped; the next one begins anew.
        if (std::exchange(closedInBegin_, false)) return;
        if (!beginWith("Edit " + label())) {
            if (!lost(self)) closedInBegin_ = false;
            return;
        }
    }
    if (lost(self) || !open_) return;
    const std::shared_ptr<const PropertyDesc> d = desc_;  // keeps the setter alive while it runs
    const std::size_t n = std::min(objectCount(), before_.size());
    for (std::size_t o = 0; o < n; ++o) {
        if (!open_) return;  // ended by user code
        PropertyValue v = value(o);
        if (v.index() != valueIndex(d->type)) continue;  // only the type's alternative is written
        try {
            setRan_ = true;
            d->set(o, v);
        } catch (...) {
            const std::exception_ptr error = std::current_exception();
            if (lost(self)) throw;
            // The edit ends restored; the rest of the editor's session is ignored.
            if (open_) {
                try {
                    finish(false);
                } catch (...) {
                    // The setter's error is the one reported.
                }
            }
            if (!lost(self)) detached_ = true;
            std::rethrow_exception(error);
        }
        if (lost(self)) return;
    }
}

void PropertyEditorContext::commit() {
    closedInBegin_ = false;
    if (detached_) {
        detached_ = false;
        const Scope scope(*grid_);
        grid_->refreshAll();
        return;
    }
    if (open_) finish(true);
}

void PropertyEditorContext::cancel() {
    closedInBegin_ = false;
    if (detached_) {
        detached_ = false;
        const Scope scope(*grid_);
        grid_->refreshAll();
        return;
    }
    if (open_) finish(false);
}

void PropertyEditorContext::apply(const PropertyValue& v) { applyWith(v, "Edit " + label()); }

void PropertyEditorContext::applyWith(const PropertyValue& v, std::string label) {
    if (readOnly()) return;
    detached_ = false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    if (!beginWith(std::move(label))) return;
    preview(v);
    if (lost(self)) return;
    if (open_) finish(true);
}

void PropertyEditorContext::applyEach(
    const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn) {
    if (readOnly()) return;
    detached_ = false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    if (!beginWith("Edit " + label())) return;
    previewEach(fn);
    if (lost(self)) return;
    if (open_) finish(true);
}

void PropertyEditorContext::finish(bool committed) {
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    open_ = false;
    if (grid_->openEdit_ == this) grid_->openEdit_ = nullptr;
    const PropertyEdit edit = std::move(edit_);
    const bool emitted = std::exchange(begunEmitted_, false);
    const std::vector<PropertyValue> before = std::move(before_);
    before_.clear();
    const std::shared_ptr<const PropertyDesc> d = desc_;
    const std::shared_ptr<const PropertySet> set = grid_->set_;
    if (!committed && std::exchange(setRan_, false) && d->set) {
        for (std::size_t o = 0; o < before.size(); ++o) {
            if (std::holds_alternative<std::monostate>(before[o])) continue;
            try {
                d->set(o, before[o]);
            } catch (...) {
                // Restore errors are swallowed: the edit still ends.
            }
            if (lost(self)) return;
        }
    }
    setRan_ = false;
    // A throwing endEdit still ends the edit: editEnded and the refresh run, then it propagates.
    std::exception_ptr endError;
    if (set && set->endEdit) {
        try {
            set->endEdit(edit, committed);
        } catch (...) {
            endError = std::current_exception();
        }
    }
    if (!lost(self)) {
        if (emitted) grid_->editEnded.emit(edit, committed);
        if (!lost(self)) grid_->refreshAll();
    }
    if (endError) std::rethrow_exception(endError);
}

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
    float h = name_->measureCached({std::max(0.f, nameW - nameStart() - kNameGap), inf}).h;
    const float valueW = std::max(0.f, w - nameW - s.padding.right);
    if (Widget* v = valueWidget(); v && v->visible()) h = std::max(h, v->measureCached({valueW, inf}).h);
    return {w, h + s.padding.top + s.padding.bottom};
}

void PropertyRow::arrange(Rect r) {
    Widget::arrange(r);
    const Style& s = style();
    const float inf = std::numeric_limits<float>::infinity();
    const float nameW = grid_->nameWidth(r.w);
    const float top = r.y + s.padding.top;
    const float h = std::max(0.f, r.h - s.padding.top - s.padding.bottom);
    const auto place = [&](Widget& c, float x, float w) {
        const Size m = c.measureCached({w, inf});
        const float cw = c.layout().crossAlign == Align::Fill ? w : std::min(m.w, w);
        const float ch = std::min(m.h, h);
        c.arrangeCached({x, top + (h - ch) * 0.5f, std::max(0.f, cw), ch});
    };
    const float x0 = nameStart();
    place(*name_, r.x + x0, std::max(0.f, nameW - x0 - kNameGap));
    const float valueW = std::max(0.f, r.w - nameW - s.padding.right);
    for (Widget* c : {editor_, bar_, static_cast<Widget*>(note_), static_cast<Widget*>(error_)})
        if (c && c->visible()) place(*c, r.x + nameW, valueW);
}

float PropertyRow::dividerX() const { return bounds().x + grid_->nameWidth(bounds().w); }

bool PropertyRow::nearDivider(float x) const {
    return std::abs(x - dividerX()) <= PropertyGrid::kDividerZone;
}

Rect PropertyRow::arrowRect() const {
    const Rect b = bounds();
    const float x = b.x + style().padding.left + static_cast<float>(depth_) * PropertyGrid::kIndent;
    return {x, b.y, PropertyGrid::kIndent, b.h};
}

bool PropertyRow::claimsPointerAt(Vec2 p, PointerType) const { return nearDivider(p.x); }

PlatformBackend::Cursor PropertyRow::cursor() const {
    return drag_ || hoverDivider_ ? PlatformBackend::Cursor::ResizeH : PlatformBackend::Cursor::Arrow;
}

bool PropertyRow::handleEvent(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down || !expandable() || !hasFocus() || k->mods.ctrl || k->mods.alt || k->mods.super ||
            k->mods.shift)
            return false;
        switch (k->key) {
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
            drag_ = Drag{p->type, p->pointerId, p->pos.x, grid_->nameFraction()};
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
            options.label = name_->text();
            startDrag(*p, std::move(data), std::move(options));
            return true;
        }
        if (ours) {
            const float w = bounds().w;
            if (w > 0) grid_->dragNameFraction(drag_->startFraction + (p->pos.x - drag_->startX) / w);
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

void PropertyRow::captureDropped(PointerType, std::uint64_t) {
    drag_.reset();
    gripPress_.reset();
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
        if (!ctx_.lost(self)) clearDrop();
        throw;
    }
    if (ctx_.lost(self)) return DropAction::Ignore;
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
    ctx_.applyWith(*v, "Drop on " + ctx_.label());
    return true;
}

void PropertyRow::paintContent(Painter& p) {
    const Style& s = style();
    if (expandable()) {
        const Rect a = arrowRect();
        paintChevron(p, {a.x, a.y + s.padding.top, a.w, std::max(0.f, a.h - s.padding.top - s.padding.bottom)},
                     shownExpanded_, partStyle(0).foreground);
    }
    if (const std::optional<Rect> g = grip()) {
        // Two columns of three dots.
        const Color c = partStyle(1).foreground;
        const Vec2 m = g->center();
        for (int col = 0; col < 2; ++col)
            for (int row = 0; row < 3; ++row)
                p.fillRect({m.x - 3.f + 4.f * static_cast<float>(col), m.y - 5.f + 4.f * static_cast<float>(row), 2, 2}, c);
    }
    if (const auto& line = grid_->insertLine_; line && line->row == ctx_.path()) {
        const Rect b = bounds();
        p.fillRect({b.x, line->above ? b.y : b.y + b.h - 2, b.w, 2}, partStyle(2).background);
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

bool PropertyCategory::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    if (k->key == Key::Left && expanded()) {
        setExpanded(false);
        return true;
    }
    if (k->key == Key::Right && !expanded()) {
        setExpanded(true);
        return true;
    }
    return false;
}

void PropertyCategory::paintContent(Painter& p) {
    const Rect c = bounds().inset(style().padding);
    paintChevron(p, {c.x, c.y, PropertyGrid::kIndent, c.h}, shownExpanded_, partStyle(0).foreground);
    const Rect text{c.x + PropertyGrid::kIndent, c.y, std::max(0.f, c.w - PropertyGrid::kIndent), c.h};
    detail::paintText(p, *this, name_, text, style().foreground, {}, Align::Start, bounds());
}

std::span<const std::string_view> PropertyCategory::styleParts() const { return kCategoryParts; }

// ---- PropertyGrid ----

PropertyGrid::PropertyGrid() : editors_(detail::builtinPropertyEditors()) {
    search_ = &add<TextField>();
    search_->setPlaceholder("Search");
    search_->onChange([this](const std::string& text) { setFilterText(text); });
    area_ = &add<ScrollArea>();
}

PropertyGrid::~PropertyGrid() {
    // Destroyed outside a teardown (its rows still exist): the open edit ends here.
    if (openEdit_) endEditAtTeardown(*openEdit_);
    *alive_ = false;
    if (Context* c = context()) c->cancelTimer(timer_);
    menuOpen_.disconnect();
    if (menu_) {
        menuGone_.disconnect();
        std::exchange(menu_, nullptr)->remove();
    }
}

bool PropertyGrid::lost(const std::shared_ptr<bool>& alive) const { return !*alive || removalPendingFor(*this); }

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
        if (!lost(alive)) refresh();
    });
}

PropertyGrid& PropertyGrid::setReadOnly(bool on) {
    if (on == readOnly_ || inTeardownHook_) return *this;
    readOnly_ = on;
    for (const auto& [path, row] : rows_) {
        if (row->editor_) row->editor_->setEnabled(!row->ctx_.readOnly());
        if (row->bar_) showArrayCount(*row);
        row->invalidatePaint();  // the grips
    }
    return *this;
}

PropertyGrid& PropertyGrid::setCategoriesShown(bool on) {
    if (on == categoriesShown_ || inTeardownHook_) return *this;
    categoriesShown_ = on;
    const Scope scope(*this);
    reconcile(false, false);
    return *this;
}

PropertyGrid& PropertyGrid::setSearchVisible(bool on) {
    if (inTeardownHook_) return *this;
    search_->setVisible(on);
    invalidateLayout();
    return *this;
}

PropertyGrid& PropertyGrid::setFilterText(std::string text) {
    if (text == filter_ || inTeardownHook_) return *this;
    filter_ = std::move(text);
    if (filter_.empty()) filterKids_.clear();  // the search session ends
    if (search_->text() != filter_) search_->setText(filter_);
    const Scope scope(*this);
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

void PropertyGrid::setRowExpanded(const Path& path, bool on) {
    if (on == expanded_.contains(path) || inTeardownHook_) return;
    if (on) expanded_.insert(path);
    else expanded_.erase(path);
    const Scope scope(*this);
    reconcile(false, false);
}

bool PropertyGrid::categoryExpanded(const std::string& name) const { return !collapsed_.contains(name); }

void PropertyGrid::setCategoryExpanded(const std::string& name, bool on) {
    if (on == categoryExpanded(name) || inTeardownHook_) return;
    if (on) collapsed_.erase(name);
    else collapsed_.insert(name);
    const Scope scope(*this);
    reconcile(false, false);
}

bool PropertyGrid::commitOpenEdit() {
    const std::shared_ptr<bool> alive = alive_;
    if (openEdit_) openEdit_->commit();
    return !lost(alive);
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
        if (lost(alive)) return false;
    }
    return true;
}

void PropertyGrid::endEditAtTeardown(PropertyEditorContext& c) {
    c.open_ = false;
    if (openEdit_ == &c) openEdit_ = nullptr;
    if (removedByHook_ || inTeardownHook_) return;  // removed from this edit's own hooks
    // The grid is dying: rows and headers may already be destroyed, so the hook finds none.
    rows_.clear();
    categories_.clear();
    footers_.clear();
    const std::shared_ptr<const PropertySet> set = set_;
    if (!set || !set->endEdit) return;
    const PropertyEdit edit = c.edit_;
    inTeardownHook_ = true;
    try {
        set->endEdit(edit, true);
    } catch (...) {
        // Teardown cannot report it.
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
            std::optional<std::string> error;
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
                    error = errorText(std::current_exception());
                }
                if (lost(alive) || generation_ != gen) return false;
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
                        if (lost(alive) || generation_ != gen) return false;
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
            return !lost(alive) && generation_ == gen;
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
            // A row whose key's factory changed (setEditor) is built again.
            if (it->second->editorKey_ == key && it->second->factory_ == factoryFor(key)) keep.insert(n.path);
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
            newFooters.emplace(n.path, FooterWidget{w, kind});
            continue;
        }
        if (!n.desc) {
            PropertyCategory* c = nullptr;
            if (auto it = categories_.find(n.category); it != categories_.end()) {
                c = it->second;
                place(*c);
            } else {
                c = &area_->insert<PropertyCategory>(index++, PropertyCategory::Passkey{}, *this, n.category);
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
            row->ctx_.desc_ = n.desc;
            row->name_->setText(labelOf(*n.desc));
            row->Widget::setTooltip(n.desc->meta.tooltip);
            reused.push_back(row);
        } else {
            row = &area_->insert<PropertyRow>(index++, PropertyRow::Passkey{}, *this, n.path, n.desc, n.depth);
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
    for (const auto& [path, row] : rows_)
        if (auto it = newRows.find(path); it == newRows.end() || it->second != row) dropRow(*row);  // gone or replaced
    for (const auto& [name, c] : categories_)
        if (!newCats.contains(name)) c->remove();
    for (const auto& [p, f] : footers_)
        if (auto it = newFooters.find(p); it == newFooters.end() || it->second.widget != f.widget) f.widget->remove();
    rows_ = std::move(newRows);
    categories_ = std::move(newCats);
    footers_ = std::move(newFooters);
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
            if (lost(alive) || generation_ != gen) {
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
    if (key.empty() && branchType(d.type)) {  // an Object or Array row without an editor
        if (d.type == PropertyType::Array && row.expandable()) buildArrayBar(row);
        return nullptr;
    }
    const std::shared_ptr<const PropertyEditorFactory> f = factory ? std::move(factory) : factoryFor(key);
    const auto note = [&](std::string text, const char* tag) {
        if (!row.note_) row.note_ = &row.add<Label>("");
        row.note_->setText(std::move(text));
        row.note_->setTag(tag);
    };
    if (!f || !f->create) {
        note("No editor for '" + key + "'", "property-note");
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
        note(errorText(error), "property-error");
        return error;
    }
    row.editor_ = e;
    if (auto* nf = dynamic_cast<NumberField*>(e))
        if (auto* dl = dynamic_cast<DragLabel*>(row.name_)) dl->setTarget(nf);
    return nullptr;
}

void PropertyGrid::dropRow(PropertyRow& row) {
    row.ctx_.orphaned_ = true;
    if (openEdit_ == &row.ctx_) openEdit_ = nullptr;
    row.remove();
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
    std::optional<std::string> error;
    if (want != std::variant_npos && d->get) {
        for (std::size_t o = 0; o < n; ++o) {
            try {
                PropertyValue v = d->get(o);
                if (v.index() == want) values[o] = std::move(v);
                else if (!error) error = "Error: the getter answered a value of another type";
            } catch (...) {
                if (!error) error = errorText(std::current_exception());
            }
            if (lost(alive)) return false;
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
    const std::optional<std::string>& error = row.ctx_.error_ ? row.ctx_.error_ : row.kidsError_;
    if (error) {
        if (!row.error_) {
            row.error_ = &row.add<Label>("");
            row.error_->setTag("property-error");
            row.error_->setElide(true);
        }
        row.error_->setText(*error);
        row.error_->setVisible(true);
        for (Widget* w : {row.editor_, row.bar_, static_cast<Widget*>(row.note_)})
            if (w) w->setVisible(false);
        row.invalidateLayout();
        return true;
    }
    if (row.error_ && row.error_->visible()) {
        row.error_->setVisible(false);
        row.invalidateLayout();
    }
    for (Widget* w : {row.editor_, row.bar_, static_cast<Widget*>(row.note_)})
        if (w) w->setVisible(true);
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
        Widget* old = std::exchange(row.editor_, nullptr);
        bool hadFocus = false;
        if (Window* win = window())
            for (Widget* w = win->focusedWidget(); w && !hadFocus; w = w->parent()) hadFocus = w == old;
        c.flush_ = nullptr;
        if (auto* dl = dynamic_cast<DragLabel*>(row.name_); dl && dl->target() == old) dl->setTarget(nullptr);
        old->remove();
        if (std::exception_ptr e = buildEditor(row, row.factory_)) std::rethrow_exception(e);
        if (lost(alive) || !*token || c.orphaned_) return !lost(alive);
        if (!row.editor_) return true;
        // Focus moves to the new editor (focus handlers are user code).
        if (hadFocus) {
            if (Widget* target = firstFocusable(*row.editor_)) target->focus();
            if (lost(alive)) return false;
            if (!*token || c.orphaned_ || !row.editor_) return true;
        }
    }
    row.editor_->setVisible(true);
    row.editor_->setEnabled(!c.readOnly());
    if (!row.factory_ || !row.factory_->refresh) return true;
    const std::shared_ptr<bool> alive = alive_;
    const std::shared_ptr<const PropertyEditorFactory> f = row.factory_;  // stays alive while it runs
    f->refresh(*row.editor_, c);
    return !lost(alive);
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
    if (lost(alive)) return false;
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
    PlatformBackend* platform = context() ? context()->platform() : nullptr;
    if (!row) {
        menu_->addAction("Copy", [] {}).setEnabled(false);
        menu_->addAction("Paste", [] {}).setEnabled(false);
        return;
    }
    const PropertyEditorContext& c = row->ctx_;
    const PropertyDesc& d = c.desc();
    const bool text = hasTextForm(d.type) && valueIndex(d.type) != std::variant_npos;
    const Path path = c.path();
    const std::shared_ptr<bool> alive = alive_;
    // The row of `path` when the action runs, if the grid and the row are still there.
    const auto rowNow = [this, alive, path]() -> PropertyRow* {
        if (!*alive || lost(alive)) return nullptr;
        return rowFor(path);
    };

    const bool copyable = text && platform && !c.error_ && !c.mixed() && c.objectCount() > 0;
    menu_->addAction("Copy", [this, rowNow] {
              PropertyRow* r = rowNow();
              PlatformBackend* pf = context() ? context()->platform() : nullptr;
              if (!r || !pf) return;
              pf->setClipboardText(propertyValueToText(r->desc(), r->ctx_.value()));
          })
        .setEnabled(copyable);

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
    menu_->addAction("Paste", [this, rowNow, parsed] {
              PropertyRow* r = rowNow();
              PlatformBackend* pf = context() ? context()->platform() : nullptr;
              if (!r || !pf) return;
              const std::optional<PropertyValue> v = parsed(r->ctx_, pf->clipboardText());
              if (v) r->ctx_.applyWith(*v, "Paste " + labelOf(r->desc()));
          })
        .setEnabled(pasteable);

    if (d.meta.defaultValue) {
        menu_->addAction("Reset to Default", [this, rowNow] {
                  PropertyRow* r = rowNow();
                  if (!r || !r->desc().meta.defaultValue) return;
                  const PropertyValue v = *r->desc().meta.defaultValue;
                  r->ctx_.applyWith(v, "Reset " + labelOf(r->desc()));
              })
            .setEnabled(!c.readOnly());
    }
    fillArrayMenu(*row);
}

// ---- Layout ----

Size PropertyGrid::measure(Size available) {
    const float inf = std::numeric_limits<float>::infinity();
    Size out{0, 0};
    if (search_->visible()) {
        const Size s = search_->measureCached({available.w, inf});
        out = {s.w, s.h + kSearchGap};
    }
    const Size a = area_->measureCached({available.w, std::max(0.f, available.h - out.h)});
    return {std::max(out.w, a.w), out.h + a.h};
}

void PropertyGrid::arrange(Rect r) {
    Widget::arrange(r);
    float y = r.y;
    if (search_->visible()) {
        const float h = search_->measureCached({r.w, std::numeric_limits<float>::infinity()}).h;
        search_->arrangeCached({r.x, y, r.w, h});
        y += h + kSearchGap;
    }
    area_->arrangeCached({r.x, y, r.w, std::max(0.f, r.y + r.h - y)});
    if (!menu_ || (refreshInterval_ > 0 && timer_ == TimerId::Invalid)) requestAfterLayout();
}

void PropertyGrid::afterLayout() {
    ensureMenu();
    if (refreshInterval_ > 0 && timer_ == TimerId::Invalid) armTimer();
}

void PropertyGrid::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!menu_ || !win || menu_->window() == win) return;
    if (!menu_->moveTo(win->overlay())) {  // the menu is being removed: forget it
        menuGone_.disconnect();
        menuOpen_.disconnect();
        setContextMenu(nullptr);
        std::exchange(menu_, nullptr)->remove();
    }
}

}  // namespace wb
