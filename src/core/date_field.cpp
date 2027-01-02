// DateField (a text field with a Calendar popup) and TimeField (a segmented time editor).
#include "widgetbox/date_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "access_tree_builder.hpp"
#include "mirror.hpp"
#include "named_button.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "strings_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr float kStroke = 1.5f;

float positiveOr0(float v) { return v > 0 ? v : 0.f; }  // NaN gives 0

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
char upperAscii(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

std::string twoDigits(int v) {
    std::string s = std::to_string(v);
    return s.size() < 2 ? "0" + s : s;
}

// The calendar button: a flat button with a calendar glyph (typeName "DateFieldButton"), out of
// the Tab order, that leaves focus where it is when clicked.
class DateButton final : public detail::NamedButton {
public:
    DateButton() : NamedButton(StringId::DateChoose) {}
    std::string_view typeName() const override { return "DateFieldButton"; }
    bool focusable() const override { return false; }
    Size measure(Size) override { return {DateField::kButtonWidth, DateField::kButtonWidth}; }

protected:
    bool focusOnPress() const override { return false; }
    // Out of the Tab order, but a screen reader can still press it.
    void describeAccessibility(AccessInfo& out) const override {
        Button::describeAccessibility(out);
        if (enabled()) out.actions.add(AccessAction::Activate);
    }
    void paintContent(Painter& p) override {
        // A 12 x 11 page with a bar under its top edge and two rings above it.
        const Vec2 c = bounds().center();
        const Color fg = style().foreground;
        const Rect page{c.x - 6, c.y - 4.5f, 12, 11};
        p.strokeRoundedRect(page, 1.5f, kStroke, fg);
        const Vec2 bar[] = {{page.x, page.y + 3.5f}, {page.x + page.w, page.y + 3.5f}};
        p.strokePolyline(bar, kStroke, fg);
        for (const float x : {page.x + 3.5f, page.x + page.w - 3.5f}) {
            const Vec2 ring[] = {{x, page.y - 2}, {x, page.y + 1.5f}};
            p.strokePolyline(ring, kStroke, fg);
        }
    }
};

}  // namespace

namespace detail {

// A DateField's text field: a TextField (typeName "TextField") that opens the popup on Down, F4
// and Alt+Down (ComboBox's keys), commits on blur (from afterLayout), is named after its DateField
// and exposes the popup as expandable, with Expand and Collapse.
class DateText final : public TextField {
public:
    explicit DateText(std::string text) : TextField(std::move(text)) {
        setTextDirection(TextDirection::LeftToRight);
        changed.connect([this](const std::string&) {
            if (!hasFocus()) blurOwed_ = true;  // no blur will follow
            // The owner waits for the end of an entry, and this may have been it.
            const DateField* f = owner();
            if (blurOwed_ || (f && f->followOwed_)) requestAfterLayout();
        });
    }

    bool beingComposed() const { return composing(); }
    void setDateFilter(std::function<bool(char32_t)> f) { setBaseInputFilter(std::move(f)); }

    bool handleEvent(const Event& e) override {
        // A host may send the event itself, and the handlers may remove the DateField.
        std::optional<Context::DispatchGuard> guard;
        if (Context* c = context()) guard.emplace(*c);
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && !k->repeat && hasFocus() && !composing()) {
            const bool plain = !k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
            const bool alt = k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
            const bool opens = (k->key == Key::F4 && plain) || (k->key == Key::Down && (alt || plain));
            if (opens && !readOnly()) {  // read-only: the popup never opens, the key bubbles
                if (dismissTouchSelection(*k)) return true;
                if (DateField* f = owner()) {
                    f->open();  // user code (a commit)
                    return f->isOpen() || removalPendingFor(*this);
                }
            }
        }
        const bool used = TextField::handleEvent(e);
        // The owner waits for the end of a composition or an entry, and this may have been it.
        if (const DateField* f = owner(); f && f->followOwed_) requestAfterLayout();
        return used;
    }

protected:
    void focusChanged(bool gained) override {
        TextField::focusChanged(gained);
        blurOwed_ = !gained;  // no user code here: the commit runs in afterLayout()
        if (!gained) requestAfterLayout();
    }
    void afterLayout() override {
        TextField::afterLayout();
        if (removalPendingFor(*this)) return;  // by a handler of `committed`
        if (DateField* f = owner(); f && f->followOwed_) f->followRegion();
        if (!blurOwed_ || (!hasFocus() && internalFocusHeld())) return;
        blurOwed_ = false;
        if (hasFocus()) return;
        std::optional<Context::DispatchGuard> guard;
        if (Context* c = context()) guard.emplace(*c);
        if (DateField* f = owner()) f->commitText();  // user code
    }
    void describeAccessibility(AccessInfo& out) const override {
        TextField::describeAccessibility(out);
        const DateField* f = owner();
        // The popup, as ComboBox's list: expandable, with Expand while closed (not read-only)
        // and Collapse while open.
        const bool shown = f && f->isOpen();
        out.states.expandable = true;
        out.states.expanded = shown;
        if (enabled() && (shown || !readOnly())) out.actions.add(shown ? AccessAction::Collapse : AccessAction::Expand);
        if (!label().empty()) return;
        // The DateField's name, over the placeholder. No out.labeledBy: a label linked to the
        // DateField is its label, not this field's.
        // Not again inside it: a subclass may describe this field, or the popup named after it, to
        // describe itself.
        if (f && !naming_) {
            struct Naming {
                bool& flag;
                ~Naming() { flag = false; }
            } guard{naming_};
            naming_ = true;
            AccessTreeBuilder::nameInto(*f, out.name);
        }
        if (out.name.empty()) out.name = placeholder();
        if (out.name.empty()) out.name = stringsOf(*this).get(StringId::DateName);  // focusable: it needs one
    }
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        DateField* f = owner();
        switch (action) {
        case AccessAction::Expand:
            if (!f) return false;
            f->open();  // user code (a commit)
            return f->isOpen();
        case AccessAction::Collapse:
            if (!f || !f->isOpen()) return false;
            f->close();
            return true;
        case AccessAction::SetText: {
            // Commits as Enter does, after the handlers of `committed`, which may tidy the text.
            const std::weak_ptr<int> token = life_;
            const std::string before = text();
            if (!TextField::performAccessibilityAction(action, args)) return false;
            if (token.expired() || removalPendingFor(*this)) return true;
            // Refused: the user's entry goes on, in the format it was typed in.
            if (text() == before && before != singleLineText(args.text)) return true;
            blurOwed_ = false;
            if (DateField* now = owner()) now->commitText();  // last: user code
            return true;
        }
        default: return TextField::performAccessibilityAction(action, args);
        }
    }

