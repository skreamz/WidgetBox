#pragma once

/// @file
/// The property model a PropertyGrid shows: descriptors with getters and setters over the objects
/// of a selection, their values and metadata, and the values' text forms (Copy and Paste).
/// WidgetBox owns no reflection system: the host describes its types by hand (or through
/// PropertyClass<T>, property_class.hpp).

#include <any>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/file_system.hpp"  // FileFilter, FileDialogMode

namespace wb {

/// @addtogroup editor
/// @{

struct DragEvent;
struct PropertyEditorFactory;  // property_grid.hpp

enum class PropertyType { Bool, Int, Float, String, Enum, Flags, Color, Vector, Path, Object, Array, Custom };

/// A vector of 2 to 4 components: v[0] .. v[size - 1] are used.
struct PropertyVector {
    std::array<double, 4> v{};
    std::uint8_t size = 0;
};

/// The value of a Custom property: anything the host's editor understands.
struct PropertyCustom {
    std::any value;
};

/// A property's value. Each type has one alternative: Bool bool; Int, Enum and Flags std::int64_t;
/// Float double; String and Path std::string; Color ColorF; Vector PropertyVector; Custom
/// PropertyCustom; Object and Array have none (std::monostate). A getter answering another
/// alternative shows as an error in its row; a setter is only ever passed its type's alternative.
///
/// Literals pick the intended alternative: `PropertyValue v = 5;` is an Int, `= 2.5f` a Float,
/// `= "x"` a String, `= true` a Bool. A std::size_t (or any unsigned 64-bit integer) and a
/// std::string_view do not convert, and fail to compile: cast to std::int64_t, or build a
/// std::string. A Custom value is built as PropertyCustom{std::any(x)}.
using PropertyValue =
    std::variant<std::monostate, bool, std::int64_t, double, std::string, ColorF, PropertyVector, PropertyCustom>;

/// A named value of an Enum, or a bit (or several) of Flags.
struct EnumItem {
    std::string name;
    std::int64_t value = 0;
};

/// What a property's editor needs beyond its type. Every field is optional.
struct PropertyMeta {
    std::string category{};  ///< the category header the row is listed under (empty: none)
    std::string tooltip{};
    bool readOnly = false;  ///< also read-only: a property without a setter

    /// Int and Float.
    double minimum = -std::numeric_limits<double>::infinity();
    double maximum = std::numeric_limits<double>::infinity();
    double step = 0;       ///< 0: none (NumberField::setStep)
    double dragSpeed = 0;  ///< 0: NumberField's rule (NumberField::setDragSpeed)
    int decimals = 3;      ///< Float only; an Int field shows none

    /// Enum: the items; Flags: the bits, by name.
    std::vector<EnumItem> enumItems{};
    /// String: offered in a ComboBox when not empty.
    std::vector<std::string> suggestions{};
    /// Path: the file dialog's filters and mode.
    std::vector<FileFilter> fileFilters{};
    FileDialogMode pathMode = FileDialogMode::Open;
    /// Color: whether alpha is edited, and whether components may exceed 1.
    bool alpha = true;
    bool hdr = false;
    /// Vector: the prefix of each component's field.
    std::array<std::string, 4> componentLabels{"X", "Y", "Z", "W"};

