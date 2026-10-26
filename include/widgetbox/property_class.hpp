#pragma once

// PropertyClass<T>: an optional helper that describes a C++ type by hand, member by member, and
// binds objects of it as a PropertySet, so a host gets a PropertyGrid for its own structs without
// writing a getter and a setter per field. It is not reflection: every property is registered.
//
//     PropertyClass<Light> light;
//     light.field("intensity", &Light::intensity).field("color", &Light::color);
//     PropertyClass<Obj> obj;
//     obj.field("name", &Obj::name)
//         .field("layer", &Obj::layer, layerMeta)     // an enumeration with meta.enumItems: Enum
//         .object("light", &Obj::light, light)        // a nested struct
//         .array("tags", &Obj::tags)                  // a std::vector of a field type
//         .array("lights", &Obj::lights, light);      // a std::vector of a registered type
//     grid.setProperties(obj.bind({&a, &b}));
//
// The functions of a bound set hold the object pointers: the objects must outlive the set (and
// every PropertyGrid or undo entry using it). The set does not refer to the PropertyClass, which
// may be destroyed after bind().

#include <algorithm>
#include <any>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/property.hpp"

namespace wb {

namespace property_class_detail {

template <class M>
inline constexpr bool unmapped = false;

// The property type of a member type, in this order: bool Bool; Color and ColorF Color; Vec2 a
// Vector of 2; std::string String; enumerations Enum when meta.enumItems is given, else Int;
// other integral types Int; floating point Float.
template <class M>
PropertyType typeOf(const PropertyMeta& meta) {
    if constexpr (std::is_same_v<M, bool>) {
        return PropertyType::Bool;
    } else if constexpr (std::is_same_v<M, Color> || std::is_same_v<M, ColorF>) {
        return PropertyType::Color;
    } else if constexpr (std::is_same_v<M, Vec2>) {
        return PropertyType::Vector;
    } else if constexpr (std::is_same_v<M, std::string>) {
        return PropertyType::String;
    } else if constexpr (std::is_enum_v<M>) {
        return meta.enumItems.empty() ? PropertyType::Int : PropertyType::Enum;
    } else if constexpr (std::is_integral_v<M>) {
        return PropertyType::Int;
    } else if constexpr (std::is_floating_point_v<M>) {
        return PropertyType::Float;
    } else {
        static_assert(unmapped<M>,
                      "PropertyClass: this member type has no property type; declare it with "
                      "PropertyClass::property() and a getter and setter of your own");
        return PropertyType::Custom;
    }
}

template <class M>
PropertyValue toValue(const M& m) {
    if constexpr (std::is_same_v<M, bool>) {
        return m;
    } else if constexpr (std::is_same_v<M, Color>) {
        return ColorF::from(m);
    } else if constexpr (std::is_same_v<M, ColorF>) {
        return m;
    } else if constexpr (std::is_same_v<M, Vec2>) {
        return PropertyVector{{static_cast<double>(m.x), static_cast<double>(m.y), 0, 0}, 2};
    } else if constexpr (std::is_same_v<M, std::string>) {
        return m;
    } else if constexpr (std::is_enum_v<M> || std::is_integral_v<M>) {
        return static_cast<std::int64_t>(m);
    } else {
        return static_cast<double>(m);
    }
}

// An integer of type I nearest to v (an unsigned 64-bit type takes v's bits when v >= 0).
template <class I>
I saturate(std::int64_t v) {
    using L = std::numeric_limits<I>;
    if constexpr (std::is_unsigned_v<I>) {
        if (v < 0) return L::min();
    } else if constexpr (sizeof(I) < sizeof(std::int64_t)) {
        if (v < static_cast<std::int64_t>(L::min())) return L::min();
    }
    if constexpr (sizeof(I) < sizeof(std::int64_t)) {
        if (v > static_cast<std::int64_t>(L::max())) return L::max();
    }
    return static_cast<I>(v);
}

// Writes the value (its type's alternative; another throws std::bad_variant_access) into m.
// Integers saturate at the member type's range; Color rounds (ColorF::toColor).
template <class M>
void fromValue(M& m, const PropertyValue& v) {
    if constexpr (std::is_same_v<M, bool>) {
        m = std::get<bool>(v);
    } else if constexpr (std::is_same_v<M, Color>) {
        m = std::get<ColorF>(v).toColor();
    } else if constexpr (std::is_same_v<M, ColorF>) {
        m = std::get<ColorF>(v);
    } else if constexpr (std::is_same_v<M, Vec2>) {
        const auto& p = std::get<PropertyVector>(v);
        m = Vec2{static_cast<float>(p.v[0]), static_cast<float>(p.v[1])};
    } else if constexpr (std::is_same_v<M, std::string>) {
        m = std::get<std::string>(v);
    } else if constexpr (std::is_enum_v<M>) {
        m = static_cast<M>(saturate<std::underlying_type_t<M>>(std::get<std::int64_t>(v)));
    } else if constexpr (std::is_integral_v<M>) {
        m = saturate<M>(std::get<std::int64_t>(v));
    } else {
        m = static_cast<M>(std::get<double>(v));
    }
}

inline void checkIndex(std::size_t index, std::size_t limit) {
    if (index >= limit) throw std::out_of_range("PropertyClass: element index out of range");
}

}  // namespace property_class_detail

template <class T>
class PropertyClass {
    static_assert(std::is_class_v<T>, "PropertyClass describes a class type");

public:
    // A data member of a mapped type (see below). `meta` and `label` as in PropertyDesc; an
    // empty label is nicifyPropertyName(id). Member types and their properties:
    // - bool: Bool; integral types: Int (written back saturated to the member's range);
    //   floating point: Float; std::string: String;
    // - Color and ColorF: Color (a Color reads ColorF::from and writes ColorF::toColor);
    // - Vec2: a Vector of 2;
    // - enumerations: Enum when meta.enumItems is given, else Int (values through std::int64_t).
    // Any other type fails to compile: declare it with property(). So do Path and Flags.
    template <class M>
    PropertyClass& field(std::string id, M T::*member, PropertyMeta meta = {}, std::string label = {}) {
        const PropertyType type = property_class_detail::typeOf<M>(meta);
        add(std::move(id), type, std::move(meta), std::move(label), [member](PropertyDesc& d, const Access& at) {
            d.get = [at, member](std::size_t o) { return property_class_detail::toValue<M>(at(o).*member); };
            d.set = [at, member](std::size_t o, const PropertyValue& v) {
                property_class_detail::fromValue<M>(at(o).*member, v);
            };
        });
        return *this;
    }