private:
    DateField* owner() const { return dynamic_cast<DateField*>(parent()); }
    std::string internalTextForm() const override {
        const DateField* f = owner();
        return f ? f->format_ : std::string();
    }
    std::string internalTextFormNow() const override {
        const DateField* f = owner();
        if (!f) return {};
        return f->formatSet_ ? f->format_ : regionOf(*f).dateFormat;
    }
    void internalSetTextForm(const std::string& form) override {
        DateField* f = owner();
        if (!f || f->formatSet_ || form == f->format_) return;
        f->readIn(form);
        // Afterwards: the error's dates, or the date shown again when this is no entry.
        f->followOwed_ = true;
        requestAfterLayout();
    }
    bool blurOwed_ = false;  ///< the DateField is still to read the text: after a blur, or an edit without the focus
    std::shared_ptr<int> life_ = std::make_shared<int>(0);  ///< expires with this field
    mutable bool naming_ = false;  ///< the DateField's name is being asked for
};

// The popup's Calendar. It tells a click (a pointer release on a day, or the accessibility
// Activate on a cell) from a key, since a click on another day commits but an arrow does not.
// It holds no pointer to its DateField: it finds it through the popup's anchor, so either may
// be destroyed first.
class DateCalendar final : public Calendar {
public:
    bool inClick() const { return inClick_; }
    DateField* field() const {
        for (const Widget* w = parent(); w; w = w->parent())
            if (auto* p = dynamic_cast<const Popup*>(w)) {
                Widget* anchor = p->anchor();
                return anchor ? dynamic_cast<DateField*>(anchor->parent()) : nullptr;
            }
        return nullptr;
    }

    bool handleEvent(const Event& e) override {
        const auto* pe = std::get_if<PointerEvent>(&e);
        pointerUp_ = pe && pe->action == PointerAction::Up && pe->button == 0;
        // F4, Alt+Up and Alt+Down close the popup without committing, as ComboBox's list.
        if (const auto* k = std::get_if<KeyEvent>(&e); k && k->down && !k->repeat) {
            const bool plain = !k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
            const bool alt = k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
            if ((k->key == Key::F4 && plain) || ((k->key == Key::Up || k->key == Key::Down) && alt)) {
                if (DateField* f = field()) {
                    f->close();  // focus goes back to the text field
                    return true;
                }
            }
        }
        return Calendar::handleEvent(e);
    }

protected:
    void activate() override {
        inClick_ = std::exchange(pointerUp_, false);
        Calendar::activate();  // user code: a pick closes the popup, which outlives the call
        inClick_ = false;
    }
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override {
        inClick_ = true;
        const bool done = Calendar::performAccessibilityPartAction(index, action, args);
        inClick_ = false;
        return done;
    }

private:
    // Whether the last event was a primary release. It stays: activate() runs both after a
    // release (a click, which commits any day) and for Enter, Space, gamepad A and the
    // accessibility Activate with no event of ours just before, and Calendar keeps its own
    // pending click private, so this is the only way to tell them apart.
    bool pointerUp_ = false;
    bool inClick_ = false;    ///< a click is being handled
};

}  // namespace detail

// --- DateField -----------------------------------------------------------------------------------

DateField::DateField(std::optional<Date> date) {
    if (date && !date->valid()) date.reset();
    date_ = date;
    text_ = &add<detail::DateText>(date ? date->format(format_) : std::string());
    button_ = &add<DateButton>();
    // Both are children: they die with the DateField, so `this` outlives their signals.
    button_->onClick([this] { open(); });
    text_->submitted.connect([this](const std::string&) { commitText(); });
    shown_ = text_->text();
    rebuildFilter();
}

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
DateField::~DateField() { dropPopup(); }

void DateField::dropPopup() {
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove(Transition::Immediate);
}

TextField& DateField::textField() const { return *text_; }

Calendar* DateField::calendar() const {
    if (!popup_ || popup_->children().empty()) return nullptr;
    return dynamic_cast<Calendar*>(popup_->children().front().get());
}

bool DateField::isOpen() const { return popup_ && popup_->isOpen(); }

Date DateField::clampToRange(Date d) const {
    if (min_ && d < *min_) return *min_;
    if (max_ && d > *max_) return *max_;
    return d;
}

std::string DateField::reasonText(Problem problem) const {
    const Strings& strings = detail::stringsOf(*this);
    const auto say = [&](StringId id, Date d) { return strings.format(id, {{"date", d.format(format_)}}); };
    switch (problem) {
    case Problem::Nothing: return {};
    // An example in the format, with a day past 12 so day and month cannot be confused.
    case Problem::NotADate: return say(StringId::DateErrorNotADate, Date{Date::today().year, 12, 31});
    case Problem::TooEarly: return say(StringId::DateErrorTooEarly, min_.value_or(Date{}));
    case Problem::TooLate: return say(StringId::DateErrorTooLate, max_.value_or(Date{}));
    }
    return {};
}