    /// When set, the row menu offers "Reset to Default", which applies this value.
    std::optional<PropertyValue> defaultValue{};
    /// Custom: whether two values are equal. Without it values never compare equal, so several
    /// objects always show as mixed.
    std::function<bool(const std::any&, const std::any&)> equals{};
    /// The field accepts a drag it answers a value for (nullopt: refused); a drop applies that
    /// value to every object.
    std::function<std::optional<PropertyValue>(const DragEvent&)> acceptDrop{};
    /// Asked before a value an edit proposes is set: an answer that is not empty refuses it (its
    /// text says why), nullopt or an empty text accepts it. A refused value is set on no object;
    /// the editor shows the refusal (PropertyGrid, "Refusing an edit") and the edit stays open to
    /// correct or cancel. Asked once per value, not once per object (values propertyValuesEqual
    /// counts equal are one value); only ever passed the type's alternative.
    std::function<std::optional<std::string>(const PropertyValue&)> validate{};
};

struct PropertyArray;

/// One property of the objects of a selection. Getters and setters take the object's index in
/// the selection (0 .. PropertySet::objects - 1).
struct PropertyDesc {
    std::string id;           ///< unique among its siblings: the segment of the property's path
    std::string label{};      ///< empty: nicifyPropertyName(id)
    PropertyType type = PropertyType::Float;
    std::string editor{};     ///< an editor key (PropertyGrid::setEditor); empty: the type's own
    PropertyMeta meta{};
    std::function<PropertyValue(std::size_t object)> get{};
    std::function<void(std::size_t object, const PropertyValue&)> set{};  ///< empty: read-only
    /// Object: the children, one list for every object (their getters take the object index).
    std::function<std::vector<PropertyDesc>()> children{};
    /// Array: its elements.
    std::shared_ptr<const PropertyArray> array{};
    /// This property's own editor (PropertyGrid): when set (with a create), it is used in place
    /// of `editor`'s key and of the type's editor. The grid keeps a row's editor across
    /// setProperties while the row's factory is the same object, so share one factory between the
    /// descriptors that use it rather than making one per setProperties.
    std::shared_ptr<const PropertyEditorFactory> editorFactory{};
};

/// The elements of an Array property, per object.
struct PropertyArray {
    /// The number of elements of an object's array.
    std::function<std::size_t(std::size_t object)> size{};
    /// The descriptor of element `index`; its getter and setter take the object. Its id is
    /// replaced by the decimal index.
    std::function<PropertyDesc(std::size_t index)> element{};
    /// Optional structural operations; empty: not offered.
    /// insert: a default element at `index` (index == size appends).
    std::function<void(std::size_t object, std::size_t index)> insert{};
    std::function<void(std::size_t object, std::size_t index)> remove{};
    /// move: takes the element out of `from` so that it ends at index `to`; the elements between
    /// shift by one toward `from` (std::rotate). So move(o, 2, 0) turns [a, b, c] into [c, a, b],
    /// and move(o, 0, 1) swaps the first two. A drop between elements at insertion index i
    /// (0 .. size) moves to `to = i > from ? i - 1 : i`.
    std::function<void(std::size_t object, std::size_t from, std::size_t to)> move{};
    /// Whole-array snapshots, so structural edits can be undone. Both or neither.
    std::function<std::any(std::size_t object)> save{};
    std::function<void(std::size_t object, const std::any&)> restore{};
};

/// One edit transaction: a value edit (one gesture) or a structural edit of an array.
struct PropertyEdit {
    enum class Kind { Value, Insert, Remove, Move };
    Kind kind = Kind::Value;
    std::vector<std::string> path{};  ///< the property's ids from the top level down
    std::string label{};              ///< "Edit Rotation", "Add Tags Element", "Paste Rotation", ...
};

/// What a PropertyGrid shows: the properties of `objects` objects. With 0 objects the rows are
/// read-only with empty values.
struct PropertySet {
    std::size_t objects = 0;
    std::vector<PropertyDesc> properties{};
    /// Called when an edit begins, and when it ends (committed, or cancelled after the values
    /// were restored).
    std::function<void(const PropertyEdit&)> beginEdit{};
    std::function<void(const PropertyEdit&, bool committed)> endEdit{};
};

/// A label from an identifier: a leading `"m_"` is dropped, words split at `'_'` and spaces,
/// between a lower case letter and an upper case one, between a letter and a digit, and before a
/// capital that starts a lower case word when an upper case letter or a digit precedes it; then
/// each word is capitalised (ASCII letters only; other bytes stay inside their word). "castShadows"
/// and `"m_cast_shadows"` give "Cast Shadows", "HDRColor" "HDR Color", "position2D" "Position 2D",
/// "vec3Length" "Vec 3 Length", "x1y2" "X 1y 2". An id with no word (`"m_"`, `"_"`) is returned as
/// is.
std::string nicifyPropertyName(std::string_view id);

/// The text form of a value (Copy):
/// - Bool "true" / "false"; Int a decimal integer; Float formatDecimal(v, 9) (fewer decimals for
///   large values; "nan", "inf", "-inf" for the non-finite values); String and Path the text
///   itself;
/// - Enum the item's name, or the number when no item has the value;
/// - Flags the names of the set items joined by '|' ("Static|Occluder"), bits no item names as one
///   number after them, "0" for none;
/// - Color "#RRGGBBAA" ("#RRGGBB" without meta.alpha); with meta.hdr "(r, g, b, a)" ("(r, g, b)"
///   without alpha) with 4 decimals each;
/// - Vector "(x, y, z)" with up to 6 decimals each, trailing zeros trimmed.
/// Object, Array and Custom have no text form, nor has a value of another alternative than the
/// type's: the text is empty.
std::string propertyValueToText(const PropertyDesc& d, const PropertyValue& v);

/// The value of a text form (Paste), nullopt for text of another form.
/// Surrounding spaces, tabs and line ends are ignored, except for String and Path, whose value is
/// the text as given. Every text form Copy writes is read back to the same value.
/// - Bool "true" or "false"; Int an optional sign and decimal digits, exactly, within the range of
///   std::int64_t ("1.5", "1,000" and "1e3" are refused); Float a decimal number (a ',' is also a
///   decimal point), or "nan", "inf", "-inf" in any case;
/// - Enum an item's name or value (a number no item has is refused); Flags names or integers (as
///   Int reads them) joined by '|' (any bits), or "0";
/// - Color: any hex form parseHexColor reads; with meta.hdr also "(r, g, b)" or "(r, g, b, a)"
///   with r, g, b >= 0 and a in [0, 1]. Without meta.alpha the alpha is 1;
/// - Vector "(x, y)" to "(x, y, z, w)", the parentheses optional: decimal numbers separated by
///   commas. The count comes from the text: the grid's Paste refuses a count that differs from
///   the row's current value.
/// Object, Array and Custom refuse every text.
std::optional<PropertyValue> propertyValueFromText(const PropertyDesc& d, std::string_view text);

/// Whether two values of d are the same: the same alternative and equal values, where doubles,
/// colour channels and vector components are also equal when both are NaN, and Custom values are
/// equal only when d.meta.equals says so.
bool propertyValuesEqual(const PropertyDesc& d, const PropertyValue& a, const PropertyValue& b);

/// @}

}  // namespace wb
