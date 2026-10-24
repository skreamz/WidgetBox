#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

class ItemView;

// One materialised row of an ItemView: a pooled widget the view binds to a row and rebinds as
// it scrolls. Only the view creates them. typeName is the view's row type ("ListRow",
// "TreeRow"), Role::ViewItem, part "branch" (the tree's expander). Not focusable; hit-test
// visible, so it takes hover and clicks bubble from it to the view.
//
// Without a delegate's content it paints its background, then in its content box (after the
// view's leading inset, the tree indent) the icon (kIconSize square, tinted with
// style().foreground when monochrome) and the elided text. With content (ItemDelegate::create)
// it paints only its background and places the content in that box with arrangeCached. The
// view's current row draws its focus ring (style().focusRing) while the view has focus and its
// window shows focus (Window::focusVisible).
//
// The view sets the index, key, depth, the Checked state (selected rows) and the tag
// ("inactive" while the view has no focus within it). Its measure is the content's plus the
// padding and inset ({0, 0} without content): a view sizes its rows itself.
class ViewItem : public Widget {
public:
    class Passkey {
        Passkey() = default;
        friend class ItemView;
    };
    ViewItem(Passkey, std::string_view type);
    ~ViewItem() override;

    // The row this item shows (Widget::npos while parked).
    std::size_t index() const { return index_; }
    ItemKey key() const { return key_; }
    bool selected() const { return (state() & Checked) != 0; }
    bool isCurrent() const { return current_; }
    // The nesting depth (0 outside a tree).
    std::size_t depth() const { return depth_; }

    // Filled by the view from its model before the delegate's bind. They repaint; they do not
    // lay out (the row's size is the view's).
    ViewItem& setText(std::string text);
    const std::string& text() const { return text_; }
    ViewItem& setIcon(std::optional<Icon> icon);
    const std::optional<Icon>& icon() const { return icon_; }
    // The delegate's widget (null without a delegate).
    Widget* content() const { return content_; }

    std::string_view typeName() const override { return type_; }
    Role role() const override { return Role::ViewItem; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    Rect inkBounds() const override;

protected:
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;

private:
    friend class ItemView;
    // The current row's ring: current, the view focused, focus visible, a visible ring style.
    bool ringShows() const;
    // The content box after the view's leading inset.
    Rect innerBox(Rect r) const;

    std::string type_;
    ItemView* view_ = nullptr;  // cleared by ~ItemView (the items outlive it on that path)
    std::size_t index_ = npos;
    ItemKey key_ = 0;
    std::size_t depth_ = 0;
    bool current_ = false;
    bool stale_ = false;  // bound, but its row changed: bind again
    std::string text_;
    std::optional<Icon> icon_;
    Widget* content_ = nullptr;
    ScopedConnection contentGone_;
};

// Custom row content. `create` runs once per pooled item, adds the content to it
// (item.add<T>(...)) and returns it; `bind` runs on every bind, after the item's text() and
// icon() were filled from the model. Both are user code, run from the view's afterLayout() or
// event handlers, never from a layout pass.
struct ItemDelegate {
    std::function<Widget&(ViewItem& item)> create;
    std::function<void(ViewItem& item, Widget& content)> bind;
};

// The base of the virtualized data views (ListView, TreeView): a ScrollArea whose rows are
// pooled ViewItem widgets. Only the rows in the viewport plus kOverscan on each side are
// materialised; scrolling rebinds them to other rows. All rows have one height (rowHeight()).
//
// Binding (user code: the model and the delegate) never runs in measure or arrange. arrange
// places the items already bound to rows in range at their itemBox, puts the others outside
// the viewport, and when a row in range has no item (or a stale one) asks for afterLayout().
// afterLayout() emits ScrollArea's scrolled first, then binds the missing rows (reusing items
// that left the range, then parked ones, then creating items), parks the unused items, and
// places the bound ones at once, so they show in the same update. A row that becomes visible
// on a scroll (wheel, keys, fling, setScrollOffset) or a resize shows in that update.
//
// Pool rules: a parked item is hidden (so Tab, spatial navigation and hit-testing never reach
// its content) and arranged 1 unit above the viewport; parking and unparking happen only in
// afterLayout() or handlers. An item whose subtree holds the window's focus or a pointer
// capture keeps its row while it does (placed outside the viewport while that row is out of
// range). Parked items beyond twice the rows needed are removed.
//
// Delegate content follows row order among the view's children (bound rows by index, then
// the parked items), so Tab walks a delegate's fields row by row.
//
// Precision: rows are placed at index * rowHeight() in float layout units, exact for the 100000
// rows the views are built for; past about 10^6 rows of 20 units positions lose sub-unit
// precision (variable and very large row counts are out of scope).
//
// Model changes (the protected items* calls, made by a subclass's model handlers) only keep
// books and ask for a layout; rows rebind in the next afterLayout(). The view is a single
// focusable widget (one Tab stop) whatever its rows hold.
class ItemView : public ScrollArea {
public:
    static constexpr std::size_t kOverscan = 2;
    static constexpr float kIconSize = 16;

