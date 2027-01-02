// Calendar: a month grid that picks one date.
#include "widgetbox/calendar.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "access_format.hpp"
#include "date_names.hpp"
#include "mirror.hpp"
#include "named_button.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 5> kParts{"header", "weekday", "day", "today", "outside"};
constexpr int kColumns = 7, kRows = 6;
constexpr float kCellInset = 1;  // between a day's box and its cell, so selected boxes do not touch
constexpr float kChevron = 4;    // half the height of a header button's chevron
constexpr float kStroke = 1.5f;

float positiveOr0(float v) { return v > 0 ? v : 0.f; }  // NaN gives 0

// "Tuesday 22 December 2026", with dateNames(), as the strings order it.
void fullNameInto(std::string& out, const Strings& strings, Date d) {
    out.clear();
    const DateNames& n = dateNames();
    const int wd = d.weekday();
    if (wd < 0 || d.month < 1 || d.month > 12) return;
    const detail::WholeNumber day(d.day), year(d.year);
    detail::StringsInto::format(out, strings, StringId::CalendarDay,
                                {{"weekday", n.weekdays[static_cast<std::size_t>(wd)]},
                                 {"day", day.text()},
                                 {"month", detail::monthName(n, d.month, true)},
                                 {"year", year.text()}});
}

// "December 2026": a month (1 to 12) that stands alone.
void titleInto(std::string& out, const Strings& strings, int year, int month) {
    const detail::WholeNumber number(year);
    detail::StringsInto::format(out, strings, StringId::CalendarTitle,
                                {{"month", detail::monthName(dateNames(), month, false)}, {"year", number.text()}});
}

// The previous or next month button: a chevron pointing out of the header, flat (typeName "CalendarButton"),
// that leaves focus where it is when clicked.
class CalendarButton final : public detail::NamedButton {
public:
    explicit CalendarButton(bool next)
        : NamedButton(next ? StringId::CalendarNextMonth : StringId::CalendarPreviousMonth), next_(next) {}
    std::string_view typeName() const override { return "CalendarButton"; }
    Size measure(Size) override { return {Calendar::kNavSize, Calendar::kNavSize}; }

protected:
    bool focusOnPress() const override { return false; }
    void paintContent(Painter& p) override {
        const Vec2 c = bounds().center();
        const float dx = next_ != detail::rtl(*this) ? kChevron * 0.5f : -kChevron * 0.5f;
        const Vec2 pts[] = {{c.x - dx, c.y - kChevron}, {c.x + dx, c.y}, {c.x - dx, c.y + kChevron}};
        p.strokePolyline(pts, kStroke, style().foreground);
    }

private:
    bool next_;
};

}  // namespace

Calendar::Calendar() : Calendar(Date::today()) {}

Calendar::Calendar(Date d) {
    if (!d.valid()) d = Date::today();
    date_ = d;
    visYear_ = d.year;
    visMonth_ = d.month;
    prev_ = &add<CalendarButton>(false);
    next_ = &add<CalendarButton>(true);
    // The buttons are children: they die with the Calendar, so `this` outlives them.
    prev_->onClick([this] { turnMonth(-1); });
    next_->onClick([this] { turnMonth(1); });
    syncButtons();
}

std::span<const std::string_view> Calendar::styleParts() const { return kParts; }

// --- The selection and the visible month (no signals) -------------------------------------------

bool Calendar::selectable(Date d) const {
    return d.valid() && (!min_ || d >= *min_) && (!max_ || d <= *max_);
}

Date Calendar::clampToRange(Date d) const {
    if (min_ && d < *min_) return *min_;
    if (max_ && d > *max_) return *max_;
    return d;
}

bool Calendar::select(Date d) {
    const bool changed = d != date_;
    date_ = d;
    visYear_ = d.year;
    visMonth_ = d.month;
    syncButtons();
    invalidatePaint();
    return changed;
}

Calendar& Calendar::setDate(Date d) {
    if (!d.valid()) return *this;
    select(clampToRange(d));
    return *this;
}

Calendar& Calendar::setRange(std::optional<Date> min, std::optional<Date> max) {
    if (min && !min->valid()) min.reset();
    if (max && !max->valid()) max.reset();
    if (min && max && *min > *max) std::swap(min, max);
    min_ = min;
    max_ = max;
    const Date clamped = clampToRange(date_);
    if (clamped != date_) select(clamped);
    syncButtons();
    invalidatePaint();
    return *this;
}

