#pragma once
// Editing a ListModel's cells in place, for the views whose keys are its row indices (not
// installed). Each call holds the model: a handler it runs may replace the view's. The caller
// has checked that the view is not behind the model (ItemView::behindModel).
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "widgetbox/item_model.hpp"

namespace wb::detail {

// The refusal of an item that cannot be edited, or that a model refuses with an empty message.
// The view takes this exact text for the library's own and shows StringId::ItemNotEditable.
inline constexpr const char* kNotEditable = "This item cannot be edited.";

inline bool canEditCell(std::shared_ptr<ListModel> model, ItemKey row, std::size_t column) {
    return model && row < model->rowCount() && model->enabled(static_cast<std::size_t>(row)) &&
           model->canEdit(static_cast<std::size_t>(row), column);
}

// ListModel::enabled for a key that has a row. It does not ask for the row count: a view binds its rows with it.
inline bool rowEnabled(std::shared_ptr<ListModel> model, ItemKey row) {
    return !model || model->enabled(static_cast<std::size_t>(row));
}

inline std::optional<std::string> commitCell(std::shared_ptr<ListModel> model, ItemKey row, std::size_t column,
                                             std::string text) {
    if (!model || row >= model->rowCount()) return kNotEditable;
    return model->commitEdit(static_cast<std::size_t>(row), column, std::move(text));
}

inline std::string cellText(std::shared_ptr<ListModel> model, ItemKey row, std::size_t column) {
    return model && row < model->rowCount() ? model->text(static_cast<std::size_t>(row), column) : std::string();
}

// The cell's ListModel::editText.
inline std::optional<std::string> cellEditText(std::shared_ptr<ListModel> model, ItemKey row, std::size_t column) {
    if (!model || row >= model->rowCount()) return std::nullopt;
    return model->editText(static_cast<std::size_t>(row), column);
}

}  // namespace wb::detail
