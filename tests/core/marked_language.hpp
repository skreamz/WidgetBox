#pragma once

// The marked language, for the tests that no built-in text escapes translation
// (tests/core/test_marked_language.cpp, tests/code/test_marked_language_code.cpp).
//
// Every text of the library is put between two marks, U+27E6 and U+27E7, and made longer. The app's
// texts have marks of their own (app()). What fills a placeholder stands outside the marks, so it
// must bring its own. A scenario shows widgets and calls Stage::check() in each
// state. That reads what was drawn, from the draw list itself, and what a screen reader has, from
// the nodes of the accessibility tree. A letter outside a mark is a text that Strings does not know:
// the test fails and names the widget and the text.
//
// Outside a mark these are fine:
// - digits, signs, symbols and every character that is not ASCII: no English is written with them.
//   So an app text that a widget cuts up or edits (a document, a typed value) is in Greek here;
// - the letter, digit or F key of a shortcut, right after a '+' ("[Ctrl]+X");
// - a colour's code in hex digits, right after a '#' ("#FF8000");
// - what a scenario allows by Stage::allow, with a reason. One that is never met fails.
//
// Each text also has a character of its own after its first mark. So the texts that were shown or
// spoken are known without any hook in the library ("every string is used").

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/date_time.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widget.hpp"

namespace wb::test::marked {

inline constexpr char32_t kOpen = 0x27E6, kClose = 0x27E7;        // the library's texts
inline constexpr char32_t kAppOpen = 0x27EA, kAppClose = 0x27EB;  // the app's
inline constexpr char32_t kFirstTag = 0xE000;                     // plus the id's number

// A text of the app.
inline std::string app(std::string_view text) { return "\u27EA" + std::string(text) + "\u27EB"; }

inline std::string utf8(char32_t c) {  // three bytes, as the marks and tags are
    const auto n = static_cast<std::uint32_t>(c);
    return {static_cast<char>(0xE0u | (n >> 12)), static_cast<char>(0x80u | ((n >> 6) & 0x3Fu)),
            static_cast<char>(0x80u | (n & 0x3Fu))};
}

inline Strings strings() {
    const auto mark = [](StringId id, std::string_view english) {
        const std::string open = utf8(kOpen), close = utf8(kClose);
        std::string out = open + utf8(kFirstTag + static_cast<char32_t>(id));
        for (std::size_t i = 0; i < english.size(); ++i) {
            const char c = english[i];
            const bool doubled = i + 1 < english.size() && english[i + 1] == c;
            if ((c == '{' || c == '}') && doubled) {  // a brace of the text
                out += c;
                out += english[++i];
            } else if (c == '{') {  // a placeholder
                out += close + c;
            } else if (c == '}') {
                out += c + open;
            } else {
                out += c;
            }
        }
        out.append(english.size() / 3 + 1, '~');  // longer, as most languages are
        return out + close;
    };
    Strings s;
    for (const StringId id : Strings::all()) {
        const std::string one = Strings().get(id, PluralForm::One);
        REQUIRE_FALSE(s.set(id, mark(id, Strings::english(id))));
        if (one != Strings::english(id)) REQUIRE_FALSE(s.set(id, PluralForm::One, mark(id, one)));
    }
    return s;
}

// Month and weekday names are set for the process, by the app: they have its marks.
struct MarkedDates {
    DateNames before = dateNames();
    MarkedDates() {
        DateNames n = before;
        const auto mark = [](auto& names) {
            for (std::string& name : names) name = app(name);
        };
        mark(n.months);
        mark(n.monthsShort);
        mark(n.weekdays);
        mark(n.weekdaysShort);
        mark(n.amPm);
        setDateNames(n);
    }
    ~MarkedDates() { setDateNames(before); }
    MarkedDates(const MarkedDates&) = delete;
    MarkedDates& operator=(const MarkedDates&) = delete;
};

// What one text holds: words with a letter outside every mark, and the library's texts in it.
struct Reading {
    std::vector<std::string> bare;
    std::set<StringId> ids;
};
inline Reading read(std::string_view text) {
    const auto letter = [](char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); };
    const auto digit = [](char32_t c) { return c >= U'0' && c <= U'9'; };
    Reading out;
    int depth = 0;
    std::string word;
    bool letters = false;
    char32_t before = 0, sign = 0;  // the character before this one, and the one before the word
    const auto end = [&] {
        const bool key = word.size() == 1 ||
                         (word.starts_with('F') && word.find_first_not_of("0123456789", 1) == std::string::npos);
        const bool color = (word.size() == 6 || word.size() == 8) &&
                           word.find_first_not_of("0123456789ABCDEF") == std::string::npos;
        if (letters && !(sign == U'+' && key) && !(sign == U'#' && color)) out.bare.push_back(word);
        word.clear();
        letters = false;
    };
    for (std::size_t i = 0; i < text.size();) {
        const char32_t c = wb::detail::decodeUtf8(text, i);
        if (depth == 0 && (letter(c) || digit(c))) {
            if (word.empty()) sign = before;
            word += static_cast<char>(c);
            letters = letters || letter(c);
        } else {
            end();
        }
        if (c == kOpen || c == kAppOpen) ++depth;
        if ((c == kClose || c == kAppClose) && depth > 0) --depth;
        if (c >= kFirstTag && c < kFirstTag + static_cast<char32_t>(StringId::Count))
            out.ids.insert(static_cast<StringId>(c - kFirstTag));
        before = c;
    }
    end();
    return out;
}