    // Anything else (a type of the host's, a computed value, Path, Flags, Custom): the value is
    // read and written by `get` and `set`, which follow PropertyValue's rules for `type`. An
    // empty `set` makes the property read-only.
    PropertyClass& property(std::string id, PropertyType type, std::function<PropertyValue(const T&)> get,
                            std::function<void(T&, const PropertyValue&)> set, PropertyMeta meta = {},
                            std::string label = {}) {
        add(std::move(id), type, std::move(meta), std::move(label),
            [get = std::move(get), set = std::move(set)](PropertyDesc& d, const Access& at) {
                if (get) d.get = [at, get](std::size_t o) { return get(at(o)); };
                if (set) d.set = [at, set](std::size_t o, const PropertyValue& v) { set(at(o), v); };
            });
        return *this;
    }

    // A nested struct described by `cls` (copied): an Object property with cls's properties as
    // its children.
    template <class S>
        requires std::is_class_v<S>
    PropertyClass& object(std::string id, S T::*member, const PropertyClass<S>& cls, PropertyMeta meta = {},
                          std::string label = {}) {
        auto nested = std::make_shared<const PropertyClass<S>>(cls);
        add(std::move(id), PropertyType::Object, std::move(meta), std::move(label),
            [member, nested](PropertyDesc& d, const Access& at) {
                typename PropertyClass<S>::Access sub = [at, member](std::size_t o) -> S& { return at(o).*member; };
                d.children = [nested, sub] { return nested->describe(sub); };
            });
        return *this;
    }

    // A std::vector of a field type: an Array whose elements are mapped as field() maps E and take
    // this meta (range, enum items, read-only, ...; the elements are labelled by the grid).
    // Insert adds a value-initialised E, Remove erases, Move rotates (PropertyArray::move);
    // save and restore copy the vector, so structural edits can be undone.
    template <class E>
    PropertyClass& array(std::string id, std::vector<E> T::*member, PropertyMeta meta = {}, std::string label = {}) {
        const PropertyType elementType = property_class_detail::typeOf<E>(meta);
        PropertyMeta elementMeta = meta;
        elementMeta.category.clear();
        add(std::move(id), PropertyType::Array, std::move(meta), std::move(label),
            [member, elementType, elementMeta = std::move(elementMeta)](PropertyDesc& d, const Access& at) {
                auto a = arrayOps<E>(at, member);
                a->element = [at, member, elementType, elementMeta](std::size_t i) {
                    PropertyDesc e;
                    e.type = elementType;
                    e.meta = elementMeta;
                    e.get = [at, member, i](std::size_t o) {
                        const std::vector<E>& v = at(o).*member;
                        return property_class_detail::toValue<E>(v.at(i));
                    };
                    e.set = [at, member, i](std::size_t o, const PropertyValue& x) {
                        E value{};
                        property_class_detail::fromValue<E>(value, x);
                        (at(o).*member).at(i) = std::move(value);
                    };
                    return e;
                };
                d.array = std::move(a);
            });
        return *this;
    }

