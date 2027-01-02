// ListView: an ItemView over a ListModel.
#include "widgetbox/list_view.hpp"

#include "list_edit.hpp"

namespace wb {

ListView::ListView() : ItemView("ListRow") {}

ListView& ListView::setModel(std::shared_ptr<ListModel> model) {
    // Disconnected before the old model may go with the last reference.
    inserted_.disconnect();
    removed_.disconnect();
    moved_.disconnect();
    changed_.disconnect();
    reset_.disconnect();
    model_ = std::move(model);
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

std::optional<std::size_t> ListView::modelRowCount() const { return model_ ? model_->rowCount() : 0; }

std::optional<std::size_t> ListView::indexOfKey(ItemKey key) const {
    if (key >= count()) return std::nullopt;
    return static_cast<std::size_t>(key);
}

void ListView::bindItem(ViewItem& item, std::size_t index) {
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

std::string ListView::itemText(std::size_t index) {
    const std::shared_ptr<ListModel> m = model_;
    return m && index < m->rowCount() ? m->text(index, 0) : std::string();
}

void ListView::itemTextInto(std::size_t index, std::string& out) {
    const std::shared_ptr<ListModel> m = model_;
    if (m && index < m->rowCount()) m->textInto(index, 0, out);
    else out.clear();
}

bool ListView::keyEnabled(ItemKey key) const { return detail::rowEnabled(model_, key); }

bool ListView::canEditItem(ItemKey key, std::size_t column) const {
    return column == 0 && detail::canEditCell(model_, key, 0);
}

std::optional<std::string> ListView::commitItemEdit(ItemKey key, std::size_t column, std::string text) {
    if (column != 0) return ItemView::commitItemEdit(key, column, std::move(text));
    return detail::commitCell(model_, key, 0, std::move(text));
}

std::optional<std::string> ListView::modelEditText(ItemKey key, std::size_t column) const {
    return column == 0 ? detail::cellEditText(model_, key, 0) : std::nullopt;
}

std::string ListView::editText(ItemKey key, std::size_t column) const {
    if (column != 0) return {};
    if (std::optional<std::string> text = modelEditText(key, 0)) return *std::move(text);
    return detail::cellText(model_, key, 0);
}

}  // namespace wb