// MonoTestFont whose glyphs carry, as uv, which text they are of. So a draw list says what was
// drawn, however long ago the text was shaped and whether or not it was only measured.
class SpyFont : public MonoTestFont {
public:
    explicit SpyFont(std::vector<std::string>* texts) : texts_(texts) {}
    static constexpr float kFirst = 1000;  // real uv of this font are 0 and 1

    GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                   const TextOptions& o) override {
        GlyphRun run = MonoTestFont::shape(t, family, size, scale, o);
        sign(run, std::string(t));
        return run;
    }
    // Rich text is laid out word by word: it is signed as one text.
    GlyphRun shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& o) override {
        GlyphRun run = MonoTestFont::shapeRunsFor(runs, scale, o);
        std::string t;
        for (const TextRun& r : runs) t += r.utf8;
        sign(run, std::move(t));
        return run;
    }

private:
    void sign(GlyphRun& run, std::string text) {
        const float n = kFirst + static_cast<float>(texts_->size());
        texts_->push_back(std::move(text));
        for (Rect& uv : run.uv) uv = {n, 0, 0, 0};
    }
    std::vector<std::string>* texts_;
};

template <class T>
void collect(const Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(const Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

// Before: the language is set before the scenario builds anything. While: everything is built and
// opened in English, and each check() changes the language and back.
enum class Set { Before, While };

// What the scenarios of one run met.
struct Seen {
    std::set<StringId> ids;
    std::set<std::string> types;  // typeName() of every widget that was visible at a check
};

class Stage {
public:
    std::vector<std::string> shaped;  // SpyFont's; outlives ctx
    FakePlatform platform;
    MarkedDates dates;
    Context ctx;
    RecordingAccessBridge bridge;
    Window& win;
    Column& col;

    Stage(std::string_view scenario, Set set, Seen& seen, Size size = {1600, 1200})
        : win(ctx.createWindow({.title = app("Window"), .size = size})),
          col(win.root().add<Column>()),
          scenario_(scenario),
          set_(set),
          seen_(seen) {
        ctx.setPlatform(&platform);
        ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);  // no animation hides a text at the moment of a check
        if (set == Set::Before) ctx.setStrings(strings());
        frame();
    }
    ~Stage() {
        for (const auto& [word, use] : allowed_) {
            CAPTURE(scenario_);
            CAPTURE(word);
            CHECK_MESSAGE(use.met, "an allowed word that was never shown or spoken: take it out");
        }
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    Set set() const { return set_; }
    // A word that may stand outside a mark in this scenario, and why.
    void allow(std::string word, std::string_view reason) {
        CHECK_FALSE(reason.empty());
        allowed_[std::move(word)];
    }

    // --- driving ---
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.update(0);
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), KeyEvent{k, false, false, m});
        frame();
    }
    void type(std::string text) {
        ctx.queueEvent(win.id(), TextInputEvent{std::move(text)});
        frame();
    }
    void pointer(PointerAction a, Vec2 p, int button = 0, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), PointerEvent{a, t, p, button, 1, 1, {}});
        frame();
    }
    void click(Vec2 p, int button = 0) {
        pointer(PointerAction::Down, p, button);
        pointer(PointerAction::Up, p, button);
    }
    void click(const Widget& w, int button = 0) { click(w.bounds().center(), button); }
    // A long press by touch, which opens the edit bar over text.
    void hold(Vec2 p) {
        pointer(PointerAction::Down, p, 0, PointerType::Touch);
        frame(0.6);
        pointer(PointerAction::Up, p, 0, PointerType::Touch);
    }
    Menu& openMenu() {
        for (const auto& c : win.overlay().children())
            if (auto* m = dynamic_cast<Menu*>(c.get()); m && m->isOpen()) return *m;
        FAIL("no menu is open in " << scenario_);
        std::abort();
    }
    // Clicks the open menu's item with the text `id`.
    void choose(StringId id) {
        std::string want;
        for (const char c : ctx.strings().get(id))
            if (c != '&') want += c;
        for (const MenuItem* i : all<MenuItem>(openMenu()))
            if (i->text() == want) {
                click(*i);
                return;
            }
        FAIL("no menu item '" << Strings::key(id) << "' in " << scenario_);
    }
    // The button with the text `id`, inside w.
    template <class B>
    B& button(const Widget& w, StringId id) {
        for (B* b : all<B>(w))
            if (b->text() == ctx.strings().get(id)) return *b;
        FAIL("no button '" << Strings::key(id) << "' in " << scenario_);
        std::abort();
    }

    // --- reading ---
    // Everything shown and spoken now, in the marked language. `state` names it in a failure.
    void check(std::string_view state) {
        CAPTURE(scenario_);
        if (set_ == Set::Before) {
            frame();
            readAll(state);
            return;
        }
        bridge.clear();
        ctx.setStrings(strings());
        frame();
        readAll(state);
        ctx.setStrings(Strings{});
        frame();
        readBack(state);
    }
    // check(), then the same with each tooltip open that a visible widget of `in` has.
    void checkWithTooltips(std::string_view state, Widget& in) {
        check(state);
        std::vector<Widget*> tipped;
        for (Widget* w : all<Widget>(in))
            if (!w->tooltip().empty() && shows(*w)) tipped.push_back(w);
        std::size_t open = 0;
        for (Widget* w : tipped) {
            Window* on = w->window();
            on->showTooltip(*w);
            frame();
            if (on->tooltipAnchor() != w) continue;  // scrolled or cut out of view
            ++open;
            check(std::string(state) + ", a tooltip");
            on->hideTooltip();
        }
        CHECK_MESSAGE(open > 0, "no tooltip opened in " << scenario_ << ", " << state);
        frame();
    }
    // A text that the library gives to the app (the name of an undo step). It is made once, so only
    // the run that sets the language first can judge it.
    void given(std::string_view state, std::string_view text) {
        CHECK_FALSE(text.empty());
        if (set_ == Set::Before) judge(text, state, "the app", "gives the app");
    }

