#include <memory>
#include <string>
#include <vector>

#include <widgetbox/drag_drop.hpp>
#include <widgetbox/item_model.hpp>

#include "core/panels.hpp"

namespace scene_editor {

namespace {

constexpr NodeType kTypes[] = {NodeType::Panel,    NodeType::Label,       NodeType::Button,    NodeType::Checkbox,
                               NodeType::Slider,   NodeType::ProgressBar, NodeType::TextField, NodeType::Image};

}  // namespace

Palette::Palette(Editor& editor, wb::DockPanel& panel) : editor_(editor) {
    auto& body = panel.add<wb::Column>();
    body.setSpacing(4).setPadding({6, 6, 6, 6});
    body.layout().stretch = 1;
    body.add<wb::Label>("Drag onto the canvas, or double-click to add to the selected panel")
        .setWrap(true)
        .setTag("muted");

    std::vector<std::string> names;
    for (NodeType t : kTypes) names.emplace_back(typeName(t));
    list_ = &body.add<wb::ListView>();
    list_->setModel(std::make_shared<wb::StringListModel>(std::move(names)));
    list_->setAccessibleName("Palette");
    list_->setDragEnabled(true);
    list_->layout().stretch = 1;
    // A drag carries the type's name; the canvas copies it into the scene.
    list_->onDragStarting([](const std::vector<wb::ItemKey>& keys, wb::DragData& data, wb::DragOptions& options) {
        if (keys.empty() || keys.front() >= std::size(kTypes)) return;
        const std::string name(typeName(kTypes[keys.front()]));
        data.setText(std::string(kNodeTypeFormat), name);
        options.allowed = static_cast<std::uint8_t>(wb::DropAction::Copy);
        options.label = "Add " + name;
    });
    list_->onActivated([this](wb::ItemKey key) {
        if (key < std::size(kTypes)) editor_.addNode(kTypes[key]);
    });
}

void Palette::acceptDrops(SceneView& view) {
    auto typeOf = [&view](const wb::DragEvent& e) -> std::optional<NodeType> {
        if (view.play()) return std::nullopt;
        const auto name = e.data.text(kNodeTypeFormat);
        return name ? parseType(*name) : std::nullopt;
    };
    view.setDropHandler({
        .over = [typeOf](const wb::DragEvent& e) { return typeOf(e) ? wb::DropAction::Copy : wb::DropAction::Ignore; },
        .leave = {},
        .drop =
            [this, &view, typeOf](const wb::DragEvent& e, wb::DropAction) {
                const auto type = typeOf(e);
                if (!type) return false;
                return editor_.addNodeAt(*type, view.viewToDesign(e.pos)) != 0;
            },
    });
}

void Palette::setEnabled(bool on) { list_->setEnabled(on); }

}  // namespace scene_editor
