// GridView: an ItemView of tiles flowed into columns, with 2D keys and marquee selection.
#include "widgetbox/grid_view.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "list_edit.hpp"
#include "mirror.hpp"
#include "skin_paint.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

// "track" was appended in 3d: the indices of the earlier parts never change.
// "refresh" (batch 9) appended: ScrollArea's pull-to-refresh indicator.
constexpr std::array<std::string_view, 5> kParts{"thumb", "marquee", "dropIndicator", "track", "refresh"};
constexpr std::size_t kMaxColumns = std::size_t{1} << 20;

float finitePositiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

Insets cleanInsets(Insets i) {
    return {finitePositiveOr0(i.left), finitePositiveOr0(i.top), finitePositiveOr0(i.right),
            finitePositiveOr0(i.bottom)};
}

Rect spanning(Vec2 a, Vec2 b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(a.x - b.x), std::abs(a.y - b.y)};
}

}  // namespace

GridView::GridView() : ItemView("GridCell") { ItemView::setDropOnItems(true); }

GridView::~GridView() { stopAutoScroll(); }

GridView& GridView::setModel(std::shared_ptr<ListModel> model) {
    // Disconnected before the old model may go with the last reference.
    inserted_.disconnect();
    removed_.disconnect();
    moved_.disconnect();
    changed_.disconnect();
    reset_.disconnect();
    model_ = std::move(model);
    if (marquee_) {
        marquee_->base.clear();
        marquee_->before.clear();
        marquee_->asked.clear();
        marquee_->off.clear();
    }
    if (model_) {
        watchModel(*model_);
        inserted_ = model_->rowsInserted.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Inserted, f, n); });
        removed_ = model_->rowsRemoved.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Removed, f, n); });
        moved_ = model_->rowsMoved.connect(
            [this](std::size_t f, std::size_t n, std::size_t to) { rowsSignalled(ModelSignal::Moved, f, n, to); });
        changed_ = model_->rowsChanged.connect(
            [this](std::size_t f, std::size_t n) { rowsSignalled(ModelSignal::Changed, f, n); });
        reset_ = model_->reset.connect([this] { rowsSignalled(ModelSignal::Reset); });
    } else {
        unwatchModel();
    }
    itemsReset(model_ ? model_->rowCount() : 0);
    return *this;
}

std::optional<std::size_t> GridView::modelRowCount() const { return model_ ? model_->rowCount() : 0; }

void GridView::applyRowChange(const RowChange& c, bool more) {
    if (marquee_) {
        marquee_->asked.clear();
        marquee_->off.clear();
    }
    // A marquee's base selection follows the keys as the selection does.
    if (marquee_) {
        for (ItemSelection* s : {&marquee_->base, &marquee_->before}) {
            switch (c.kind) {
            case ModelSignal::Inserted: s->shiftInserted(c.first, c.n); break;
            case ModelSignal::Removed: s->shiftRemoved(c.first, c.n); break;
            case ModelSignal::Moved:
                if (c.first < count()) {
                    const std::size_t n = std::min(c.n, count() - c.first);
                    s->moveKeys(c.first, n, std::min(c.to, count() - n));
                }
                break;
            case ModelSignal::Reset: s->clear(); break;
            case ModelSignal::Changed: break;
            }
        }
    }
    ItemView::applyRowChange(c, more);
}

GridView& GridView::setCellSize(Size s) {
    s = {std::isfinite(s.w) ? std::max(s.w, 1.f) : 1.f, std::isfinite(s.h) ? std::max(s.h, 1.f) : 1.f};
    if (s == cell_) return *this;
    cell_ = s;
    if (const std::optional<std::size_t> c = currentIndex()) requestReveal(*c, RevealAlign::Nearest, false);
    invalidateLayout();
    return *this;
}

GridView& GridView::setCellSpacing(float s) {
    s = finitePositiveOr0(s);
    if (s == gap_) return *this;
    gap_ = s;
    if (const std::optional<std::size_t> c = currentIndex()) requestReveal(*c, RevealAlign::Nearest, false);
    invalidateLayout();
    return *this;
}

namespace {
// A minimum cell width, cleaned: non-finite or negative is 0, and (0, 1) is 1.
float cleanMinWidth(float w) {
    w = finitePositiveOr0(w);
    return w > 0 ? std::max(w, 1.f) : w;
}
}  // namespace