namespace {
// Whether w's reason is still the one a DateField wrote: another writer's (a PropertyGrid refusal
// on the text field, the app's) stays, also when it says the same.
bool ownsReason(const Widget& w, const std::string& mine) {
    using Own = detail::OwnText;
    return !mine.empty() && !Own::isAppSet(w, Own::Reason) && w.invalidReason() == mine;
}
void putReason(Widget& w, std::string& mine, const std::string& reason) {
    detail::OwnText::reclaim(w, detail::OwnText::Reason);
    detail::OwnText::reason(w, reason);
    mine = reason;
}
// A new reason, unless the widget has another writer's.
void giveReason(Widget& w, std::string& mine, const std::string& reason) {
    if (w.invalidReason().empty() || ownsReason(w, mine)) putReason(w, mine, reason);
}
// The same problem in other words.
void rewriteReason(Widget& w, std::string& mine, const std::string& reason) {
    if (ownsReason(w, mine)) putReason(w, mine, reason);
}
void dropReason(Widget& w, std::string& mine) {
    if (ownsReason(w, mine)) putReason(w, mine, {});
    mine.clear();
}
}  // namespace

void DateField::setInvalid(Problem problem) {
    problem_ = problem;
    if (problem == Problem::Nothing) {
        dropReason(*text_, textReason_);
        dropReason(*this, selfReason_);
        return;
    }
    const std::string reason = reasonText(problem);
    // The text field shows the newest word on its text; the DateField keeps the app's reason.
    putReason(*text_, textReason_, reason);
    giveReason(*this, selfReason_, reason);
}

void DateField::syncFormat() {
    const std::string& want = detail::regionOf(*this).dateFormat;
    if (formatSet_ || format_ == want) return;
    format_ = want;
    rebuildFilter();
}

void DateField::readIn(const std::string& format) {
    format_ = format;
    // What show() would have put there: text typed in this format is compared with it.
    shown_ = date_ ? detail::singleLineText(date_->format(format_)) : std::string();
    rebuildFilter();
}

void DateField::followRegion() {
    detail::noteTable(textsFrom_, *this);
    followOwed_ = text_->beingComposed();
    if (followOwed_) return;
    // An entry is read in the format it was typed in: 05/03 must not turn from March to May. One that
    // replaces it whole has the region's (DateText::internalSetTextForm).
    const bool entry = text_->text() != shown_;
    const std::string& now = detail::regionOf(*this).dateFormat;
    if (!entry) syncFormat();
    else if (text_->text().empty() && !formatSet_ && format_ != now) readIn(now);
    followOwed_ = !formatSet_ && format_ != now;
    rebuildFilter();  // the names may be new
    if (!entry) {
        std::string want = date_ ? date_->format(format_) : std::string();
        if (want != shown_) {
            const bool all = !shown_.empty() && text_->selectedText() == shown_;
            text_->setText(std::move(want));
            shown_ = text_->text();
            if (all) text_->selectAll();
        }
        setInvalid(Problem::Nothing);  // of an entry that was typed back since
    }
    if (problem_ == Problem::Nothing) return;
    const std::string reason = reasonText(problem_);
    rewriteReason(*text_, textReason_, reason);
    rewriteReason(*this, selfReason_, reason);
}

void DateField::show(std::optional<Date> d) {
    date_ = d;
    syncFormat();
    std::string want = d ? d->format(format_) : std::string();
    if (text_->text() != want) text_->setText(std::move(want));
    shown_ = text_->text();
    setInvalid(Problem::Nothing);
}

DateField& DateField::setDate(std::optional<Date> d) {
    if (d && !d->valid()) return *this;
    if (d) d = clampToRange(*d);
    show(d);
    return *this;
}

DateField& DateField::setFormat(std::string pattern) {
    formatSet_ = true;
    format_ = std::move(pattern);
    rebuildFilter();
    show(date_);
    return *this;
}

DateField& DateField::setRange(std::optional<Date> min, std::optional<Date> max) {
    if (min && !min->valid()) min.reset();
    if (max && !max->valid()) max.reset();
    if (min && max && *min > *max) std::swap(min, max);
    min_ = min;
    max_ = max;
    show(date_ ? std::optional<Date>(clampToRange(*date_)) : std::nullopt);
    if (Calendar* cal = calendar()) cal->setRange(min_, max_);
    return *this;
}

void DateField::rebuildFilter() {
    // The digits, the pattern's literal characters and, with a month name token, the names'
    // characters in either ASCII case. Any non-ASCII character passes when the literals or the
    // names have one (the gate filters code points, the pattern is UTF-8).
    std::array<bool, 128> ok{};
    for (char c = '0'; c <= '9'; ++c) ok[static_cast<std::size_t>(c)] = true;
    bool names = false, other = false;
    const std::string_view p = format_;
    std::size_t i = 0;
    while (i < p.size()) {
        const std::string_view rest = p.substr(i);
        std::size_t token = 0;
        for (const std::string_view t : {"YYYY", "MMMM", "MMM", "MM", "M", "DD", "D"})
            if (rest.starts_with(t)) {
                token = t.size();
                if (t.starts_with("MMM")) names = true;
                break;
            }
        if (token > 0) {
            i += token;
            continue;
        }
        const auto u = static_cast<unsigned char>(p[i++]);
        if (u < 128) ok[u] = true;
        else other = true;
    }
    if (names) {
        const DateNames& n = dateNames();
        for (const auto* list : {&n.months, &n.monthsInDate, &n.monthsShort})
            for (const std::string& name : *list)
                for (const char c : name) {
                    const auto u = static_cast<unsigned char>(c);
                    if (u >= 128) {
                        other = true;
                        continue;
                    }
                    ok[static_cast<unsigned char>(lowerAscii(c))] = true;
                    ok[static_cast<unsigned char>(upperAscii(c))] = true;
                }
    }
    text_->setDateFilter([ok, other](char32_t c) { return c < 128 ? ok[c] : other; });
}