    // A std::vector of a type described by `cls` (copied): an Array of Object elements whose
    // children are cls's properties. The operations are as for a vector of a field type. (The
    // constraint keeps array(id, member, {.category = ...}) on a vector of a non-class type from
    // instantiating PropertyClass<E>.)
    template <class E>
        requires std::is_class_v<E>
    PropertyClass& array(std::string id, std::vector<E> T::*member, const PropertyClass<E>& cls,
                         PropertyMeta meta = {}, std::string label = {}) {
        auto nested = std::make_shared<const PropertyClass<E>>(cls);
        add(std::move(id), PropertyType::Array, std::move(meta), std::move(label),
            [member, nested](PropertyDesc& d, const Access& at) {
                auto a = arrayOps<E>(at, member);
                a->element = [at, member, nested](std::size_t i) {
                    PropertyDesc e;
                    e.type = PropertyType::Object;
                    typename PropertyClass<E>::Access sub = [at, member, i](std::size_t o) -> E& {
                        return (at(o).*member).at(i);
                    };
                    e.children = [nested, sub] { return nested->describe(sub); };
                    return e;
                };
                d.array = std::move(a);
            });
        return *this;
    }

    // Sets the editor key (PropertyDesc::editor) of the property added last. Throws
    // std::logic_error when none was added.
    PropertyClass& editor(std::string key) {
        if (entries_.empty()) throw std::logic_error("PropertyClass::editor: no property was added");
        entries_.back().desc.editor = std::move(key);
        return *this;
    }

    // The properties of `objects` (none may be null; throws std::invalid_argument). The set's
    // functions hold the pointers: the objects must outlive it.
    PropertySet bind(std::vector<T*> objects) const {
        for (const T* o : objects)
            if (!o) throw std::invalid_argument("PropertyClass::bind: a null object");
        PropertySet s;
        s.objects = objects.size();
        auto held = std::make_shared<const std::vector<T*>>(std::move(objects));
        s.properties = describe([held](std::size_t o) -> T& { return *held->at(o); });
        return s;
    }

private:
    template <class>
    friend class PropertyClass;

    // The object of a selection index.
    using Access = std::function<T&(std::size_t object)>;
    using Binder = std::function<void(PropertyDesc&, const Access&)>;

    struct Entry {
        PropertyDesc desc;  // id, label, type, editor and meta
        Binder bind;        // fills in get, set, children or array
    };
    std::vector<Entry> entries_;

    void add(std::string id, PropertyType type, PropertyMeta meta, std::string label, Binder bind) {
        PropertyDesc d;
        d.label = label.empty() ? nicifyPropertyName(id) : std::move(label);
        d.id = std::move(id);
        d.type = type;
        d.meta = std::move(meta);
        entries_.push_back(Entry{std::move(d), std::move(bind)});
    }

    std::vector<PropertyDesc> describe(const Access& at) const {
        std::vector<PropertyDesc> out;
        out.reserve(entries_.size());
        for (const Entry& e : entries_) {
            PropertyDesc d = e.desc;
            e.bind(d, at);
            out.push_back(std::move(d));
        }
        return out;
    }

    // size, insert, remove, move, save and restore over the vector `member` of each object.
    template <class E>
    static std::shared_ptr<PropertyArray> arrayOps(const Access& at, std::vector<E> T::*member) {
        using property_class_detail::checkIndex;
        auto a = std::make_shared<PropertyArray>();
        a->size = [at, member](std::size_t o) { return (at(o).*member).size(); };
        a->insert = [at, member](std::size_t o, std::size_t i) {
            auto& v = at(o).*member;
            checkIndex(i, v.size() + 1);
            v.insert(v.begin() + static_cast<std::ptrdiff_t>(i), E{});
        };
        a->remove = [at, member](std::size_t o, std::size_t i) {
            auto& v = at(o).*member;
            checkIndex(i, v.size());
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
        };
        a->move = [at, member](std::size_t o, std::size_t from, std::size_t to) {
            auto& v = at(o).*member;
            checkIndex(from, v.size());
            checkIndex(to, v.size());
            const auto f = v.begin() + static_cast<std::ptrdiff_t>(from);
            const auto t = v.begin() + static_cast<std::ptrdiff_t>(to);
            if (from < to) std::rotate(f, f + 1, t + 1);
            else if (to < from) std::rotate(t, f, f + 1);
        };
        a->save = [at, member](std::size_t o) { return std::any(at(o).*member); };
        a->restore = [at, member](std::size_t o, const std::any& x) {
            at(o).*member = std::any_cast<const std::vector<E>&>(x);
        };
        return a;
    }
};

}  // namespace wb
