#pragma once
// What property_grid.cpp, property_editors.cpp and property_arrays.cpp share: dispatch scopes,
// the value alternatives of the types, error texts, the built-in editor table and the grid's
// build nodes.

#include <cstddef>
#include <cstdint>
#include <any>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "own_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/undo.hpp"

namespace wb::detail {

// The built-in editors by key (shared by every grid; they hold no state). property_editors.cpp.
using PropertyEditorTable = std::map<std::string, std::shared_ptr<const PropertyEditorFactory>, std::less<>>;
const PropertyEditorTable& builtinPropertyEditors();
// False when a built-in editor no longer fits its row's meta or value (enum or flags items,
// a vector's component count, a string's suggestions appearing or going) and is not in a session:
// the grid builds it again. True for every other editor.
bool propertyEditorFits(Widget& editor, const PropertyEditorContext& ctx);
// Shows or hides a "path" editor's browse button (no-op for other editors).
void propertyEditorFileSystemChanged(Widget& editor, bool hasFileSystem);
// Makes a "text" editor read-only or editable with its row (no-op for other editors). Runs no
// user code.
void propertyEditorReadOnlyChanged(Widget& editor, bool readOnly);
// Whether a built-in editor's session runs, or it holds text typed and not applied yet.
bool propertyEditorPending(const Widget& editor);
// Words a built-in editor's own text again (the flags Button's "(none)"). Runs no user code.
void propertyEditorStringsChanged(Widget& editor);

// What an element grip's drag carries under kPropertyElementFormat: the grid (an identity only,
// never dereferenced), the array's path and the element's index.
struct PropertyElementDrag {
    const PropertyGrid* grid = nullptr;
    std::vector<std::string> array;
    std::size_t index = 0;
};

// A dispatch scope for an entry point that may run user code, so a removal it asks for waits
// until the entry point returned.
struct PropertyScope {
    std::optional<Context::DispatchGuard> guard;
    explicit PropertyScope(const Widget& w) {
        if (Context* c = w.context()) guard.emplace(*c);
    }
};

// One committed edit as an undo entry (see PropertyGrid "Undo"). Its first redo() (run by
// UndoStack::push) does nothing: the edit is applied. Later ones and undo() end an open edit of
// the grid, write every object, then refresh the grid when it still shows the property (a weak
// token: the grid may be gone).
class PropertyUndoCommand final : public UndoCommand {
public:
    // A value edit: each object's value before and after (monostate in either: not written).
    PropertyUndoCommand(PropertyGrid& grid, PropertyEdit edit, std::shared_ptr<const PropertyDesc> desc,
                        std::vector<PropertyValue> before, std::vector<PropertyValue> after);
    // A structural edit `op`: each object's save() snapshots before and after (after empty: the
    // first undo saves them, for an edit whose operation removed the grid).
    PropertyUndoCommand(PropertyGrid& grid, PropertyEdit edit, std::shared_ptr<const PropertyArray> array,
                        PropertyGrid::Structural op, std::vector<std::any> before, std::vector<std::any> after);
    void redo() override;
    void undo() override;
    std::string label() const override { return edit_.label; }

private:
    void write(bool undo);

    PropertyGrid* grid_;
    std::shared_ptr<bool> gridAlive_;
    PropertyEdit edit_;
    std::shared_ptr<const PropertyDesc> desc_;
    std::vector<PropertyValue> before_, after_;
    std::shared_ptr<const PropertyArray> array_;
    std::vector<std::any> snapsBefore_, snapsAfter_;  // after: empty until the first undo takes it
    PropertyGrid::Structural op_{};
    // The set shown when the entry was made: the stored expansion follows only its elements.
    std::weak_ptr<const PropertySet> set_;
    bool fresh_ = true;
};

// The PropertyValue alternative a type's values use (npos: none).
inline std::size_t propertyValueIndex(PropertyType t) {
    switch (t) {
    case PropertyType::Bool: return 1;
    case PropertyType::Int:
    case PropertyType::Enum:
    case PropertyType::Flags: return 2;
    case PropertyType::Float: return 3;
    case PropertyType::String:
    case PropertyType::Path: return 4;
    case PropertyType::Color: return 5;
    case PropertyType::Vector: return 6;
    case PropertyType::Custom: return 7;
    case PropertyType::Object:
    case PropertyType::Array: return std::variant_npos;
    }
    return std::variant_npos;
}

// Object and Array: rows with children.
inline bool propertyBranchType(PropertyType t) { return t == PropertyType::Object || t == PropertyType::Array; }

// An exception as a row's error.
inline PropertyError propertyError(const std::exception_ptr& e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception& x) {
        return {StringId::PropertyErrorMessage, x.what()};
    } catch (...) {
        return {StringId::PropertyErrorUnknown};
    }
}
// "Error: <what>".
inline std::string propertyErrorText(const PropertyError& e, const Strings& strings) {
    return strings.format(e.text, {{"message", e.what}});
}

// The name of an edit of the property that the app calls `label` ("Edit Rotation"). The undo entry
// keeps it, also when the language changes.
inline std::string propertyEditLabel(const Widget& w, StringId id, const std::string& label) {
    return stringsOf(w).format(id, {{"property", label}});
}

// An array element's descriptor. One without a label gets the library's.
struct PropertyElementDesc : PropertyDesc {
    PropertyElementDesc(PropertyDesc d, std::size_t i)
        : PropertyDesc(std::move(d)), index(i), ownLabel(label.empty()) {}
    void refreshLabel(const Strings& strings) {
        if (ownLabel) label = strings.format(StringId::PropertyElement, {{"index", std::to_string(index)}});
    }
    std::size_t index;
    bool ownLabel;
};

}  // namespace wb::detail

namespace wb {

// One entry of what the grid shows, in order: a row, a category header or an array's footer.
struct PropertyGrid::Node {
    enum class Footer : std::uint8_t { No, Differ, More };
    Path path;  // a row's path; a footer's array path
    std::shared_ptr<const PropertyDesc> desc;  // null for a category header or a footer
    std::size_t depth = 0;
    std::string category;  // a header's name
    Footer footer = Footer::No;
    bool shownExpanded = false;
    // Object rows: the children read for it (when expanded or searched).
    std::shared_ptr<const std::vector<PropertyDesc>> kids;
    // Array rows: each object's size and the elements read, when expanded or searched.
    std::vector<std::size_t> sizes;
    std::vector<std::shared_ptr<detail::PropertyElementDesc>> elems;
    bool sizesFresh = false;  // `sizes` were read by this build
    bool kidsRead = false;
    std::optional<detail::PropertyError> kidsError;
    // An array element's index.
    std::optional<std::size_t> element;
};

// The grid's own commit or push: stack changes meanwhile are not history moves.
struct PropertyGrid::HistoryQuiet {
    explicit HistoryQuiet(PropertyGrid& g) : grid(g), alive(g.alive_) { ++g.undoQuiet_; }
    HistoryQuiet(const HistoryQuiet&) = delete;
    HistoryQuiet& operator=(const HistoryQuiet&) = delete;
    ~HistoryQuiet() {
        if (*alive) --grid.undoQuiet_;
    }
    PropertyGrid& grid;
    std::shared_ptr<bool> alive;
};

}  // namespace wb