GridView& GridView::setMinCellWidth(float w) {
    w = cleanMinWidth(w);
    if (w == minW_ && !minWFor_) return *this;
    minW_ = w;
    minWFor_ = nullptr;
    if (const std::optional<std::size_t> c = currentIndex()) requestReveal(*c, RevealAlign::Nearest, false);
    invalidateLayout();
    return *this;
}

GridView& GridView::setMinCellWidthFor(std::function<float()> f) {
    if (!f && !minWFor_) return *this;  // still none
    minWFor_ = std::move(f);
    minWAsked_ = 0;  // until the next layout asks the new function
    if (const std::optional<std::size_t> c = currentIndex()) requestReveal(*c, RevealAlign::Nearest, false);
    invalidateLayout();
    return *this;
}

void GridView::askMinWidth() {
    if (minWFor_) minWAsked_ = cleanMinWidth(minWFor_());  // user code: computes a width only
}

GridView& GridView::setCellHeightForWidth(std::function<float(float)> f) {
    if (!f && !heightFor_) return *this;  // still none
    heightFor_ = std::move(f);
    heightForW_ = -1;  // forget the old function's height
    if (const std::optional<std::size_t> c = currentIndex()) requestReveal(*c, RevealAlign::Nearest, false);
    invalidateLayout();
    return *this;
}

std::optional<std::size_t> GridView::indexOfKey(ItemKey key) const {
    if (key >= count()) return std::nullopt;
    return static_cast<std::size_t>(key);
}

void GridView::bindItem(ViewItem& item, std::size_t index) {
    setItemLayout(item, ViewItem::Layout::Tile);
    if (!model_) {
        item.setText({});
        item.setIcon(std::nullopt);
        return;
    }
    // Held across the calls: a handler they run may replace the model.
    const std::shared_ptr<ListModel> m = model_;
    bindText(item, [&](std::string& out) { m->textInto(index, 0, out); });
    item.setIcon(m->icon(index, 0));
}

std::string GridView::itemText(std::size_t index) {
    const std::shared_ptr<ListModel> m = model_;
    return m && index < m->rowCount() ? m->text(index, 0) : std::string();
}

void GridView::itemTextInto(std::size_t index, std::string& out) {
    const std::shared_ptr<ListModel> m = model_;
    if (m && index < m->rowCount()) m->textInto(index, 0, out);
    else out.clear();
}

bool GridView::keyEnabled(ItemKey key) const { return detail::rowEnabled(model_, key); }

bool GridView::canEditItem(ItemKey key, std::size_t column) const {
    return column == 0 && detail::canEditCell(model_, key, 0);
}

std::optional<std::string> GridView::commitItemEdit(ItemKey key, std::size_t column, std::string text) {
    if (column != 0) return ItemView::commitItemEdit(key, column, std::move(text));
    return detail::commitCell(model_, key, 0, std::move(text));
}

std::optional<std::string> GridView::modelEditText(ItemKey key, std::size_t column) const {
    return column == 0 ? detail::cellEditText(model_, key, 0) : std::nullopt;
}

std::string GridView::editText(ItemKey key, std::size_t column) const {
    if (column != 0) return {};
    if (std::optional<std::string> text = modelEditText(key, 0)) return *std::move(text);
    return detail::cellText(model_, key, 0);
}

std::span<const std::string_view> GridView::styleParts() const { return kParts; }

void GridView::describeAccessibility(AccessInfo& out) const {
    ItemView::describeAccessibility(out);
    const std::size_t cols = std::max<std::size_t>(cols_, 1);
    out.rowCount = static_cast<int>(std::min<std::size_t>((count() + cols - 1) / cols, 1u << 30));
    out.columnCount = static_cast<int>(std::min<std::size_t>(cols, 1u << 30));
}

void GridView::describeAccessibilityRow(std::size_t index, AccessInfo& out) const {
    ItemView::describeAccessibilityRow(index, out);
    const std::size_t cols = std::max<std::size_t>(cols_, 1);
    out.rowIndex = static_cast<int>(std::min<std::size_t>(index / cols, 1u << 30));
    out.columnIndex = static_cast<int>(index % cols);
}

// ---- Geometry (no user code but the height function, in cellFor) ----