void DateField::commitText() {
    const std::string& t = text_->text();
    // No entry: this is how date_ was written. Read again it may be another date, or none, since the
    // month names are the process's and another Context may have set others.
    if (t == shown_) {
        setInvalid(Problem::Nothing);  // an entry that was wrong, typed back
        return;
    }
    std::optional<Date> next;
    if (!t.empty()) {
        const std::optional<Date> d = Date::parse(t, format_);
        if (!d) {
            setInvalid(Problem::NotADate);
            return;
        }
        if (min_ && *d < *min_) {
            setInvalid(Problem::TooEarly);
            return;
        }
        if (max_ && *d > *max_) {
            setInvalid(Problem::TooLate);
            return;
        }
        next = d;
    }
    const bool changed = next != date_;
    show(next);
    if (!changed) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::optional<Date> now = date_;
    dateChanged.emit(now);  // last: user code
}

void DateField::pick(Date d) {
    if (!d.valid()) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    close();  // focus goes back to the text field
    const std::optional<Date> next = clampToRange(d);
    const bool changed = next != date_;
    show(next);
    if (changed) dateChanged.emit(next);  // last: user code
}

void DateField::open() {
    Window* win = window();
    if (!win || !enabled() || text_->readOnly() || isOpen()) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    commitText();  // user code: a handler may remove this DateField or move it
    if (removalPendingFor(*this) || window() != win) return;
    // A popup whose Calendar was removed from outside, or left in another window, is rebuilt.
    if (popup_ && (popup_->window() != win || !calendar())) dropPopup();
    if (!popup_) {
        auto& p = win->overlay().add<Popup>();
        auto& cal = p.add<detail::DateCalendar>();
        // The slots live in the Calendar's signals, so `cal` outlives them; the DateField is found
        // at each call (it may be gone).
        cal.dateChanged.connect([&cal](Date d) {
            if (!cal.inClick()) return;  // an arrow or Page key only moves the selection
            if (DateField* f = cal.field()) f->pick(d);
        });
        cal.dateActivated.connect([&cal](Date d) {
            if (DateField* f = cal.field()) f->pick(d);
        });
        popup_ = &p;
        popupGone_ = p.destroyed.connect([this] { popup_ = nullptr; });
    }
    Calendar* cal = calendar();
    cal->setRange(min_, max_);
    cal->setDate(date_.value_or(Date::today()));  // clamped into the range
    popup_->open(*text_, Placement::Below);
    if (popup_->isOpen()) cal->focus();
}

void DateField::close() {
    if (isOpen()) popup_->close();
}

Size DateField::measure(Size available) {
    const Size t = text_->measure(available);
    return {t.w + kGap + kButtonWidth, std::max(t.h, kButtonWidth)};
}

void DateField::arrange(Rect r) {
    Widget::arrange(r);
    const float fieldW = positiveOr0(r.w - kGap - kButtonWidth);
    const bool mirror = detail::rtl(*this);
    text_->arrange(detail::mirrorIf(mirror, r, {r.x, r.y, fieldW, r.h}));
    button_->arrange(detail::mirrorIf(mirror, r, {r.x + fieldW + kGap, r.y, kButtonWidth, r.h}));
    if (detail::textOutdated(textsFrom_, *this)) requestAfterLayout();  // made before it was in a window
}

void DateField::stringsChanged() {
    Widget::stringsChanged();
    followRegion();
}

void DateField::afterLayout() {
    Widget::afterLayout();
    if (detail::textOutdated(textsFrom_, *this)) followRegion();
}

void DateField::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Group;
}

void DateField::windowChanged(Window* old) {
    Widget::windowChanged(old);
    if (popup_ && popup_->window() != window()) dropPopup();
}

// --- TimeField -----------------------------------------------------------------------------------

namespace {
constexpr std::array<std::string_view, 2> kTimeParts{"segment", "placeholder"};
constexpr std::size_t kTimePlaceholder = 1;
constexpr std::string_view kEmptyNumber = "--";

constexpr int kMinuteSpan = 60, kHourSpan = 60 * kMinuteSpan, kHalfSpan = 12 * kHourSpan, kDaySpan = 2 * kHalfSpan;

int secondOfDay(TimeOfDay t) { return t.hour * kHourSpan + t.minute * kMinuteSpan + t.second; }
// Whether a and b are in the same hour, minute, ... of the day.
bool sameSpan(TimeOfDay a, TimeOfDay b, int span) { return secondOfDay(a) / span == secondOfDay(b) / span; }
}  // namespace

TimeField::TimeField(std::optional<TimeOfDay> time) {
    if (time && !time->valid()) time.reset();
    time_ = shown_ = time;
}

std::span<const std::string_view> TimeField::styleParts() const { return kTimeParts; }

bool TimeField::inRange(TimeOfDay t) const {
    const TimeOfDay from = rangeStart(), to = rangeEnd();
    return from <= to ? t >= from && t <= to : t >= from || t <= to;
}

std::optional<TimeOfDay> TimeField::nearest(TimeOfDay t, int span) const {
    if (inRange(t)) return t;
    // The nearest time of the range is one of its ends, or it has none here.
    std::optional<TimeOfDay> best;
    int away = 0;
    for (const TimeOfDay end : {rangeStart(), rangeEnd()}) {
        if (!sameSpan(t, end, span)) continue;
        const int d = std::abs(secondOfDay(end) - secondOfDay(t));
        if (best && d >= away) continue;
        best = end;
        away = d;
    }
    return best;
}

