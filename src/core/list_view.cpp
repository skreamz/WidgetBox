// ListView: an ItemView over a ListModel.
#include "widgetbox/list_view.hpp"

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
        inserted_ = model_->rowsInserted.connect([this](std::size_t f, std::size_t n) { itemsInserted(f, n); });
        removed_ = model_->rowsRemoved.connect([this](std::size_t f, std::size_t n) { itemsRemoved(f, n); });
        moved_ = model_->rowsMoved.connect(
            [this](std::size_t f, std::size_t n, std::size_t to) { itemsMoved(f, n, to); });
        changed_ = model_->rowsChanged.connect([this](std::size_t f, std::size_t n) { itemsChanged(f, n); });
        reset_ = model_->reset.connect([this] { itemsReset(model_ ? model_->rowCount() : 0); });
    }
    itemsReset(model_ ? model_->rowCount() : 0);
    return *this;
}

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
    item.setText(m->text(index, 0));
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

bool ListView::canEditItem(ItemKey key, std::size_t column) const {
    const std::shared_ptr<ListModel> m = model_;
    return m && column == 0 && key < m->rowCount() && m->canEdit(static_cast<std::size_t>(key), 0);
}

std::optional<std::string> ListView::commitItemEdit(ItemKey key, std::size_t column, std::string text) {
    const std::shared_ptr<ListModel> m = model_;  // held: a handler it runs may replace the model
    if (!m || column != 0 || key >= m->rowCount()) return ItemView::commitItemEdit(key, column, std::move(text));
    return m->commitEdit(static_cast<std::size_t>(key), 0, std::move(text));
}

std::string ListView::editText(ItemKey key, std::size_t column) const {
    const std::shared_ptr<ListModel> m = model_;
    return m && column == 0 && key < m->rowCount() ? m->text(static_cast<std::size_t>(key), 0) : std::string();
}

}  // namespace wb
