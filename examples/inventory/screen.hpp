// The inventory's window (screen.cpp builds it and keeps it in step with the inventory; smoke.cpp
// holds the --exit runs' scripts and checks; main.cpp the options and the loop).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/button_prompt.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/flow_grid.hpp>
#include <widgetbox/hud.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/skin.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/widgets.hpp>

#include "art.hpp"
#include "items.hpp"
#include "widgets.hpp"

namespace inventory::gui {

inline constexpr wb::Size kWindowSize{1440, 860};
// The smallest window the compact layout is designed for (the --sweep run's smallest size).
inline constexpr wb::Size kMinSize{960, 680};
inline constexpr std::string_view kUsage =
    "usage: widgetbox_inventory [--tooltip] [--pad] [--sweep] [--frames <n>] [--exit]";
// Below this window width the character sheet moves under the paper-doll (one left column).
inline constexpr float kCompactBelow = 1300;
// A slot's side, the bag grid's gap and its top and bottom margin.
inline constexpr float kSlot = 64, kGap = 8, kGridMargin = 14;
// Texture texels per layout unit of the generated art: each texel is two layout units.
inline constexpr float kArtDensity = 0.5f;
// A --frames run's time step per drawn frame.
inline constexpr double kFrameStep = 1.0 / 60.0;
// The effects' lengths: a shine sweeping over an icon, an item dissolving in the bin.
inline constexpr double kShineSeconds = 0.8, kDissolveSeconds = 0.9;
// The attribute bars' full value.
inline constexpr float kAttributeCap = 100;
// The --sweep run's window sizes, in order.
inline constexpr std::array<wb::Size, 6> kSweep{{{1440, 860}, {1299, 860}, {1100, 780}, {960, 680}, {1300, 860},
                                                  {1440, 860}}};
// Room beside the paper-doll's and the bag's slots for their glows (the widest, a legendary
// item's, reaches 8).
inline constexpr float kGlowRoom = 8;

struct Options {
    bool tooltip = false, pad = false, sweep = false, exitAfter = false;
    std::uint64_t frames = 600;
};

inline wb::Vec2 centreOf(wb::Rect r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

// One step of an --exit run: it acts (queued input, a resize) and checks what the earlier steps
// left; it returns why it failed, or nothing.
struct Step {
    std::string name;
    std::function<std::string()> run;
};

// The generated textures by the names the theme uses ("inv/<name>"), and the resolver the
// Context asks while the theme parses.
class ArtSet {
public:
    explicit ArtSet(wb::Context& ctx);
    ~ArtSet();
    ArtSet(const ArtSet&) = delete;
    ArtSet& operator=(const ArtSet&) = delete;
    wb::TextureId id(std::string_view name) const;
    wb::TextureId icon(std::size_t item) const { return icons_.at(item); }
    wb::TextureId glyph(Slot s) const { return glyphs_.at(static_cast<std::size_t>(s)); }
    wb::TextureResolver resolver() const;

private:
    struct Entry {
        wb::TextureId id{wb::TextureId::Invalid};
        wb::Size size{};
    };
    wb::TextureId make(const art::Image& im);
    wb::Context& ctx_;
    std::map<std::string, Entry, std::less<>> byName_;
    std::vector<wb::TextureId> icons_, glyphs_;
};

// The whole window. Built after the App and destroyed before it; connections to `this` go first.
class Screen {
public:
    Screen(wb::App& app, const Options& o);
    ~Screen();
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    // After the first frame: what the flags show (--tooltip, --pad).
    void applyFlags();
    // A --frames run, after each drawn frame: advances the effects a fixed step per frame up to f.
    void frame(std::uint64_t f);
    std::vector<Step> script();
    std::string checkEnd() const;

private:
    // Building (screen.cpp).
    void buildHeader(wb::Widget& parent);
    void buildSheet();
    void buildDoll();
    void buildBag(wb::Widget& parent);
    void buildPrompts(wb::Widget& parent);
    void buildCommands();
    SlotView& makeSlot(wb::Widget& parent, SlotView::Place place, std::size_t index);
    wb::Label& section(wb::Widget& parent, std::string text);
    struct Meter {
        wb::ValueBar* bar = nullptr;
        wb::Label* value = nullptr;
    };
    Meter meter(wb::Widget& parent, std::string name, std::string tag);

    // State.
    SlotView& viewOf(Loc l) const;
    void primaryAction(SlotView& s);
    bool salvage(Loc from);
    void setCategory(Category c);
    void sortBag(SortKey k);
    void changed(std::optional<Loc> landed = std::nullopt, bool animateBars = true);
    void refreshSlot(SlotView& s);
    void refreshSlots();
    void refreshSheet(bool animate);
    void refreshCounts();
    void refreshPrimaryLabel();
    bool matches(const Item& item) const;
    // The focused slot (the commands act on it), from the slots' focused and blurred signals.
    void setFocusSlot(SlotView* s);
    // The selected look (the focused slot and the drop target) and the primary prompt's label.
    void refreshSelection();
    // The slots' tooltip content: the item card for `s`, built each time the window's tooltip
    // opens on it, on a hover or on keyboard or pad focus (null for an empty slot or during a
    // drag).
    std::unique_ptr<wb::Widget> makeTip(const SlotView& s);
    const Item* comparedWith(const SlotView& s) const;
    // The drag and drop hooks of a slot.
    void wireDrag(SlotView& s);
    // Effects: a shine over an icon, the bin's dissolve, at rest otherwise.
    void startShine(SlotView& s);
    void startDissolve(std::size_t item);
    bool advanceFx(double dt);
    void applyIconFx(SlotView& s);
    bool fxRunning() const { return !shines_.empty() || dissolve_.has_value(); }
    void startDriver();
    // The wide or compact layout for a width in layout units, from the root column's resized
    // signal (a window resize or a UI zoom change). The second layout round of the same update
    // lays the new arrangement out, before the paint, and a tooltip or popup over a slot that
    // the switch keeps in view stays open.
    void onResized(float width);
    void placeLayout();

    // The --exit runs (smoke.cpp).
    void pointer(wb::PointerAction a, wb::Vec2 p, int button = 0, double dt = 0);
    void click(wb::Vec2 p, int button = 0);
    void click(const wb::Widget& w, int button = 0) { click(centreOf(w.bounds()), button); }
    void drag(const wb::Widget& from, const wb::Widget& to);
    void key(wb::Key k, wb::Modifiers mods = {});
    void pad(wb::GamepadButton b);
    void type(std::string text);
    void settle();
    void waitForTooltip();
    void resizeWindow(wb::Size s);
    std::size_t cellOf(std::string_view name) const;
    std::string checkOpening() const;
    std::string checkLayout() const;
    std::string checkFit() const;
    std::string checkSheet() const;
    std::string checkSlots() const;
    std::string checkTip(const SlotView& s) const;
    std::vector<Step> tour();
    std::vector<Step> padRun();

    wb::App& app_;
    wb::Context& ctx_;
    wb::Window& win_;
    const Options opts_;
    ArtSet art_;
    wb::ThemeFile* theme_ = nullptr;

    Inventory inv_ = openingInventory();
    Vitals vitals_;
    std::int64_t gold_ = 1284;
    std::size_t salvaged_ = 0, used_ = 0;
    const std::size_t openingTotal_ = openingInventory().itemTotal();
    Category category_ = Category::All;
    std::string query_;
    std::optional<SortKey> sortKey_;
    bool compact_ = false;

    // The effects' clock: a --frames run's frames advanced, the shines and the dissolve.
    std::uint64_t advanced_ = 0;
    double fxTime_ = 0;
    struct Shine {
        SlotView* slot;
        double t;
    };
    std::vector<Shine> shines_;
    std::optional<double> dissolve_;
    std::size_t dissolving_ = 0;  // the catalogue index of the item in the bin

    // The focused slot, and the slot a drag would drop on.
    SlotView* focus_ = nullptr;
    SlotView* dropTarget_ = nullptr;

    wb::Column* shell_ = nullptr;  // the window's root column; its onTick runs the effects
    wb::Row* body_ = nullptr;
    wb::Label *heroName_ = nullptr, *heroLine_ = nullptr;
    wb::Counter* goldCounter_ = nullptr;
    // The character sheet: its panel and scrolled column, and its content (moved between the
    // sheet panel and the doll's column).
    wb::Panel* sheetPanel_ = nullptr;
    wb::ScrollArea* sheetScroll_ = nullptr;
    wb::Column* sheetBox_ = nullptr;
    Meter health_, mana_, xp_;
    std::array<Meter, 4> attributes_{};
    wb::Label *attackPower_ = nullptr, *spellPower_ = nullptr, *defence_ = nullptr, *crit_ = nullptr, *dodge_ = nullptr,
              *gearPower_ = nullptr, *xpToGo_ = nullptr;
    // The paper-doll.
    wb::Panel* dollPanel_ = nullptr;
    wb::ScrollArea* dollScroll_ = nullptr;
    wb::Column* dollColumn_ = nullptr;
    wb::Image* figure_ = nullptr;
    std::array<SlotView*, kSlots> equip_{};
    std::array<wb::Label*, kStats> gearStats_{};
    // The bag.
    wb::Panel* bagPanel_ = nullptr;
    wb::Label *capacity_ = nullptr, *matchCount_ = nullptr, *binHint_ = nullptr;
    wb::TabBar* tabs_ = nullptr;
    wb::TextField* search_ = nullptr;
    wb::Dropdown* sort_ = nullptr;
    wb::ScrollArea* bagScroll_ = nullptr;
    wb::FlowGrid* grid_ = nullptr;
    std::array<SlotView*, kBagSlots> bag_{};
    SlotView* bin_ = nullptr;
    // The prompt bar.
    wb::Panel* promptBar_ = nullptr;
    std::vector<wb::ButtonPrompt*> prompts_;
    wb::Label* dragHint_ = nullptr;
    // The tooltip card on show (made by makeTip; null once destroyed), and the parts the checks
    // read.
    wb::Column* card_ = nullptr;
    wb::ScopedConnection cardGone_;
    wb::Label* tipName_ = nullptr;
    struct TipLine {
        wb::Row* row = nullptr;
        wb::Label *text = nullptr, *delta = nullptr;  // delta: only when compared with worn gear
    };
    std::array<TipLine, kStats> tipLines_{};
    // Whether the card shows (the window's tooltip popup holding it is visible).
    bool tipOpen() const { return card_ && card_->parent() && card_->parent()->visible(); }
    // Commands (prompts, keys and pad buttons).
    wb::Command *primary_ = nullptr, *salvageCmd_ = nullptr, *sortCmd_ = nullptr, *prevCmd_ = nullptr,
                *nextCmd_ = nullptr;

    std::vector<wb::ScopedConnection> conns_;
};

}  // namespace inventory::gui