Calendar& Calendar::setFirstWeekday(int weekday) {
    if (weekday < 0 || weekday > 6) return *this;
    const bool changed = weekday != firstWeekday();
    firstWeekday_ = weekday;  // also when equal: the region no longer decides
    if (changed) invalidatePaint();
    return *this;
}

int Calendar::firstWeekday() const { return firstWeekday_.value_or(detail::regionOf(*this).firstWeekday); }

Calendar& Calendar::setVisibleMonth(int year, int month) {
    if (year < 1 || year > 9999 || month < 1 || month > 12) return *this;
    if (year == visYear_ && month == visMonth_) return *this;
    visYear_ = year;
    visMonth_ = month;
    syncButtons();
    invalidatePaint();
    return *this;
}

void Calendar::turnMonth(int months) {
    const Date to = Date{visYear_, visMonth_, 1}.addMonths(months);  // clamped to years 1 to 9999
    setVisibleMonth(to.year, to.month);
}

void Calendar::syncButtons() {
    const Date first{visYear_, visMonth_, 1};
    const Date last{visYear_, visMonth_, Date::daysInMonth(visYear_, visMonth_)};
    // Enabled while the month it would show exists and has a day inside the range.
    const bool prev = !(visYear_ == 1 && visMonth_ == 1) && (!min_ || first.addDays(-1) >= *min_);
    const bool next = !(visYear_ == 9999 && visMonth_ == 12) && (!max_ || last.addDays(1) <= *max_);
    if (prev_->enabled() != prev) prev_->setEnabled(prev);
    if (next_->enabled() != next) next_->setEnabled(next);
}

// --- Geometry ------------------------------------------------------------------------------------

int Calendar::leadDays() const {
    const int wd = Date{visYear_, visMonth_, 1}.weekday();
    return (wd - firstWeekday() + kColumns) % kColumns;
}

std::optional<Date> Calendar::cellDate(int index) const {
    if (index < 0 || index >= kCells) return std::nullopt;
    const Date first{visYear_, visMonth_, 1};
    const int offset = index - leadDays();
    const Date d = first.addDays(offset);
    // addDays clamps at 0001-01-01 and 9999-12-31: a cell past either end has no date.
    if (first.daysUntil(d) != offset) return std::nullopt;
    return d;
}

Calendar::Metrics Calendar::metrics() const {
    const Style& hs = partStyle(0);
    const Style& ws = partStyle(1);
    const Style& ds = cellStyle(0, {});
    const auto padH = [](const Style& s) { return positiveOr0(s.padding.top) + positiveOr0(s.padding.bottom); };
    const auto padW = [](const Style& s) { return positiveOr0(s.padding.left) + positiveOr0(s.padding.right); };
    Metrics m;
    m.header = std::max(kNavSize, positiveOr0(detail::measureText(*this, hs, "Ag", {}).h) + padH(hs));
    m.weekday = positiveOr0(detail::measureText(*this, ws, "Ag", {}).h) + padH(ws);
    const Size digits = detail::measureText(*this, ds, "00", {});
    m.cell = std::max({kCellSize, positiveOr0(digits.w) + padW(ds) + 2 * kCellInset,
                       positiveOr0(digits.h) + padH(ds) + 2 * kCellInset});
    return m;
}

Size Calendar::measure(Size) {
    const Metrics m = metrics();
    const Insets pad = style().padding;
    return {static_cast<float>(kColumns) * m.cell + positiveOr0(pad.left) + positiveOr0(pad.right),
            m.header + m.weekday + static_cast<float>(kRows) * m.cell + positiveOr0(pad.top) +
                positiveOr0(pad.bottom)};
}

void Calendar::arrange(Rect r) {
    Widget::arrange(r);
    const Metrics m = metrics();
    headerH_ = m.header;
    weekdayH_ = m.weekday;
    if (fromRight_ != detail::rtl(*this)) {
        fromRight_ = !fromRight_;
        setHoverCell(-1);  // another day is under the pointer now: its next move tells
    }
    const Rect h = headerRect();
    const float y = h.y + (h.h - kNavSize) * 0.5f;
    prev_->arrange(detail::mirrorIf(fromRight_, h, {h.x, y, kNavSize, kNavSize}));
    next_->arrange(detail::mirrorIf(fromRight_, h, {h.x + std::max(0.f, h.w - kNavSize), y, kNavSize, kNavSize}));
}

Rect Calendar::headerRect() const {
    const Rect c = bounds().inset(style().padding);
    return detail::mirrorIf(fromRight_, bounds(), {c.x, c.y, positiveOr0(c.w), headerH_});
}