    ~ItemView() override;

    // The rows, as of the model's last signal.
    std::size_t count() const { return count_; }
    // A fixed row height (0, the default: derived from the row style). Non-finite or negative
    // values count as 0.
    ItemView& setRowHeight(float h);
    // The effective row height: the fixed one, else the row style's font line height (at least
    // kIconSize) plus its vertical padding.
    float rowHeight() const;
    // Replaces the delegate: the pooled items are removed and created again.
    ItemView& setDelegate(ItemDelegate d);

    // Window layout units at the current offset, as of the last layout.
    Rect itemRect(std::size_t index) const;
    // The row under a window point inside the viewport, as of the last layout.
    std::optional<std::size_t> indexAt(Vec2 windowPoint) const;
    // Reveals the row (the least scroll) at the next layout.
    ItemView& scrollToIndex(std::size_t index);
    // The item bound to that row, when it is materialised (else null).
    ViewItem* itemAt(std::size_t index) const;

    bool focusable() const override { return true; }
    void arrange(Rect r) override;

protected:
    explicit ItemView(std::string_view itemType);

    virtual ItemKey keyAt(std::size_t index) const = 0;
    virtual std::optional<std::size_t> indexOfKey(ItemKey key) const = 0;
    // Fills the item's text and icon from the model (user code). Called only from afterLayout()
    // or handlers, with the item's index, key and depth already set.
    virtual void bindItem(ViewItem& item, std::size_t index) = 0;
    // The nesting depth of a row (a tree's; 0 by default). Runs no user code.
    virtual std::size_t depthAt(std::size_t /*index*/) const { return 0; }
    // The space before a row's content inside its padding (a tree's indent; 0 by default).
    virtual float leadingInset(const ViewItem& /*item*/) const { return 0; }

    // Bookkeeping for a model change, made by a subclass's model handlers after the model
    // changed: shifts the bound items, marks changed ones stale, and asks for a layout. Rows
    // are bound again in the next afterLayout().
    void itemsInserted(std::size_t first, std::size_t n);
    void itemsRemoved(std::size_t first, std::size_t n);
    void itemsChanged(std::size_t first, std::size_t n);
    void itemsReset(std::size_t newCount);

    // The content size for a viewport. Default {viewport.w, count() * h}, where h is the row
    // height cached by the last measure or arrange (rowHeight() as it was then; 0 before the
    // first one), so it resolves no style per call.
    virtual Size contentExtent(Size viewport) const;
    // A row's rect in the content box (default: a full-width row).
    virtual Rect itemBox(std::size_t index, Rect contentBox) const;
    // The rows that meet the viewport, half-open, before the overscan.
    virtual std::pair<std::size_t, std::size_t> visibleRange(Rect contentBox, Rect viewport) const;

    Size measureContent(Size available) override;
    void placeContent(Rect contentBox) override;
    bool translatesOnScroll() const override { return false; }
    void afterLayout() override;

private:
    friend class ViewItem;
    // The item bound to `index` (stale or not), or null.
    ViewItem* boundAt(std::size_t index) const;
    // Whether the window's focus is the item or inside it.
    bool focusWithin(const ViewItem& item) const;
    // Whether the item must keep its row: focus or a pointer capture inside it.
    bool pinned(const ViewItem& item) const;
    // The content box at the current offset, as of the last layout.
    Rect contentBoxNow() const;
    // The rows to materialise: visibleRange plus the overscan, clamped to count().
    std::pair<std::size_t, std::size_t> wantedRange(Rect contentBox) const;
    // Where items out of range wait: 1 unit above the viewport.
    Rect outsideRect() const;
    // Binds the missing rows, parks the rest, trims the pool, places the items.
    void bindRows();
    void bindOne(ViewItem& item, std::size_t index);
    ViewItem& createItem();
    void unbind(ViewItem& item);
    // Puts the bound items in row order among the children, parked ones after (delegates only).
    void orderItems();
    // Whether user code removed this view or changed the books since `gen`.
    bool interrupted(std::uint64_t gen) const;
    void forget(ViewItem& item);  // from ~ViewItem

    std::string itemType_;
    std::vector<ViewItem*> pool_;  // every item, bound or parked
    std::size_t count_ = 0;
    float fixedRowHeight_ = 0;
    float rh_ = 0;  // the row height of the last measure or arrange
    ItemDelegate delegate_;
    std::pair<std::size_t, std::size_t> range_{0, 0};  // the last placeContent's wantedRange
    std::optional<std::size_t> reveal_;  // scrollToIndex's request
    std::uint64_t gen_ = 0;  // bumped by every bookkeeping change and pool reset
    bool binding_ = false;
};

}  // namespace wb