std::size_t GridView::columnsFor(float width) const {
    // A minimum width counts the cells of at least that width; the cells then widen (cellFor).
    const float inUse = minCellWidth();
    const double minW = inUse > 0 ? inUse : cell_.w;
    const double avail = static_cast<double>(finitePositiveOr0(width)) - pad_.left - pad_.right + gap_;
    const double n = std::floor(avail / (minW + gap_));
    if (!(n >= 1)) return 1;
    return n >= static_cast<double>(kMaxColumns) ? kMaxColumns : static_cast<std::size_t>(n);
}

Size GridView::cellFor(float width) const {
    Size s = cell_;
    if (minCellWidth() > 0) {
        // The cells fill the row exactly: the width comes from the column count, never the
        // count from the width, so rounding cannot lose a column.
        const std::size_t cols = columnsFor(width);
        const double avail = static_cast<double>(finitePositiveOr0(width)) - pad_.left - pad_.right;
        const double w = (avail - static_cast<double>(gap_) * static_cast<double>(cols - 1)) / static_cast<double>(cols);
        s.w = std::isfinite(w) ? std::max(static_cast<float>(w), 1.f) : 1.f;
    }
    if (heightFor_) {
        if (s.w != heightForW_) {
            const float h = heightFor_(s.w);  // user code: computes a height only
            heightForW_ = s.w;
            heightForH_ = std::isfinite(h) ? std::max(h, 1.f) : 1.f;
        }
        s.h = heightForH_;
    }
    return s;
}

Size GridView::contentExtent(Size viewport) const {
    const float w = finitePositiveOr0(viewport.w);
    const std::size_t cols = columnsFor(w);
    const std::size_t rows = (count() + cols - 1) / cols;
    const double st = static_cast<double>(cellFor(w).h) + gap_;
    const double h = static_cast<double>(pad_.top) + pad_.bottom +
                     (rows > 0 ? static_cast<double>(rows) * st - gap_ : 0.0);
    return {w, static_cast<float>(h)};
}

float GridView::visibleRowsExtent(float rows, float width) const {
    const double gaps = std::max(0.0, std::ceil(static_cast<double>(rows)) - 1.0);
    const double h = static_cast<double>(pad_.top) + pad_.bottom + static_cast<double>(rows) * cellFor(width).h +
                     gaps * gap_;
    return static_cast<float>(h);
}

Rect GridView::itemBox(std::size_t index, Rect contentBox) const {
    const std::size_t cols = columnsFor(contentBox.w);
    const Size cell = cellFor(contentBox.w);
    const std::size_t row = index / cols, col = index % cols;
    const double sx = static_cast<double>(cell.w) + gap_, sy = static_cast<double>(cell.h) + gap_;
    return {static_cast<float>(contentBox.x + pad_.left + static_cast<double>(col) * sx),
            static_cast<float>(contentBox.y + pad_.top + static_cast<double>(row) * sy), cell.w, cell.h};
}

std::pair<std::size_t, std::size_t> GridView::visibleRange(Rect contentBox, Rect viewport) const {
    const std::size_t n = count();
    if (n == 0) return {0, 0};
    const std::size_t cols = columnsFor(contentBox.w);
    const double rows = static_cast<double>((n + cols - 1) / cols);
    const double st = static_cast<double>(cellFor(contentBox.w).h) + gap_;
    const double y0 = static_cast<double>(viewport.y) - contentBox.y - pad_.top;
    const double y1 = y0 + viewport.h;
    if (!std::isfinite(y0) || !std::isfinite(y1)) return {0, 0};
    // The first row whose cells end below y0 (a row spans [r * st, r * st + cell.h)), and the
    // rows starting above y1; at least one row, so a point query (indexAt) sees a whole row.
    double first = std::clamp(std::floor((y0 + gap_) / st), 0.0, rows);
    double last = std::clamp(std::ceil(y1 / st), 0.0, rows);
    if (last <= first) last = std::min(first + 1, rows);
    const auto a = static_cast<std::size_t>(first) * cols;
    const auto b = std::min(n, static_cast<std::size_t>(last) * cols);
    return {std::min(a, b), b};
}

Size GridView::measureContent(Size available) {
    pad_ = cleanInsets(style().padding);
    // The height function is asked afresh in each measure, as in each arrange (whose own
    // measures, through ScrollArea::arrange, keep what it asked).
    if (!arranging_) heightForW_ = -1;
    askMinWidth();  // user code: the minimum width function, if any
    // Columns come from the viewport's width: with horizontal scrolling the measure is asked
    // along an infinite width, so the last arrange's viewport width (else the bounds') is used.
    if (!std::isfinite(available.w)) available.w = width_ > 0 ? width_ : finitePositiveOr0(bounds().w);
    return ItemView::measureContent(available);
}

