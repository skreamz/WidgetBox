#pragma once
// The library's own texts inside its widgets (internal, not installed): which Strings a widget
// reads, texts kept from them, and texts that the library puts into a widget an app can reach.
//
// - A widget that reads a text when it measures, paints or describes itself, and keeps nothing,
//   needs only stringsOf(): every window lays out and paints again after a change.
// - A text that is kept (it is costly, or returned by reference) has its table beside it, and is
//   made again when that is textOutdated().
// - A text put into another widget (a button of a bar) goes through OwnText, again from the
//   owner's stringsChanged(). An owner with many of them lists them once in an OwnTextList.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/region.hpp"
#include "widgetbox/signal.hpp"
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

// How w writes numbers and dates for a person: as its Context's region, or the default outside a
// window. Never for text that is saved or read back by code.
inline const Region& regionOf(const Widget& w) {
    static const Region standard;
    const Context* c = w.context();
    return c ? c->region() : standard;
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
    enum Part : std::uint8_t { Tooltip = 1, Text = 2, Placeholder = 4, Name = 8, Reason = 16, SpokenLabel = 32 };

    // For the public setters: the app's text now, also when it equals the one before.
    static void appSet(Widget& w, Part p) { w.appTexts_ = static_cast<std::uint8_t>(w.appTexts_ | p); }
    static bool isAppSet(const Widget& w, Part p) { return (w.appTexts_ & p) != 0; }
    // The text is the library's again: for one that it rules, such as a status line.
    static void reclaim(Widget& w, Part p) { w.appTexts_ = static_cast<std::uint8_t>(w.appTexts_ & ~p); }

    static void tooltip(Widget& w, std::string s) {
        put(w, Tooltip, [&] { w.setTooltip(std::move(s)); });
    }
    // Its accessible name.
    static void name(Widget& w, std::string s) {
        put(w, Name, [&] { w.setAccessibleName(std::move(s)); });
    }
    // Its label(), the name it gives itself.
    static void label(Widget& w, std::string s) {
        put(w, SpokenLabel, [&] { w.setLabel(std::move(s)); });
    }
    // Its invalid reason. One set for something new is reclaimed first.
    static void reason(Widget& w, std::string s) {
        put(w, Reason, [&] { w.setInvalidReason(std::move(s)); });
    }
    // A Button's, a Label's or a Checkbox's text.
    template <class W>
    static void text(W& w, std::string s) {
        put(w, Text, [&] { w.setText(std::move(s)); });
    }
    // The text of a label or button that its owner rules (a count, an error): over what an app set.
    template <class W>
    static void ruledText(W& w, std::string s) {
        reclaim(w, Text);
        text(w, std::move(s));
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

// The library's texts in the parts of one widget: how each is made, until its part goes.
class OwnTextList {
public:
    // `apply` puts the text into w, through OwnText.
    void add(Widget& w, std::function<void(const Strings&)> apply) {
        entries_.push_back(std::make_unique<Entry>());
        Entry& e = *entries_.back();
        e.apply = std::move(apply);
        e.gone = w.destroyed.connect([&e] {
            e.apply = nullptr;
            e.gone.disconnect();
        });
    }
    template <class W>
    void text(W& w, StringId id) {
        add(w, [&w, id](const Strings& s) { OwnText::text(w, s.get(id)); });
    }
    void name(Widget& w, StringId id) {
        add(w, [&w, id](const Strings& s) { OwnText::name(w, s.get(id)); });
    }
    void label(Widget& w, StringId id) {
        add(w, [&w, id](const Strings& s) { OwnText::label(w, s.get(id)); });
    }
    void refresh(const Strings& strings) const {
        for (const auto& e : entries_)
            if (e->apply) e->apply(strings);
    }

private:
    struct Entry {
        std::function<void(const Strings&)> apply;
        ScopedConnection gone;
    };
    std::vector<std::unique_ptr<Entry>> entries_;
};

}  // namespace wb::detail