Rect Calendar::cellRect(int index) const {
    if (index < 0 || index >= kCells) return {};
    const Rect c = bounds().inset(style().padding);
    const float top = c.y + headerH_ + weekdayH_;
    const float w = positiveOr0(c.w) / static_cast<float>(kColumns);
    const float h = positiveOr0(c.y + c.h - top) / static_cast<float>(kRows);
    return detail::mirrorIf(fromRight_, bounds(), {c.x + static_cast<float>(index % kColumns) * w,
                                                   top + static_cast<float>(index / kColumns) * h, w, h});
}

std::optional<int> Calendar::cellAt(Vec2 point) const {
    for (int i = 0; i < kCells; ++i)
        if (cellRect(i).contains(point)) return i;
    return std::nullopt;
}

std::optional<int> Calendar::hoveredCell() const {
    if (hoverCell_ < 0 || !state().has(WidgetState::Hovered)) return std::nullopt;
    return hoverCell_;
}

// --- Input ---------------------------------------------------------------------------------------

void Calendar::setHoverCell(int cell) {
    if (cell == hoverCell_) return;
    hoverCell_ = cell;
    invalidatePaint();
}

void Calendar::hoverWithinChanged(bool inside) {
    if (!inside) setHoverCell(-1);
}

void Calendar::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (type != pressType_ || pointerId != pressId_) return;  // another finger's
    click_.reset();
    if (!pressed_) return;
    pressed_.reset();
    invalidatePaint();
}

void Calendar::userMove(Date target) {
    if (!target.valid()) return;
    // The selection is inside the range, so clamping stops a move at the end it was heading for.
    target = clampToRange(target);
    if (!select(target)) return;
    // A key move to another date (FocusMove); a removal waits for dateChanged.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::FocusMove, this);
    }
    dateChanged.emit(target);  // last: user code
}

void Calendar::clickCell(int index) {
    const std::optional<Date> d = cellDate(index);
    if (!d || !selectable(*d) || !enabled()) return;
    if (*d == date_) {
        dateActivated.emit(date_);  // last: user code
        return;
    }
    select(*d);
    dateChanged.emit(*d);  // last: user code
}

bool Calendar::handleEvent(const Event& e) {
    if (const auto* pe = std::get_if<PointerEvent>(&e)) {
        switch (pe->action) {
        case PointerAction::Move:
            if (pe->type != PointerType::Touch) setHoverCell(cellAt(pe->pos).value_or(-1));
            return false;
        case PointerAction::Leave: setHoverCell(-1); return false;
        case PointerAction::Down:
            click_.reset();
            if (pe->button != 0) return false;
            if (pe->type != PointerType::Touch) setHoverCell(cellAt(pe->pos).value_or(-1));
            pressed_ = cellDate(cellAt(pe->pos).value_or(-1));
            pressType_ = pe->type;
            pressId_ = pe->pointerId;
            invalidatePaint();
            return true;
        case PointerAction::Up: {
            if (pe->button != 0) return false;
            const int cell = cellAt(pe->pos).value_or(-1);
            // A press released on the day it began on clicks that day. A release elsewhere on the
            // Calendar is a click on no day (activate() then does nothing). A release off it is
            // no click: the router does not activate, so nothing is left pending for a later
            // activation (gamepad A, which reaches activate() without an event here).
            if (pressed_ && cellDate(cell) == pressed_) click_ = cell;
            else if (visibleAt(pe->pos)) click_ = -1;
            else click_.reset();
            pressed_.reset();
            invalidatePaint();
            return true;
        }
        case PointerAction::Cancel:
            click_.reset();
            if (pressed_) {
                pressed_.reset();
                invalidatePaint();
            }
            return false;
        }
        return false;
    }
    click_.reset();  // any other event: a pending click belongs to the release just before
    const auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    if (k->mods.ctrl || k->mods.alt || k->mods.super) return false;
    const bool shift = k->mods.shift;
    const int intoWeek = (date_.weekday() - firstWeekday() + kColumns) % kColumns;
    Date target = date_;
    switch (detail::sided(k->key, detail::rtl(*this))) {  // they go the way they point
    case Key::Left: target = date_.addDays(-1); break;
    case Key::Right: target = date_.addDays(1); break;
    case Key::Up: target = date_.addDays(-kColumns); break;
    case Key::Down: target = date_.addDays(kColumns); break;
    case Key::PageUp: target = shift ? date_.addYears(-1) : date_.addMonths(-1); break;
    case Key::PageDown: target = shift ? date_.addYears(1) : date_.addMonths(1); break;
    case Key::Home: target = date_.addDays(-intoWeek); break;
    case Key::End: target = date_.addDays(kColumns - 1 - intoWeek); break;
    default: return false;
    }
    if (shift && k->key != Key::PageUp && k->key != Key::PageDown) return false;
    userMove(target);  // user code
    return true;
}

