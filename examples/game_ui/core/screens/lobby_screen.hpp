#pragma once

#include <cstddef>
#include <memory>

#include "core/lobby.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

class ServerListModel;

// The server browser: a filter field (name or region), a region Dropdown, a sortable TableView of
// the LobbyModel's servers (name, map, mode, players, ping; the ping cells tinted by value),
// Refresh, Join and Back. Join takes the current row, else the first one shown. A touch pull down
// on the list (ScrollArea::setPullToRefresh) refreshes as the button does.
class LobbyScreen : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    explicit LobbyScreen(LobbyModel& lobby);
    ~LobbyScreen() override;

    wb::TextField& filter() { return *filter_; }
    wb::Dropdown& region() { return *region_; }
    wb::TableView& table() { return *table_; }
    wb::Button& refresh() { return *refresh_; }
    wb::Button& join() { return *join_; }
    wb::Button& back() { return *back_; }

    // The rows shown, in display order (sorted, filtered).
    std::size_t shownCount() const;
    const ServerRow& shownRow(std::size_t displayIndex) const;

    // Re-rolls the model and fades the rows in (the theme's rows-in, played from here: an
    // on-appear trigger would not replay), then ends a pull's refresh (ScrollArea::endRefresh).
    void refreshRows();

    // Fires with the chosen server.
    wb::Signal<const ServerRow&> joined;

private:
    void applyFilter();
    void joinCurrent();

    LobbyModel& lobby_;
    std::shared_ptr<ServerListModel> model_;
    wb::TextField* filter_ = nullptr;
    wb::Dropdown* region_ = nullptr;
    wb::TableView* table_ = nullptr;
    wb::Button* refresh_ = nullptr;
    wb::Button* join_ = nullptr;
    wb::Button* back_ = nullptr;
};

}  // namespace game