void TimeField::display(const std::optional<TimeOfDay>& t) {
    if (shown_ == t) return;
    shown_ = t;
    invalidatePaint();
    notifyAccessibilityChanged();
}

void TimeField::show(std::optional<TimeOfDay> t) {
    if (!t) {
        pending_ = -1;
        if (shown_) current_ = 0;  // what is typed next is a time from its start
    }
    beforeRun_.reset();
    display(t);
    time_ = t;
    setInvalid(Problem::Nothing);
}

TimeField& TimeField::setTime(std::optional<TimeOfDay> t) {
    if (t && !t->valid()) return *this;
    // An app may write each time back: typing goes on as if it had not, and a refused entry whose
    // restored time is being told stays. An entry outside the range is not "empty": both have no
    // accepted time.
    const bool showsIt = t ? shown_ && accepted(*shown_) == t : !shown_;
    if (t == time_ && (telling_ || showsIt)) return *this;
    show(t ? nearest(*t, kDaySpan) : std::nullopt);
    return *this;
}

TimeField& TimeField::setClearable(bool on) {
    clearable_ = on;
    return *this;
}

TimeField& TimeField::setRange(std::optional<TimeOfDay> earliest, std::optional<TimeOfDay> latest) {
    if (earliest && !earliest->valid()) earliest.reset();
    if (latest && !latest->valid()) latest.reset();
    if (earliest == earliest_ && latest == latest_) return setTime(time_);
    earliest_ = earliest;
    latest_ = latest;
    show(time_ ? nearest(*time_, kDaySpan) : std::nullopt);
    return *this;
}

std::string TimeField::reasonText(Problem problem) const {
    const Strings& strings = detail::stringsOf(*this);
    switch (problem) {
    case Problem::Nothing: return {};
    case Problem::TooEarly: return strings.format(StringId::TimeErrorTooEarly, {{"time", clockText(rangeStart())}});
    case Problem::TooLate: return strings.format(StringId::TimeErrorTooLate, {{"time", clockText(rangeEnd())}});
    case Problem::Outside:
        return strings.format(StringId::TimeErrorOutside,
                              {{"earliest", clockText(rangeStart())}, {"latest", clockText(rangeEnd())}});
    }
    return {};
}

void TimeField::setInvalid(Problem problem) {
    problem_ = problem;
    if (problem == Problem::Nothing) {
        dropReason(*this, reason_);
        return;
    }
    giveReason(*this, reason_, reasonText(problem));
}

void TimeField::rewordReason() {
    if (problem_ == Problem::Nothing) return;
    rewriteReason(*this, reason_, reasonText(problem_));
}

TimeField::Problem TimeField::problemOf(TimeOfDay t) const {
    if (rangeStart() > rangeEnd()) return Problem::Outside;
    return t < rangeStart() ? Problem::TooEarly : Problem::TooLate;
}

bool TimeField::canFit(TimeOfDay t, int open) const {
    if (accepted(t)) return true;
    if (open >= segmentCount()) return false;
    if (open <= 0) return true;  // the range is never empty
    // The times that share the segments before `open`.
    const int span = open == 1 ? kHourSpan : open == 2 || !seconds_ ? kMinuteSpan : 1;
    if (nearest(t, span)) return true;
    if (!twelve_) return false;
    t.hour = (t.hour + 12) % 24;  // AM/PM is the last segment, so it is open too
    return nearest(t, span).has_value();
}

void TimeField::endRun() {
    pending_ = -1;
    beforeRun_.reset();
}

void TimeField::settle(int open) {
    endRun();
    if (shown_ && !canFit(*shown_, open)) setInvalid(problemOf(*shown_));
}

void TimeField::stringsChanged() {
    Widget::stringsChanged();
    rewordReason();
}

TimeField& TimeField::setShowSeconds(bool on) {
    if (on == seconds_) return *this;
    seconds_ = on;
    current_ = std::min(current_, segmentCount() - 1);
    pending_ = -1;
    show(time_);
    invalidateLayout();
    invalidatePaint();
    notifyAccessibilityChanged();
    return *this;
}

TimeField& TimeField::setTwelveHour(bool on) {
    if (on == twelve_) return *this;
    twelve_ = on;
    current_ = std::min(current_, segmentCount() - 1);
    pending_ = -1;
    show(time_);
    invalidateLayout();
    invalidatePaint();
    notifyAccessibilityChanged();
    return *this;
}

TimeField& TimeField::setAmPmNames(std::string am, std::string pm) {
    if (!am.empty()) am_ = std::move(am);
    if (!pm.empty()) pm_ = std::move(pm);
    rewordReason();
    invalidateLayout();
    invalidatePaint();
    notifyAccessibilityChanged();
    return *this;
}

const std::string& TimeField::amName() const { return am_.empty() ? dateNames().amPm[0] : am_; }

const std::string& TimeField::pmName() const { return pm_.empty() ? dateNames().amPm[1] : pm_; }

int TimeField::segmentCount() const { return 2 + (seconds_ ? 1 : 0) + (twelve_ ? 1 : 0); }

TimeField& TimeField::setCurrentSegment(int index) {
    if (index < 0 || index >= segmentCount() || index == current_) return *this;
    // Going back, the segments after it are not still to come: they were passed.
    settle(index > current_ ? index : segmentCount());
    current_ = index;
    invalidatePaint();
    notifyAccessibilityChanged();
    return *this;
}

TimeField::Seg TimeField::segAt(int index) const {
    switch (index) {
    case 0: return Seg::Hour;
    case 1: return Seg::Minute;
    case 2: return seconds_ ? Seg::Second : Seg::AmPm;
    default: return Seg::AmPm;
    }
}