private:
    struct Allowed {
        bool met = false;
    };
    static bool shows(const Widget& w) {
        for (const Widget* p = &w; p; p = p->parent())
            if (!p->visible()) return false;
        return true;
    }
    // "Button in Dialog"
    static std::string nameOf(const Widget& w) {
        std::string out(w.typeName());
        for (const Widget* p = w.parent(); p; p = p->parent())
            if (p->typeName() != "Widget" && p->typeName() != "Column" && p->typeName() != "Row")
                return out + " in " + std::string(p->typeName());
        return out;
    }
    static const Widget* at(const Widget& w, Vec2 p) {
        const auto children = w.children();
        for (std::size_t i = children.size(); i-- > 0;) {
            if (!children[i]->visible()) continue;
            if (const Widget* found = at(*children[i], p)) return found;
        }
        const Rect r = w.mapRectToWindow(w.bounds());
        return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h ? &w : nullptr;
    }

    void judge(std::string_view text, std::string_view state, const std::string& widget, std::string_view how) {
        const Reading r = read(text);
        seen_.ids.insert(r.ids.begin(), r.ids.end());
        for (const std::string& word : r.bare) {
            if (const auto it = allowed_.find(word); it != allowed_.end()) {
                it->second.met = true;
                continue;
            }
            if (!reported_.insert(widget + '\n' + std::string(text)).second) continue;
            FAIL_CHECK("not translated: " << widget << " " << how << " \"" << std::string(text) << "\" (" << scenario_
                                          << ", " << state << ")");
        }
    }
    void readAll(std::string_view state) {
        forEachText([&](std::string_view text, const std::string& widget, std::string_view how) {
            judge(text, state, widget, how);
        });
        for (const auto& e : bridge.events) judge(e.text, state, "an announcement", "speaks");
        for (const auto& t : platform.titles) judge(t.second, state, "a window's title", "shows");
        for (const WindowDesc& d : platform.createdDescs) judge(d.title, state, "a window's title", "shows");
        for (Window* w : ctx.windows())
            for (const Widget* top : {static_cast<const Widget*>(&w->root()), static_cast<const Widget*>(&w->overlay())}) {
                noteType(*top);
                for (const Widget* c : all<Widget>(*top)) noteType(*c);
            }
    }
    void noteType(const Widget& w) {
        if (shows(w)) seen_.types.insert(std::string(w.typeName()));
    }
    // Back in English: a text that still has a mark was kept and not made again.
    void readBack(std::string_view state) {
        forEachText([&](std::string_view text, const std::string& widget, std::string_view how) {
            if (read(text).ids.empty() || !reported_.insert("back\n" + widget + '\n' + std::string(text)).second) return;
            FAIL_CHECK("still in the language before: " << widget << " " << how << " \"" << std::string(text) << "\" ("
                                                        << scenario_ << ", " << state << ")");
        });
    }
    void forEachText(const std::function<void(std::string_view, const std::string&, std::string_view)>& fn) {
        std::map<std::uint64_t, std::string> names;  // by the widget's serial
        std::size_t drawn = 0;
        for (Window* w : ctx.windows()) {
            for (const Widget* top :
                 {static_cast<const Widget*>(&w->root()), static_cast<const Widget*>(&w->overlay())}) {
                names[top->serial()] = nameOf(*top);
                for (const Widget* c : all<Widget>(*top)) names[c->serial()] = nameOf(*c);
            }
            const DrawList& list = ctx.paintWindow(*w);
            std::map<std::size_t, Vec2> texts;  // drawn now, with the place of a glyph
            for (const DrawCmd& cmd : list.commands) {
                if (cmd.texture != TextureId{1}) continue;
                for (std::uint32_t i = 0; i < cmd.indexCount; ++i) {
                    const Vertex& v = list.vertices[list.indices[cmd.indexOffset + i]];
                    if (v.uv.x >= SpyFont::kFirst)
                        texts.try_emplace(static_cast<std::size_t>(v.uv.x - SpyFont::kFirst), v.pos);
                }
            }
            drawn += texts.size();
            for (const auto& [n, pos] : texts) {
                REQUIRE(n < shaped.size());
                const Widget* by = at(w->overlay(), pos);
                if (!by || by == &w->overlay()) by = at(w->root(), pos);
                fn(shaped[n], by ? nameOf(*by) : std::string("a window"), "shows");
            }
        }
        AccessTree* tree = ctx.accessibilityTree();
        REQUIRE(tree != nullptr);
        std::size_t spoken = 0;
        const std::function<void(const AccessNode&)> visit = [&](const AccessNode& n) {
            const auto it = names.find(n.id.widget);
            const std::string widget = it != names.end() ? it->second : std::string("a widget");
            for (const std::string* text : {&n.info.name, &n.info.description, &n.info.value}) {
                if (text->empty()) continue;
                ++spoken;
                fn(*text, widget, "speaks");
            }
            if (n.info.editText) fn(*n.info.editText, widget, "gives a reader to edit");
            const std::vector<AccessNodeId> children = n.children;
            for (const AccessNodeId& c : children)
                if (const AccessNode* child = tree->node(c)) visit(*child);
        };
        for (const WindowId id : tree->windows())
            if (const AccessNode* root = tree->root(id)) visit(*root);
        // A spy that sees nothing would pass every widget.
        CHECK_MESSAGE(drawn + spoken > 0, "nothing was shown or spoken in " << scenario_);
    }

    std::string scenario_;
    Set set_;
    Seen& seen_;
    std::map<std::string, Allowed> allowed_;
    std::set<std::string> reported_;
};

