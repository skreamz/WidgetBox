#include "core/screens/lobby_screen.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include "core/screens/prompt_bar.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"

namespace game {

namespace {

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

}  // namespace

// The servers that pass the filter, as a ListModel (a row is an index into the shown list).
class ServerListModel : public wb::ListModel {
public:
    explicit ServerListModel(const LobbyModel& lobby) : lobby_(lobby) { rebuild(); }

    void setFilter(const std::string& text, std::string region) {
        text_ = lower(text);
        region_ = std::move(region);
        rebuild();
        reset.emit();
    }
    // The servers' values changed.
    void refreshed() {
        rebuild();
        reset.emit();
    }

    std::size_t rowCount() const override { return shown_.size(); }
    const ServerRow& source(std::size_t row) const { return lobby_.rows()[shown_.at(row)]; }
    std::string text(std::size_t row, std::size_t column) const override {
        const ServerRow& r = source(row);
        switch (column) {
            case 0: return r.name;
            case 1: return r.map;
            case 2: return r.mode;
            case 3: return std::to_string(r.players) + "/" + std::to_string(r.maxPlayers);
            default: return std::to_string(r.ping);
        }
    }

private:
    void rebuild() {
        shown_.clear();
        const auto rows = lobby_.rows();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const ServerRow& r = rows[i];
            if (!region_.empty() && r.region != region_) continue;
            if (!text_.empty() && lower(r.name).find(text_) == std::string::npos &&
                lower(r.region).find(text_) == std::string::npos)
                continue;
            shown_.push_back(i);
        }
    }

    const LobbyModel& lobby_;
    std::vector<std::size_t> shown_;
    std::string text_, region_;
};

LobbyScreen::LobbyScreen(LobbyModel& lobby) : lobby_(lobby), model_(std::make_shared<ServerListModel>(lobby)) {
    setTag("panel");
    setSpacing(8);
    auto& title = add<wb::Label>("Server browser");
    title.setTag("title");

    auto& bar = add<wb::Row>();
    bar.setSpacing(8);
    filter_ = &bar.add<wb::TextField>();
    filter_->setPlaceholder("Filter by name or region");
    filter_->setInputKind(wb::TextInputKind::Search);  // a phone shows its search keyboard
    filter_->layout().stretch = 1;
    std::vector<std::string> regions{"All regions"};
    for (const ServerRow& r : lobby.rows())
        if (std::find(regions.begin(), regions.end(), r.region) == regions.end()) regions.push_back(r.region);
    region_ = &bar.add<wb::Dropdown>(regions);
    region_->setSelected(0);
    region_->setAccessibleName("Region");
    filter_->onChange([this](const std::string&) { applyFilter(); });
    region_->onChange([this](std::size_t) { applyFilter(); });

    // The table, and the buttons in a column beside it: a D-pad cannot leave a long table
    // downwards, but Right reaches them.
    auto& body = add<wb::Row>();
    body.setSpacing(12);
    body.layout().stretch = 1;
    table_ = &body.add<wb::TableView>();
    table_->layout().stretch = 1;
    // Measured short and stretched to fill: a table measured at its rows' height would squeeze
    // the filter row under the phone preset's minimum target size.
    table_->layout().preferred.h = 120;
    table_->body().setTag("rows-fade");
    table_->body().setAccessibleName("Servers");  // the body is the table's accessibility node
    table_->setModel(model_);
    ServerListModel* const m = model_.get();
    wb::TableColumn players{.title = "Players", .width = 90, .modelColumn = 3, .id = "players"};
    players.less = [m](std::size_t a, std::size_t b) { return m->source(a).players < m->source(b).players; };
    wb::TableColumn ping{.title = "Ping", .width = 80, .modelColumn = 4, .id = "ping"};
    ping.less = [m](std::size_t a, std::size_t b) { return m->source(a).ping < m->source(b).ping; };
    ping.delegate.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Label>(""); };
    ping.delegate.bind = [m](wb::ViewItem& item, wb::Widget& w) {
        const std::size_t row = static_cast<std::size_t>(item.key());
        if (row >= m->rowCount()) return;
        const int ms = m->source(row).ping;
        auto& label = static_cast<wb::Label&>(w);
        label.setText(std::to_string(ms));
        label.setTag(ms < 60 ? "ping-good" : ms < 120 ? "ping-mid" : "ping-bad");
    };
    table_->setColumns({{.title = "Server", .width = 220, .modelColumn = 0, .id = "server"},
                        {.title = "Map", .width = 120, .modelColumn = 1, .id = "map"},
                        {.title = "Mode", .width = 120, .modelColumn = 2, .id = "mode"},
                        std::move(players), std::move(ping)});
    table_->setSelectionMode(wb::SelectionMode::Single);

    auto& buttons = body.add<wb::Column>();
    buttons.setSpacing(10);
    buttons.layout().minSize = {140, 0};
    refresh_ = &buttons.add<wb::Button>("Refresh");
    join_ = &buttons.add<wb::Button>("Join");
    back_ = &buttons.add<wb::Button>("Back");
    for (wb::Button* b : {refresh_, join_, back_}) b->setTag("lobby-button");
    refresh_->onClick([this] { refreshRows(); });
    // On a phone a pull down on the list refreshes too (the toolkit takes only a touch pull, so
    // the mouse and the pad keep the button; screen readers get the list's refresh action).
    table_->body().setPullToRefresh(true);
    table_->body().refreshRequested.connect([this] { refreshRows(); });
    join_->onClick([this] { joinCurrent(); });
    table_->onActivated([this](wb::ItemKey) { joinCurrent(); });
    addPromptBar(*this);
}

LobbyScreen::~LobbyScreen() = default;

std::size_t LobbyScreen::shownCount() const { return model_->rowCount(); }

const ServerRow& LobbyScreen::shownRow(std::size_t displayIndex) const {
    const auto key = table_->body().keyOfIndex(displayIndex);
    return model_->source(key ? static_cast<std::size_t>(*key) : 0);
}

void LobbyScreen::applyFilter() {
    const std::optional<std::size_t> sel = region_->selected();
    model_->setFilter(filter_->text(), sel.value_or(0) > 0 ? std::string(region_->selectedText()) : std::string());
    join_->setEnabled(model_->rowCount() > 0);
}

void LobbyScreen::refreshRows() {
    lobby_.refresh();
    model_->refreshed();
    table_->body().endRefresh();  // the list is rebuilt: a pull's held room closes
    if (wb::Context* c = context()) {
        if (auto a = table_->body().theme().animation("rows-in")) c->animator().start(table_->body(), std::move(a));
    }
}

void LobbyScreen::joinCurrent() {
    if (model_->rowCount() == 0) return;
    const auto current = table_->current();
    const auto key = current ? current : table_->body().keyOfIndex(0);
    if (!key || *key >= model_->rowCount()) return;
    joined.emit(model_->source(static_cast<std::size_t>(*key)));
}

}  // namespace game