std::string TimeField::segmentText(int index, const std::optional<TimeOfDay>& t) const {
    const Seg seg = segAt(index);
    if (!t) return seg == Seg::AmPm ? amName() : std::string(kEmptyNumber);
    switch (seg) {
    case Seg::Hour: {
        if (!twelve_) return twoDigits(t->hour);
        const int h = t->hour % 12;
        return std::to_string(h == 0 ? 12 : h);
    }
    case Seg::Minute: return twoDigits(t->minute);
    case Seg::Second: return twoDigits(t->second);
    case Seg::AmPm: return t->hour < 12 ? amName() : pmName();
    }
    return {};
}

std::string TimeField::clockText(TimeOfDay t) const {
    std::string s = segmentText(0, t) + ":" + segmentText(1, t);
    if (seconds_) s += ":" + segmentText(2, t);
    if (twelve_) s += " " + segmentText(segmentCount() - 1, t);
    return s;
}

std::string TimeField::text() const { return shown_ ? clockText(*shown_) : std::string(); }

// --- Geometry ------------------------------------------------------------------------------------

std::array<TimeField::Piece, 4> TimeField::layoutSegments() const {
    const Style& ss = segmentStyle({});
    const float padW = positiveOr0(ss.padding.left) + positiveOr0(ss.padding.right);
    const auto width = [&](std::string_view s) { return positiveOr0(detail::measureText(*this, ss, s, {}).w); };
    const float colon = positiveOr0(detail::measureText(*this, style(), ":", {}).w);
    const float space = positiveOr0(detail::measureText(*this, style(), " ", {}).w);
    // The same width empty and not: the time may change without a layout.
    const float number = std::max(width("00"), width(kEmptyNumber));
    std::array<Piece, 4> out{};
    float x = 0;
    for (int i = 0; i < segmentCount(); ++i) {
        const Seg s = segAt(i);
        if (i > 0) x += s == Seg::AmPm ? space : colon;
        float w = s == Seg::AmPm ? std::max(width(amName()), width(pmName())) : std::max(number, width(segmentText(i, shown_)));
        w += padW;
        out[static_cast<std::size_t>(i)] = {x, w};
        x += w;
    }
    return out;
}

Rect TimeField::textBox(const std::array<Piece, 4>& pieces) const {
    const Rect c = detail::paddedBox(*this, style().padding);
    const Piece last = pieces[static_cast<std::size_t>(segmentCount() - 1)];
    const float w = last.x + last.w;
    // Without the room for all of it the hours show, in both layouts.
    return {detail::rtl(*this) ? c.x + positiveOr0(c.w - w) : c.x, c.y, w, positiveOr0(c.h)};
}

Rect TimeField::segmentRect(int index) const {
    if (index < 0 || index >= segmentCount()) return {};
    const std::array<Piece, 4> pieces = layoutSegments();
    const Rect c = textBox(pieces);
    const Piece pc = pieces[static_cast<std::size_t>(index)];
    return {c.x + pc.x, c.y, pc.w, c.h};
}

Size TimeField::measure(Size) {
    const std::array<Piece, 4> pieces = layoutSegments();
    const Piece last = pieces[static_cast<std::size_t>(segmentCount() - 1)];
    const Style& ss = segmentStyle({});
    const float textH = std::max(positiveOr0(detail::measureText(*this, ss, "00", {}).h) +
                                     positiveOr0(ss.padding.top) + positiveOr0(ss.padding.bottom),
                                 positiveOr0(detail::measureText(*this, style(), "00", {}).h));
    const Insets pad = style().padding;
    return {last.x + last.w + positiveOr0(pad.left) + positiveOr0(pad.right),
            textH + positiveOr0(pad.top) + positiveOr0(pad.bottom)};
}

// --- Editing -------------------------------------------------------------------------------------

void TimeField::commit(std::optional<TimeOfDay> t, Problem problem) {
    setInvalid(problem);
    if (t == time_) return;
    time_ = t;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);  // keeps this field until after the reset below
    struct Telling {
        bool& flag;
        bool before;
        ~Telling() { flag = before; }
    } telling{telling_, std::exchange(telling_, true)};
    timeChanged.emit(t);  // last: user code
}

void TimeField::enter(TimeOfDay t, int open) {
    display(t);
    const std::optional<TimeOfDay> next = accepted(t);
    const std::optional<TimeOfDay> back = beforeRun_.value_or(time_);
    endRun();
    if (next) commit(next, Problem::Nothing);  // user code
    else commit(back, canFit(t, open) ? Problem::Nothing : problemOf(t));  // user code
}

void TimeField::enterDigit(TimeOfDay t) {
    display(t);
    if (const std::optional<TimeOfDay> next = accepted(t)) {
        commit(next, Problem::Nothing);  // user code
        return;
    }
    // The reason there is was for another entry. It may be this one's too, if no second digit helps.
    bool hopeless = problem_ != Problem::Nothing && !canFit(t, current_ + 1);
    for (int second = 0; second <= 9 && hopeless; ++second) {
        TimeOfDay whole = t;
        hopeless = !setTyped(pending_ * 10 + second, whole) || !canFit(whole, current_ + 1);
    }
    setInvalid(hopeless ? problemOf(t) : Problem::Nothing);
}

void TimeField::clear() {
    const std::optional<TimeOfDay> was = time_;
    show(std::nullopt);
    time_ = was;
    commit(std::nullopt, Problem::Nothing);  // user code
}

TimeOfDay TimeField::startTime() const {
    TimeOfDay t = rangeStart();
    if (!seconds_) t.second = 0;  // nobody saw them: accepted() adds them where they are needed
    return t;
}