void Calendar::activate() {
    if (const std::optional<int> click = std::exchange(click_, std::nullopt)) {
        if (*click >= 0) clickCell(*click);  // user code
        return;
    }
    dateActivated.emit(date_);  // Enter, Space, gamepad A, the accessibility Activate
}

// --- Paint ---------------------------------------------------------------------------------------

std::size_t Calendar::cellPart(Date d, Date today) const {
    if (d == today) return 3;
    if (d.year != visYear_ || d.month != visMonth_) return 4;
    return 2;
}

const Style& Calendar::cellStyle(std::size_t part, WidgetStates state) const {
    // The cache holds the states the cells use; any other bit is dropped first.
    constexpr WidgetStates kCached =
        WidgetState::Hovered | WidgetState::Pressed | WidgetState::Disabled | WidgetState::Checked;
    static_assert(kCached.bits() < std::tuple_size_v<std::remove_cvref_t<decltype(cache_.styles[0])>>);
    state &= kCached;
    const Theme& th = theme();
    if (cache_.theme != &th || cache_.generation != th.generation() || cache_.skins != codeSkinVersion() ||
        cache_.tag != tag()) {
        cache_.theme = &th;
        cache_.generation = th.generation();
        cache_.skins = codeSkinVersion();
        cache_.tag = tag();
        for (auto& row : cache_.styles)
            for (auto& s : row) s.reset();
    }
    std::optional<Style>& slot = cache_.styles[part][state.bits()];
    if (!slot) slot = resolvePartIn(th, state, part + 2);  // the theme, then the code skins
    return *slot;
}

void Calendar::paintContent(Painter& p) {
    const DateNames& names = dateNames();
    TextOptions opts;
    opts.elide = true;

    // The header: the month and year between the buttons.
    const Style& hs = partStyle(0);
    const Rect hr = headerRect();
    {
        detail::PartEffects fx(p, *this, 1, hr, hs);
        detail::paintSkinOrFill(p, *this, 1, hr, hs, hs.radius);
    }
    Rect title = hr.inset(hs.padding);
    title.x += kNavSize;
    title.w = positiveOr0(title.w - 2 * kNavSize);
    title = detail::mirrorIf(fromRight_, hr, title);
    if (title.w > 0 && visMonth_ >= 1 && visMonth_ <= 12) {
        opts.maxWidth = title.w;
        std::string text;
        titleInto(text, detail::stringsOf(*this), visYear_, visMonth_);
        detail::paintText(p, *this, hs, text, title, hs.foreground, opts, Align::Center);
    }

    // The weekday names, from the first weekday.
    const Style& ws = partStyle(1);
    const int first = firstWeekday();
    for (int col = 0; col < kColumns; ++col) {
        const Rect column = cellRect(col);
        const Rect wr{column.x, hr.y + hr.h, column.w, weekdayH_};
        {
            detail::PartEffects fx(p, *this, 2, wr, ws);
            detail::paintSkinOrFill(p, *this, 2, wr, ws, ws.radius);
        }
        const Rect in = wr.inset(detail::sided(ws.padding, fromRight_));
        if (in.w <= 0) continue;
        opts.maxWidth = in.w;
        detail::paintText(p, *this, ws, names.weekdaysShort[static_cast<std::size_t>((first + col) % kColumns)],
                          in, ws.foreground, opts, Align::Center);
    }

    // The days.
    const Date today = Date::today();
    const WidgetStates base = state() & WidgetState::Disabled;
    const std::optional<int> hover = hoveredCell();
    const bool ring = hasAnyFocus() && window() && window()->focusVisible();
    const std::optional<int> ringCell = ring ? focusCell() : std::nullopt;
    opts.elide = false;
    opts.maxWidth = std::numeric_limits<float>::infinity();
    for (int i = 0; i < kCells; ++i) {
        const std::optional<Date> d = cellDate(i);
        if (!d) continue;
        const std::size_t part = cellPart(*d, today);
        WidgetStates st = base;
        if (!selectable(*d)) st |= WidgetState::Disabled;
        // A disabled day takes no hover or press look: nothing would happen.
        if (!st.has(WidgetState::Disabled)) {
            if (hover == i) st |= WidgetState::Hovered;
            if (pressed_ == d) st |= WidgetState::Pressed;
        }
        if (*d == date_) st |= WidgetState::Checked;
        const Style& s = cellStyle(part - 2, st);
        const Rect box = cellRect(i).inset(Insets::all(kCellInset));
        const auto slot = static_cast<detail::PartSlot>(part + 1);
        {
            detail::PartEffects fx(p, *this, slot, box, s);
            detail::paintSkinOrFill(p, *this, slot, box, s, s.radius);
            if (s.border.a > 0 && s.borderWidth > 0) p.strokeRoundedRect(box, s.radius, s.borderWidth, s.border);
        }
        detail::paintText(p, *this, s, std::to_string(d->day), box.inset(detail::sided(s.padding, fromRight_)),
                          s.foreground, opts, Align::Center);
        const FocusRing& fr = s.focusRing;
        if (ringCell == i && (fr.color.a > 0 || s.focusRingSkin) && fr.width > 0)
            detail::paintFocusRing(p, *this, slot, box, s.radius, s);
    }
    // No day on the page can take the ring (the range lies off it): the Calendar draws the day
    // part's ring around itself, so focus still shows.
    if (ring && !ringCell) {
        const Style& s = cellStyle(0, base);
        const FocusRing& fr = s.focusRing;
        if ((fr.color.a > 0 || s.focusRingSkin) && fr.width > 0)
            detail::paintFocusRing(p, *this, 3, bounds(), style().radius, s);
    }
}