// A scenario: shows widgets and calls Stage::check in each state.
struct Scenario {
    std::string_view name;
    void (*play)(Stage&);
};
inline std::vector<Scenario>& scenarios() {
    static std::vector<Scenario> list;
    return list;
}
inline void play(const Scenario& s, Set set, Seen& seen) {
    CAPTURE(s.name);
    Stage stage(s.name, set, seen);
    s.play(stage);
}
inline void playBoth(const Scenario& s) {
    Seen seen;
    play(s, Set::Before, seen);
    play(s, Set::While, seen);
}
inline Seen playAll() {
    Seen seen;
    for (const Scenario& s : scenarios()) play(s, Set::Before, seen);
    return seen;
}

// Defines a scenario and its test case: MARKED_CASE(menus, "menus") { s.check("..."); }
#define MARKED_CASE(id, title)                                                                     \
    static void marked_##id(wb::test::marked::Stage&);                                             \
    static const bool marked_##id##_listed = [] {                                                  \
        wb::test::marked::scenarios().push_back({title, &marked_##id});                            \
        return true;                                                                               \
    }();                                                                                           \
    TEST_CASE("marked language: " title) {                                                         \
        CHECK(marked_##id##_listed);                                                               \
        wb::test::marked::playBoth({title, &marked_##id});                                         \
    }                                                                                              \
    static void marked_##id(wb::test::marked::Stage& s)

// The names of the classes in the headers under `dir` that are widgets, by their base classes.
inline std::set<std::string> widgetClasses(const std::filesystem::path& dir) {
    static const std::regex kClass(R"((?:class|struct)\s+(\w+)(?:\s+final)?\s*:\s*(?:public\s+)?(?:\w+::)*(\w+))");
    std::vector<std::pair<std::string, std::string>> derived;  // class, base
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
        if (entry.path().extension() != ".hpp") continue;
        std::ifstream in(entry.path());
        for (std::string line; std::getline(in, line);) {
            std::smatch m;
            if (std::regex_search(line, m, kClass)) derived.emplace_back(m[1], m[2]);
        }
    }
    std::set<std::string> out{"Widget"};
    for (std::size_t before = 0; before != out.size();) {
        before = out.size();
        for (const auto& [name, base] : derived)
            if (out.contains(base)) out.insert(name);
    }
    return out;
}

}  // namespace wb::test::marked