TimeOfDay TimeField::stepped(TimeOfDay t, Seg seg, int dir) const {
    int value = 0, count = 60;
    int span = 1;             // of one value of the segment, in seconds
    int cycle = kMinuteSpan;  // of all of them
    switch (seg) {
    case Seg::Hour:
        count = twelve_ ? 12 : 24;
        value = t.hour % count;
        span = kHourSpan;
        cycle = twelve_ ? kHalfSpan : kDaySpan;
        break;
    case Seg::Minute:
        value = t.minute;
        span = kMinuteSpan;
        cycle = kHourSpan;
        break;
    case Seg::Second: value = t.second; break;
    case Seg::AmPm:
        count = 2;
        value = t.hour / 12;
        span = kHalfSpan;
        break;
    }
    // The time for another value of the segment, the ones after it as they are if they can be.
    const auto at = [&](int v) -> std::optional<TimeOfDay> {
        TimeOfDay to = t;
        switch (seg) {
        case Seg::Hour: to.hour = t.hour - value + v; break;
        case Seg::Minute: to.minute = v; break;
        case Seg::Second: to.second = v; break;
        case Seg::AmPm: to.hour = t.hour % 12 + v * 12; break;
        }
        return accepted(to) ? std::optional(to) : nearest(to, span);
    };
    const int next = value + dir;
    const bool wraps = next < 0 || next >= count;
    const int wrapped = (next + count) % count;
    if (seg == Seg::AmPm) {  // either way is the other half
        if (const auto to = at(wrapped)) return *to;
    } else if (accepted(t)) {
        // Past the last value the segment starts again, unless the range ends before that.
        if (wraps && (earliest_ || latest_)) {
            const TimeOfDay end = dir > 0 ? rangeEnd() : rangeStart();
            if (sameSpan(t, end, cycle) && (dir > 0 ? end >= *accepted(t) : end <= *accepted(t))) return t;
        }
        return at(wrapped).value_or(t);
    } else {
        for (int v = next; v >= 0 && v < count; v += dir)
            if (const auto to = at(v)) return *to;
    }
    if (accepted(t)) return t;
    if (dir > 0 && t < rangeStart()) return rangeStart();
    if (dir < 0 && t > rangeEnd()) return rangeEnd();
    return t;
}

void TimeField::step(int delta) {
    const Seg seg = segAt(current_);
    TimeOfDay t = shown_.value_or(startTime());
    // A round of the longest segment changes nothing, or ends at the range's end.
    constexpr int kRound = 120;
    int left = std::abs(delta);
    if (left > kRound) left = kRound + left % kRound;
    for (; left > 0; --left) {
        const TimeOfDay next = stepped(t, seg, delta > 0 ? 1 : -1);
        if (next == t) break;
        t = next;
    }
    endRun();
    enter(t, segmentCount());  // user code
}

bool TimeField::setTyped(int v, TimeOfDay& t) const {
    switch (segAt(current_)) {
    case Seg::Hour:
        if (twelve_) {
            if (v < 1 || v > 12) return false;
            t.hour = v % 12 + (t.hour >= 12 ? 12 : 0);
        } else {
            if (v > 23) return false;
            t.hour = v;
        }
        return true;
    case Seg::Minute:
        if (v > 59) return false;
        t.minute = v;
        return true;
    case Seg::Second:
        if (v > 59) return false;
        t.second = v;
        return true;
    case Seg::AmPm: return false;
    }
    return false;
}

void TimeField::typeChar(char32_t c) {
    const Seg seg = segAt(current_);
    const double now = context() ? context()->time() : 0.0;
    if (pending_ >= 0 && now - pendingAt_ > kTypePause) endRun();
    if (seg == Seg::AmPm) {
        endRun();
        if (c >= 128) return;
        const char lc = lowerAscii(static_cast<char>(c));
        TimeOfDay t = shown_.value_or(startTime());
        const std::string& am = amName();
        const std::string& pm = pmName();
        if (!am.empty() && lowerAscii(am[0]) == lc) t.hour %= 12;
        else if (!pm.empty() && lowerAscii(pm[0]) == lc) t.hour = t.hour % 12 + 12;
        else return;
        enter(t, segmentCount());  // user code
        return;
    }
    if (c < '0' || c > '9') return;
    const int d = static_cast<int>(c - '0');
    const int hi = seg == Seg::Hour ? (twelve_ ? 12 : 23) : 59;
    const int last = segmentCount() - 1;
    const int done = current_ + 1;
    TimeOfDay t = shown_.value_or(startTime());
    if (pending_ < 0) beforeRun_ = time_;
    else {
        const int v = pending_ * 10 + d;
        pending_ = -1;
        if (setTyped(v, t)) {
            current_ = std::min(done, last);
            invalidatePaint();
            notifyAccessibilityChanged();  // the current segment (the description) moved
            enter(t, done);  // user code
            return;
        }
        // Past the range: the digit starts the segment again, below.
    }
    if (d * 10 > hi) {  // no two-digit value starts with it: set, and on
        if (!setTyped(d, t)) return;
        current_ = std::min(done, last);
        invalidatePaint();
        notifyAccessibilityChanged();  // the current segment (the description) moved
        enter(t, done);  // user code
        return;
    }
    pending_ = d;
    pendingAt_ = now;
    if (setTyped(d, t)) enterDigit(t);  // user code (a 12-hour 0 waits for its second digit)
}

TextInputOptions TimeField::textInputOptions() const {
    TextInputOptions o;
    o.kind = TextInputKind::Number;
    o.autocorrect = false;
    return o;
}

void TimeField::focusChanged(bool gained) {
    if (!gained) settle(segmentCount());
    wheel_ = 0;
}