void GridView::arrange(Rect r) {
    pad_ = cleanInsets(style().padding);
    heightForW_ = -1;  // the height function is asked afresh in each layout
    askMinWidth();     // and so is the minimum width function (user code)
    // The columns fill the content viewport: the width less a scrollbar gutter's room.
    width_ = finitePositiveOr0(contentViewportFor({r.w, r.h}).w);
    const std::size_t cols = columnsFor(width_);
    const Size box = cellFor(width_);  // user code: the height function, if any
    const float st = box.h + gap_;
    // A reflow keeps the first visible cell's grid row at the top, at the same fraction of a
    // row (no user code: the offset is a request the arrange below applies, clamped).
    if (laidOut_ && count() > 0 && lastStride_ > 0 &&
        (cols != lastCols_ || st != lastStride_ || pad_.top != lastPadTop_)) {
        Vec2 off = pendingScrollOffset();
        const double rows = static_cast<double>((count() + lastCols_ - 1) / lastCols_);
        const double row = std::clamp(std::floor((static_cast<double>(off.y) - lastPadTop_ + lastGap_) / lastStride_), 0.0,
                                      std::max(0.0, rows - 1));
        if (!(row == 0 && off.y <= lastPadTop_)) {
            const std::size_t firstCell = std::min(static_cast<std::size_t>(row) * lastCols_, count() - 1);
            const double frac = (off.y - (lastPadTop_ + row * lastStride_)) / lastStride_;
            const double newRow = static_cast<double>(firstCell / cols);
            off.y = static_cast<float>(pad_.top + newRow * st + frac * st);
            setArrangeOffset(off);
        }
    }
    laidOut_ = true;
    lastCols_ = cols;
    lastStride_ = st;
    lastGap_ = gap_;
    lastPadTop_ = pad_.top;
    cols_ = cols;
    box_ = box;
    arranging_ = true;
    ItemView::arrange(r);
    arranging_ = false;
    if (marquee_ && marquee_->fromRight != fromRight()) requestAfterLayout();  // to select again there
}

void GridView::themeChanged() {
    ItemView::themeChanged();
    heightForW_ = -1;  // a function reading the theme or the fonts gives a new height (and the
                       // minimum width function is asked again by the layout this asks for)
    invalidateLayout();
}

double GridView::fromStart(float x) const {
    const Rect cb = contentBox();
    return fromRight() ? static_cast<double>(cb.x) + cb.w - x : static_cast<double>(x) - cb.x;
}

Vec2 GridView::toContent(Vec2 p) const { return {static_cast<float>(fromStart(p.x)), p.y - contentBox().y}; }

Vec2 GridView::toWindow(Vec2 p) const {
    const Rect cb = contentBox();
    return {fromRight() ? cb.x + cb.w - p.x : cb.x + p.x, cb.y + p.y};
}

// ---- Keys ----

bool GridView::handleItemKey(const KeyEvent& k) {
    const Modifiers& m = k.mods;
    const Context* ctx = context();
    const bool apple = ctx && ctx->appleModifiers();
    if (m.alt || (apple ? m.ctrl : m.super)) return false;  // a command modifier that is not Primary
    const std::size_t n = count();
    if (n == 0) return false;
    const std::size_t cols = std::max<std::size_t>(cols_, 1);
    const std::size_t last = n - 1, lastRow = last / cols;
    const float rowsFit = std::floor((contentViewportSize().h - pad_.top - pad_.bottom + gap_) / stride());
    const std::size_t page = rowsFit >= 1 ? static_cast<std::size_t>(rowsFit) : 1;
    const std::optional<std::size_t> cur = currentIndex();
    const std::size_t c = cur.value_or(0), row = c / cols, col = c % cols;
    // Up or down by `rows` grid rows, keeping the column (clamped to the last cell).
    auto byRows = [&](bool down, std::size_t rows) {
        const std::size_t r = down ? std::min(row + std::min(rows, lastRow - row), lastRow) : row - std::min(row, rows);
        return std::min(last, r * cols + col);
    };
    std::optional<std::size_t> to;
    bool forward = false, rows = false;
    // Left and Right go the way they point: in a right-to-left layout the next cell is at the left.
    switch (detail::sided(k.key, fromRight())) {
    case Key::Left: to = cur && c > 0 ? c - 1 : c; break;
    case Key::Right: to = cur ? std::min(c + 1, last) : 0; forward = true; break;
    case Key::Up: to = cur ? byRows(false, 1) : 0; rows = true; break;
    case Key::Down: to = cur ? byRows(true, 1) : 0; forward = rows = true; break;
    case Key::PageUp: to = cur ? byRows(false, page) : 0; rows = true; break;
    case Key::PageDown: to = cur ? byRows(true, page) : 0; forward = rows = true; break;
    default: return false;
    }
    // On in the column, unless the partial last row has no cell there and another stands in for it.
    const bool column = rows && cur && *to % cols == col;
    to = nearestEnabled(*to, forward, column ? cols : 1);  // user code
    if (to) moveCurrent(*to, m.shift, m.primary, k.key == Key::PageUp || k.key == Key::PageDown);
    return true;
}