std::optional<int> Calendar::focusCell() const {
    // The selection where the page shows it; else, as a view's current item, the first day of
    // the visible month that can be selected, else the first such day on the page.
    std::optional<int> firstInMonth, firstEnabled;
    for (int i = 0; i < kCells; ++i) {
        const std::optional<Date> d = cellDate(i);
        if (!d) continue;
        if (*d == date_) return i;
        if (!selectable(*d)) continue;
        if (!firstEnabled) firstEnabled = i;
        if (!firstInMonth && d->year == visYear_ && d->month == visMonth_) firstInMonth = i;
    }
    if (firstInMonth) return firstInMonth;
    if (firstEnabled) return firstEnabled;
    return std::nullopt;
}

// --- Accessibility -------------------------------------------------------------------------------

void Calendar::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Grid;
    const Strings& strings = detail::stringsOf(*this);
    if (out.name.empty()) out.name = strings.get(StringId::CalendarName);  // focusable: a screen reader needs a name
    fullNameInto(out.value, strings, date_);
    if (out.description.empty() && visMonth_ >= 1 && visMonth_ <= 12)
        titleInto(out.description, strings, visYear_, visMonth_);
    out.rowCount = kRows;
    out.columnCount = kColumns;
}

bool Calendar::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    click_.reset();  // Activate is Enter's
    return Widget::performAccessibilityAction(action, args);
}

void Calendar::describeAccessibilityPart(int index, AccessInfo& out) const {
    out.role = AccessRole::Cell;
    out.rowIndex = index / kColumns;
    out.columnIndex = index % kColumns;
    out.states.selectable = true;
    const std::optional<Date> d = cellDate(index);
    if (!d) {
        out.states.disabled = true;
        return;
    }
    fullNameInto(out.name, detail::stringsOf(*this), *d);
    out.states.selected = *d == date_;
    out.states.disabled = !enabled() || !selectable(*d);
    if (!out.states.disabled) out.actions.add(AccessAction::Activate);
}

Rect Calendar::accessibilityPartRect(int index) const { return cellRect(index); }

bool Calendar::performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& /*args*/) {
    if (action != AccessAction::Activate || !enabled()) return false;
    const std::optional<Date> d = cellDate(index);
    if (!d || !selectable(*d)) return false;
    click_.reset();
    clickCell(index);  // user code
    return true;
}

// The page decides which date a cell is: another month or first weekday, another value.
std::uint64_t Calendar::accessibilityPartsChange() const {
    return static_cast<std::uint64_t>((visYear_ * 12 + visMonth_) * kColumns + firstWeekday());
}

namespace {

// A valid date as one number, never 0.
std::uint64_t dateKey(Date d) { return static_cast<std::uint64_t>((d.year * 12 + d.month) * 32 + d.day); }

}  // namespace

std::shared_ptr<detail::AccessPartTarget> Calendar::accessibilityPartTarget(int index) {
    auto target = std::make_shared<detail::AccessPartTarget>();
    if (const std::optional<Date> d = cellDate(index)) target->key = dateKey(*d);
    return target;
}

int Calendar::accessibilityPartOfTarget(const detail::AccessPartTarget& target) const {
    for (int i = 0; i < kCells; ++i)
        if (const std::optional<Date> d = cellDate(i); d && dateKey(*d) == target.key) return i;
    return -1;
}

}  // namespace wb