bool TimeField::handleEvent(const Event& e) {
    if (const auto* pe = std::get_if<PointerEvent>(&e)) {
        if (pe->action != PointerAction::Down || pe->button != 0 || !enabled()) return false;
        for (int i = 0; i < segmentCount(); ++i)
            if (segmentRect(i).contains(pe->pos)) setCurrentSegment(i);
        return true;
    }
    if (const auto* se = std::get_if<ScrollEvent>(&e)) {
        if (!hasFocus() || !enabled()) return false;  // the wheel scrolls the page otherwise
        wheel_ += se->delta.y;
        const float whole = std::trunc(wheel_);
        if (whole == 0) return true;
        wheel_ -= whole;
        step(static_cast<int>(whole));  // user code
        return true;
    }
    if (const auto* ti = std::get_if<TextInputEvent>(&e)) {
        if (!hasFocus() || !enabled()) return false;
        // A timeChanged slot may remove this field: the rest of the text is dropped then.
        for (const char ch : ti->utf8) {
            const auto u = static_cast<unsigned char>(ch);
            if (u >= 128) continue;  // no segment takes a non-ASCII character
            if (removalPendingFor(*this)) break;
            typeChar(u);  // user code
        }
        return true;
    }
    const auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || !enabled()) return false;
    if (k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    switch (k->key) {  // the hours are at the left in both layouts
    case Key::Left:
        settle(segmentCount());
        setCurrentSegment(std::max(current_ - 1, 0));
        return true;
    case Key::Right:
        settle(current_ + 1);
        setCurrentSegment(std::min(current_ + 1, segmentCount() - 1));
        return true;
    case Key::Up: step(1); return true;    // user code
    case Key::Down: step(-1); return true;  // user code
    case Key::Delete:
    case Key::Backspace:
        if (clearable_) clear();  // user code
        return true;
    case Key::Enter:
        settle(segmentCount());  // as DateField's, which commits its entry
        return false;  // a dialog's button may want it
    default: return false;
    }
}

// --- Paint ---------------------------------------------------------------------------------------

const Style& TimeField::segmentStyle(WidgetStates state) const {
    const Theme& th = theme();
    if (cache_.theme != &th || cache_.generation != th.generation() || cache_.skins != codeSkinVersion() ||
        cache_.tag != tag()) {
        cache_.theme = &th;
        cache_.generation = th.generation();
        cache_.skins = codeSkinVersion();
        cache_.tag = tag();
        for (auto& s : cache_.styles) s.reset();
    }
    state &= WidgetState::Focused | WidgetState::Disabled;
    const std::size_t index = (state.has(WidgetState::Focused) ? 1u : 0u) | (state.has(WidgetState::Disabled) ? 2u : 0u);
    std::optional<Style>& slot = cache_.styles[index];
    if (!slot) slot = resolvePartIn(th, state, 0);  // the theme, then the code skins
    return *slot;
}

void TimeField::paintContent(Painter& p) {
    TextOptions opts;
    const std::array<Piece, 4> pieces = layoutSegments();
    const Rect c = textBox(pieces);
    const WidgetStates base = state() & WidgetState::Disabled;
    const bool hasRing = hasAnyFocus();
    const auto ink = [&](const Style& s) { return shown_ ? s.foreground : partStyle(kTimePlaceholder).foreground; };
    for (int i = 0; i < segmentCount(); ++i) {
        const Piece pc = pieces[static_cast<std::size_t>(i)];
        if (i > 0) {  // the separator before the segment
            const Piece prev = pieces[static_cast<std::size_t>(i - 1)];
            const Rect sep{c.x + prev.x + prev.w, c.y, pc.x - prev.x - prev.w, c.h};
            if (segAt(i) != Seg::AmPm)
                detail::paintText(p, *this, style(), ":", sep, ink(style()), opts, Align::Center);
        }
        WidgetStates st = base;
        if (hasRing && i == current_) st |= WidgetState::Focused;
        const Style& s = segmentStyle(st);
        const Rect box{c.x + pc.x, c.y, pc.w, c.h};
        {
            detail::PartEffects fx(p, *this, 1, box, s);
            detail::paintSkinOrFill(p, *this, 1, box, s, s.radius);
        }
        detail::paintText(p, *this, s, segmentText(i, shown_), box.inset(detail::sided(s.padding, detail::rtl(*this))),
                          ink(s), opts, Align::Center);
    }
}

// --- Accessibility -------------------------------------------------------------------------------

void TimeField::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::SpinButton;
    const Strings& strings = detail::stringsOf(*this);
    if (out.name.empty()) out.name = strings.get(StringId::TimeName);  // focusable: it needs one
    out.value = text();
    if (out.description.empty()) out.description = segmentName();
    if (enabled()) {
        out.actions.add(AccessAction::Increment);
        out.actions.add(AccessAction::Decrement);
    }
}

const std::string& TimeField::segmentName() const {
    const Strings& strings = detail::stringsOf(*this);
    switch (segAt(current_)) {
    case Seg::Hour: return strings.get(StringId::TimeHours);
    case Seg::Minute: return strings.get(StringId::TimeMinutes);
    case Seg::Second: return strings.get(StringId::TimeSeconds);
    case Seg::AmPm: break;
    }
    return strings.get(StringId::TimeAmPm);
}

void TimeField::internalDescribeInvalid(std::string& out, const std::string& reason) const {
    detail::StringsInto::format(out, detail::stringsOf(*this), StringId::TimeInvalid,
                                {{"segment", segmentName()}, {"reason", reason}});
}

bool TimeField::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    switch (action) {
    case AccessAction::Increment:
    case AccessAction::Decrement:
        if (!enabled()) return false;
        step(action == AccessAction::Increment ? 1 : -1);  // user code
        return true;
    default: return Widget::performAccessibilityAction(action, args);
    }
}

}  // namespace wb