// ---- Input ----

bool GridView::cancelPointerGesture() {
    if (!marquee_) return false;
    // Cancels the marquee: the selection goes back to what the press found.
    ItemSelection before = std::move(marquee_->before);
    endMarquee();
    if (before != selection()) ItemView::setSelection(std::move(before));  // user code
    return true;
}

bool GridView::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        if (p->type != PointerType::Touch && handleMarquee(*p)) return true;
        return ItemView::handleEvent(e);
    }
    if (auto* g = std::get_if<GamepadEvent>(&e); g && g->down && hasInputFocus() && count() > 0) {
        Key k = Key::Unknown;
        switch (g->button) {
        case GamepadButton::DPadLeft: k = Key::Left; break;
        case GamepadButton::DPadRight: k = Key::Right; break;
        case GamepadButton::DPadUp: k = Key::Up; break;
        case GamepadButton::DPadDown: k = Key::Down; break;
        default: break;
        }
        if (k != Key::Unknown) {
            const KeyMove nav(*this);
            return handleItemKey(KeyEvent{k, true, false, {}});
        }
    }
    return ItemView::handleEvent(e);
}

bool GridView::handleMarquee(const PointerEvent& p) {
    const bool mine = marquee_ && marquee_->type == p.type && marquee_->pointerId == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
        if (mine) return true;  // a chorded button joins the marquee's press
        if (marquee_) return false;  // one marquee at a time: another pointer presses as usual
        if (p.button != 0 || selectionMode() != SelectionMode::Multi || !bounds().contains(p.pos) ||
            claimsPointerAt(p.pos, p.type) || indexAt(p.pos))
            return false;
        stopFling();
        Window* const win = window();
        if (!hasFocus()) {
            focus();  // user code: focused and blurred handlers
            if (window() != win || removalPendingFor(*this)) return true;
        }
        if (!capturePointer(p)) return false;
        marquee_ = Marquee{p.type, p.pointerId, toContent(p.pos), p.pos,
                           p.mods.primary ? selection() : ItemSelection{}, selection(), fromRight(), {}, {}};
        invalidatePaint();
        applyMarquee();
        return true;
    }
    case PointerAction::Move: {
        if (!mine) return false;
        if (!holdsCapture(p)) {
            endMarquee();
            return false;
        }
        marquee_->pos = p.pos;
        invalidatePaint();
        Window* const win = window();
        applyMarquee();  // user code
        if (window() != win || removalPendingFor(*this) || !marquee_) return true;
        if (nearAutoScrollEdge(p.pos)) armAutoScroll();
        else stopAutoScroll();
        return true;
    }
    case PointerAction::Up:
        if (!mine) return false;
        if (p.button == 0) endMarquee();
        return true;
    case PointerAction::Cancel:
        if (!mine) return false;
        endMarquee();
        return true;
    case PointerAction::Leave: return false;
    }
    return false;
}

std::optional<Rect> GridView::marquee() const {
    if (!marquee_) return std::nullopt;
    return spanning(toWindow(marquee_->start), marquee_->pos);
}

