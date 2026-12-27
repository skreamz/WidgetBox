#pragma once
// The library's own texts inside its widgets (internal, not installed): which Strings a widget
// reads, texts kept from them, and texts that the library puts into a widget an app can reach.
//
// - A widget that reads a text when it measures, paints or describes itself, and keeps nothing,
//   needs only stringsOf(): every window lays out and paints again after a change.
// - A text that is kept (it is costly, or returned by reference) has its table beside it, and is
//   made again when that is textOutdated().
// - A text put into another widget (a button of a bar) goes through OwnText, again from the
//   owner's stringsChanged().
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "widgetbox/context.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
class SearchPattern;
}

namespace wb::detail {

// What is wrong with a pattern (empty when it is valid). Defined in text_search.cpp.
std::string searchErrorText(const SearchPattern& p, const Strings& strings);

inline const Strings& englishStrings() {
    static const Strings english;
    return english;
}

// The texts for w: its Context's; English outside a window. Read it each time: setStrings frees the
// old table.
inline const Strings& stringsOf(const Widget& w) {
    const Context* c = w.context();
    return c ? c->strings() : englishStrings();
}

// For a text that a widget keeps: `madeFrom`, a member beside it, is the table it was made from
// (null outside a window). The member holds the table, so that a new one can never have the same
// address and pass for it.
inline bool textOutdated(const std::shared_ptr<const Strings>& madeFrom, const Widget& w) {
    const Context* c = w.context();
    return madeFrom.get() != (c ? &c->strings() : nullptr);
}
inline void noteTable(std::shared_ptr<const Strings>& madeFrom, const Widget& w) {
    const Context* c = w.context();
    madeFrom = c ? c->sharedStrings() : nullptr;
}

// The library's own text in a widget that the app can reach too (a find bar's field, its buttons).
// The widget's public setters mark a text as the app's (appSet), and from then on the functions
// here leave it alone, whatever it says.
struct OwnText {
    enum Part : std::uint8_t { Tooltip = 1, Text = 2, Placeholder = 4 };

    // For the public setters: the app's text now, also when it equals the one before.
    static void appSet(Widget& w, Part p) { w.appTexts_ = static_cast<std::uint8_t>(w.appTexts_ | p); }
    static bool isAppSet(const Widget& w, Part p) { return (w.appTexts_ & p) != 0; }
    // The text is the library's again: for one that it rules, such as a status line.
    static void reclaim(Widget& w, Part p) { w.appTexts_ = static_cast<std::uint8_t>(w.appTexts_ & ~p); }

    static void tooltip(Widget& w, std::string s) {
        put(w, Tooltip, [&] { w.setTooltip(std::move(s)); });
    }
    // A Button's or a Label's text.
    template <class W>
    static void text(W& w, std::string s) {
        put(w, Text, [&] { w.setText(std::move(s)); });
    }
    template <class W>
    static void placeholder(W& w, std::string s) {
        put(w, Placeholder, [&] { w.setPlaceholder(std::move(s)); });
    }

private:
    template <class F>
    static void put(Widget& w, Part p, F&& set) {
        if (isAppSet(w, p)) return;
        set();  // marks it as the app's
        reclaim(w, p);
    }
};

}  // namespace wb::detail