bool GridView::addEnabledCells(ItemSelection& out, std::size_t a, std::size_t b) {
    // f(x, y) for every run of cells in [a, b] that s does not hold.
    const auto outside = [&](const ItemSelection& s, auto&& f) {
        const auto r = s.ranges();
        ItemKey from = a;
        for (auto it = std::lower_bound(r.begin(), r.end(), from,
                                        [](const ItemSelection::Range& x, ItemKey k) { return x.last < k; });
             it != r.end() && it->first <= b; ++it) {
            if (it->first > from) f(from, it->first - 1);
            from = it->last + 1;
        }
        if (from <= b) f(from, ItemKey{b});
    };
    const std::uint64_t gen = rowsGeneration();
    ItemSelection off;
    outside(marquee_->asked, [&](ItemKey x, ItemKey y) {
        for (ItemKey k = x; k <= y && rowsGeneration() == gen; ++k)
            if (!itemEnabled(static_cast<std::size_t>(k))) off.add(k, k);  // user code
    });
    if (!marquee_ || rowsGeneration() != gen) return false;
    for (const ItemSelection::Range& r : off.ranges()) marquee_->off.add(r.first, r.last);
    marquee_->asked.add(a, b);
    outside(marquee_->off, [&](ItemKey x, ItemKey y) { out.add(x, y); });
    return true;
}

void GridView::applyMarquee() {
    if (!marquee_) return;
    ItemSelection next = marquee_->base;
    const std::size_t n = count();
    if (n > 0) {
        // The marquee in content units.
        const Rect r = spanning(marquee_->start, toContent(marquee_->pos));
        const std::size_t cols = columnsFor(contentSize().w);
        const Size cell = cellFor(contentSize().w);
        const double lastRow = static_cast<double>((n - 1) / cols);
        const double sx = static_cast<double>(cell.w) + gap_, sy = static_cast<double>(cell.h) + gap_;
        // The columns and rows whose cells meet [r.x, r.x + r.w] x [r.y, r.y + r.h]: a cell
        // spans [start, start + size).
        const double c0 = std::max(0.0, std::floor((r.x - pad_.left - cell.w) / sx) + 1);
        const double c1 = std::min(static_cast<double>(cols - 1), std::floor((r.x + r.w - pad_.left) / sx));
        const double r0 = std::max(0.0, std::floor((r.y - pad_.top - cell.h) / sy) + 1);
        const double r1 = std::min(lastRow, std::floor((r.y + r.h - pad_.top) / sy));
        if (std::isfinite(c0) && std::isfinite(c1) && std::isfinite(r0) && std::isfinite(r1) && c0 <= c1 && r0 <= r1) {
            const auto ca = static_cast<std::size_t>(c0), cb = static_cast<std::size_t>(c1);
            const auto ra = static_cast<std::size_t>(r0), rb = static_cast<std::size_t>(r1);
            if (ca == 0 && cb == cols - 1) {
                // Whole rows: one range.
                if (!addEnabledCells(next, ra * cols, std::min(n - 1, rb * cols + cb))) return;
            } else {
                for (std::size_t row = ra; row <= rb; ++row) {
                    const std::size_t a = row * cols + ca;
                    if (a >= n) break;
                    if (!addEnabledCells(next, a, std::min(n - 1, row * cols + cb))) return;
                }
            }
        }
    }
    if (next != selection()) ItemView::setSelection(std::move(next));  // user code
}

void GridView::afterLayout() {
    // Its start went to the other side with the cell it is on: other cells are between it and the pointer.
    if (marquee_ && marquee_->fromRight != fromRight()) {
        marquee_->fromRight = fromRight();
        Window* const win = window();
        applyMarquee();  // user code
        if (window() != win || removalPendingFor(*this)) return;
    }
    ItemView::afterLayout();
}

void GridView::paintOverChildren(Painter& p) {
    ItemView::paintOverChildren(p);  // the scrollbars and the drop indicator
    const std::optional<Rect> r = marquee();
    if (!r) return;
    const Style& s = partStyle(1);
    p.pushClip(bounds());
    {
        detail::PartEffects fx(p, *this, 2, *r, s);
        detail::paintSkinOrFill(p, *this, 2, *r, s, s.radius);
        if (s.border.a > 0 && s.borderWidth > 0) p.strokeRoundedRect(*r, s.radius, s.borderWidth, s.border);
    }
    p.popClip();
}

void GridView::endMarquee() {
    if (!marquee_) return;
    marquee_.reset();
    stopAutoScroll();
    invalidatePaint();
}

void GridView::captureDropped(PointerType type, std::uint64_t pointerId) {
    ItemView::captureDropped(type, pointerId);
    if (marquee_ && marquee_->type == type && marquee_->pointerId == pointerId) endMarquee();
}

void GridView::itemDragStarted(const PointerEvent& p) {
    if (marquee_ && marquee_->type == p.type && marquee_->pointerId == p.pointerId) endMarquee();
}

// ---- Drop positions (no user code) ----

std::optional<ItemView::DropPlace> GridView::dropPlaceAt(Vec2 p) const {
    if (!bounds().contains(p)) return std::nullopt;
    const std::size_t n = count();
    const Rect cb = contentBox();
    const std::size_t cols = columnsFor(cb.w);
    const Size cell = cellFor(cb.w);
    // A vertical line in the spacing before cell i, or after it.
    auto lineAt = [&](std::size_t i, bool after) {
        const Rect b = itemBox(i, cb);
        return placed(cb, {after ? b.x + b.w + gap_ * 0.5f : b.x - gap_ * 0.5f, b.y, 0, b.h});
    };
    DropPlace place;
    if (n == 0) {
        place.box = placed(cb, {cb.x + pad_.left, cb.y + pad_.top, 0, cell.h});
        return place;
    }
    const double sx = static_cast<double>(cell.w) + gap_;
    const double lx = fromStart(p.x) - pad_.left, ly = static_cast<double>(p.y) - cb.y - pad_.top;
    const double row = std::max(0.0, std::floor(ly / (static_cast<double>(cell.h) + gap_)));
    const double col = std::clamp(std::floor(lx / sx), 0.0, static_cast<double>(cols - 1));
    const double at = row * static_cast<double>(cols) + col;
    if (!std::isfinite(at) || at >= static_cast<double>(n)) {
        place.position.index = n;  // after the last cell
        place.box = lineAt(n - 1, true);
        return place;
    }
    const auto i = static_cast<std::size_t>(at);
    const double x = lx - col * sx;  // inside the cell (the spacing after it: past cell.w)
    const double w = cell.w;
    DropSide side = x < w * 0.5 ? DropSide::Before : DropSide::After;
    if (dropOnItems()) side = x < w * 0.25 ? DropSide::Before : x >= w * 0.75 ? DropSide::After : DropSide::On;
    switch (side) {
    case DropSide::Before:
        place.position.index = i;
        place.box = lineAt(i, false);
        break;
    case DropSide::After:
        place.position.index = i + 1;
        place.box = lineAt(i, true);
        break;
    case DropSide::On:
        place.position.kind = DropPosition::Kind::OnItem;
        place.position.index = i;
        place.position.item = keyAt(i);
        place.box = placed(cb, itemBox(i, cb));
        break;
    }
    return place;
}

// ---- Auto-scroll ----

void GridView::armAutoScroll() {
    if (static_cast<std::uint64_t>(timer_) != 0) return;  // already running
    Context* ctx = context();
    if (!ctx) return;
    timerCtx_ = ctx;
    lastStep_ = ctx->time();
    timer_ = ctx->addTimer(kAutoScrollFrame, [this] { autoScrollStep(); });
}

void GridView::stopAutoScroll() {
    if (timerCtx_ && static_cast<std::uint64_t>(timer_) != 0) timerCtx_->cancelTimer(timer_);
    timer_ = TimerId{};
}

void GridView::autoScrollStep() {
    timer_ = TimerId{};  // fired
    Context* const ctx = timerCtx_;
    const Rect vis = visibleBounds();
    if (!marquee_ || !ctx || !window() || !enabled() || removalPendingFor(*this) || !(vis.w > 0) || !(vis.h > 0)) {
        endMarquee();
        return;
    }
    const double now = ctx->time();
    const double dt = std::clamp(now - lastStep_, 0.0, kAutoScrollMaxStep);
    lastStep_ = now;
    // At the content's end (or once the pointer left the edges) the steps stop; the next Move
    // near an edge starts them again.
    if (!nearAutoScrollEdge(marquee_->pos) || !autoScroll(marquee_->pos, static_cast<float>(dt))) return;
    invalidatePaint();
    Window* const win = window();
    applyMarquee();  // user code
    if (window() != win || removalPendingFor(*this) || !marquee_ || static_cast<std::uint64_t>(timer_) != 0) return;
    timer_ = ctx->addTimer(kAutoScrollFrame, [this] { autoScrollStep(); });
}

}  // namespace wb
