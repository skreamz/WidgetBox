// PropertyClass<T> (include/widgetbox/property_class.hpp): C++ types registered by hand, bound to
// objects as a PropertySet.
#include <doctest/doctest.h>

#include <any>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/property_class.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/undo.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PropertyDesc;
using wb::PropertyMeta;
using wb::PropertyType;
using wb::PropertyValue;

enum class Layer { Default, Enemy, Player };

struct Light {
    float intensity = 1;
    wb::ColorF color;
    bool castShadows = true;
};

struct Obj {
    std::string name;
    bool active = true;
    int count = 0;
    float speed = 0;
    Layer layer = Layer::Default;
    wb::Vec2 offset;
    wb::Color tint;
    Light light;
    std::vector<std::string> tags;
    std::vector<Light> lights;
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Body {
    Vec3 position;
    std::uint8_t level = 0;
};

Light lightOf(float intensity) {
    Light l;
    l.intensity = intensity;
    return l;
}

wb::PropertyClass<Light> lightClass() {
    wb::PropertyClass<Light> c;
    c.field("intensity", &Light::intensity).field("color", &Light::color).field("castShadows", &Light::castShadows);
    return c;
}

wb::PropertyClass<Obj> objClass() {
    PropertyMeta layerMeta;
    layerMeta.enumItems = {{"Default", 0}, {"Enemy", 1}, {"Player", 2}};
    wb::PropertyClass<Obj> c;
    c.field("name", &Obj::name)
        .field("active", &Obj::active)
        .field("count", &Obj::count)
        .field("speed", &Obj::speed)
        .field("layer", &Obj::layer, layerMeta)
        .field("offset", &Obj::offset)
        .field("tint", &Obj::tint)
        .object("light", &Obj::light, lightClass())
        .array("tags", &Obj::tags)
        .array("lights", &Obj::lights, lightClass());
    return c;
}

const PropertyDesc& prop(const std::vector<PropertyDesc>& ps, const char* id) {
    for (const auto& p : ps)
        if (p.id == id) return p;
    FAIL("no property " << id);
    return ps.front();
}

}  // namespace

TEST_CASE("fields map to their property types") {
    Obj o;
    const wb::PropertySet s = objClass().bind({&o});
    CHECK(s.objects == 1);
    const auto& ps = s.properties;
    REQUIRE(ps.size() == 10);
    CHECK(prop(ps, "name").type == PropertyType::String);
    CHECK(prop(ps, "active").type == PropertyType::Bool);
    CHECK(prop(ps, "count").type == PropertyType::Int);
    CHECK(prop(ps, "speed").type == PropertyType::Float);
    CHECK(prop(ps, "layer").type == PropertyType::Enum);
    CHECK(prop(ps, "layer").meta.enumItems.size() == 3);
    CHECK(prop(ps, "offset").type == PropertyType::Vector);
    const auto off = std::get<wb::PropertyVector>(prop(ps, "offset").get(0));
    CHECK(off.size == 2);
    CHECK(prop(ps, "tint").type == PropertyType::Color);
    CHECK(prop(ps, "light").type == PropertyType::Object);
    CHECK(prop(ps, "light").children);
    CHECK(prop(ps, "tags").type == PropertyType::Array);
    CHECK(prop(ps, "tags").array != nullptr);
    CHECK(prop(ps, "lights").type == PropertyType::Array);
    // The values travel as their type's alternative.
    CHECK(std::holds_alternative<std::string>(prop(ps, "name").get(0)));
    CHECK(std::holds_alternative<bool>(prop(ps, "active").get(0)));
    CHECK(std::holds_alternative<std::int64_t>(prop(ps, "count").get(0)));
    CHECK(std::holds_alternative<double>(prop(ps, "speed").get(0)));
    CHECK(std::holds_alternative<std::int64_t>(prop(ps, "layer").get(0)));
    CHECK(std::holds_alternative<wb::ColorF>(prop(ps, "tint").get(0)));
    // An enumeration without items is an Int.
    wb::PropertyClass<Obj> plain;
    plain.field("layer", &Obj::layer);
    CHECK(plain.bind({&o}).properties.at(0).type == PropertyType::Int);
}

TEST_CASE("labels default to the nicified id") {
    Obj o;
    const wb::PropertySet s = objClass().bind({&o});
    const auto children = prop(s.properties, "light").children();
    CHECK(prop(children, "castShadows").label == "Cast Shadows");
    CHECK(prop(s.properties, "name").label == "Name");
    wb::PropertyClass<Obj> c;
    c.field("speed", &Obj::speed, {}, "Velocity");
    CHECK(c.bind({&o}).properties.at(0).label == "Velocity");
}

TEST_CASE("getters and setters read and write the members of every bound object") {
    std::vector<Obj> objs(2);
    objs[0].speed = 1;
    objs[1].speed = 2;
    objs[1].name = "b";
    objs[0].layer = Layer::Player;
    objs[1].offset = {3, 4};
    const wb::PropertySet s = objClass().bind({&objs[0], &objs[1]});
    CHECK(s.objects == 2);
    const auto& speed = prop(s.properties, "speed");
    CHECK(std::get<double>(speed.get(0)) == 1);
    CHECK(std::get<double>(speed.get(1)) == 2);
    speed.set(1, 3.5);
    CHECK(objs[0].speed == 1);
    CHECK(objs[1].speed == 3.5f);

    CHECK(std::get<std::string>(prop(s.properties, "name").get(1)) == "b");
    prop(s.properties, "name").set(0, std::string("a"));
    CHECK(objs[0].name == "a");
    prop(s.properties, "active").set(1, false);
    CHECK(objs[0].active);
    CHECK_FALSE(objs[1].active);
    prop(s.properties, "count").set(0, std::int64_t{7});
    CHECK(objs[0].count == 7);
    CHECK(std::get<std::int64_t>(prop(s.properties, "layer").get(0)) == 2);
    prop(s.properties, "layer").set(1, std::int64_t{1});
    CHECK(objs[1].layer == Layer::Enemy);
    const auto off = std::get<wb::PropertyVector>(prop(s.properties, "offset").get(1));
    CHECK(off.v[0] == 3);
    CHECK(off.v[1] == 4);
    prop(s.properties, "offset").set(0, wb::PropertyVector{{5, 6, 0, 0}, 2});
    CHECK(objs[0].offset == wb::Vec2{5, 6});

    // Color members convert: ColorF in, rounded bytes out.
    objs[0].tint = wb::Color{255, 0, 51, 255};
    const auto tint = std::get<wb::ColorF>(prop(s.properties, "tint").get(0));
    CHECK(tint.r == doctest::Approx(1.0));
    CHECK(tint.b == doctest::Approx(0.2));
    prop(s.properties, "tint").set(1, wb::ColorF{0.5f, 0.1f, 1.f, 0.25f});
    CHECK(objs[1].tint == wb::Color{128, 26, 255, 64});
    CHECK(objs[0].tint == wb::Color{255, 0, 51, 255});
}

TEST_CASE("an integer field saturates at its type's range") {
    Body b;
    wb::PropertyClass<Body> c;
    c.field("level", &Body::level);
    const auto s = c.bind({&b});
    s.properties.at(0).set(0, std::int64_t{300});
    CHECK(b.level == 255);
    s.properties.at(0).set(0, std::int64_t{-4});
    CHECK(b.level == 0);
    s.properties.at(0).set(0, std::int64_t{42});
    CHECK(b.level == 42);
}

TEST_CASE("nested objects and arrays of objects bind through their PropertyClass") {
    std::vector<Obj> objs(2);
    objs[0].lights.resize(2);
    objs[1].lights.resize(2);
    objs[1].light.intensity = 4;
    const wb::PropertySet s = objClass().bind({&objs[0], &objs[1]});

    const auto light = prop(s.properties, "light").children();
    REQUIRE(light.size() == 3);
    CHECK(prop(light, "intensity").type == PropertyType::Float);
    CHECK(prop(light, "color").type == PropertyType::Color);
    CHECK(std::get<double>(prop(light, "intensity").get(1)) == 4);
    prop(light, "castShadows").set(0, false);
    CHECK_FALSE(objs[0].light.castShadows);
    CHECK(objs[1].light.castShadows);

    const auto& lights = *prop(s.properties, "lights").array;
    CHECK(lights.size(0) == 2);
    const PropertyDesc e1 = lights.element(1);
    CHECK(e1.type == PropertyType::Object);
    const auto fields = e1.children();
    prop(fields, "intensity").set(0, 2.5);
    CHECK(objs[0].lights[1].intensity == 2.5f);
    CHECK(objs[0].lights[0].intensity == 1);
    CHECK(objs[1].lights[1].intensity == 1);
    prop(fields, "color").set(1, wb::ColorF{0.25f, 0.5f, 0.75f, 1});
    CHECK(objs[1].lights[1].color == wb::ColorF{0.25f, 0.5f, 0.75f, 1});
    // An element past an object's end throws from its getter (the grid shows the message).
    objs[1].lights.resize(1);
    CHECK_THROWS(prop(fields, "intensity").get(1));
}

TEST_CASE("array insert, remove, move, save and restore work on the vectors") {
    Obj o;
    o.tags = {"a", "b", "c"};
    const wb::PropertySet s = objClass().bind({&o});
    const auto& tags = *prop(s.properties, "tags").array;
    REQUIRE(tags.insert);
    REQUIRE(tags.remove);
    REQUIRE(tags.move);
    REQUIRE(tags.save);
    REQUIRE(tags.restore);
    CHECK(tags.size(0) == 3);

    // Elements of a field type: the type mapped, the value of the element.
    const PropertyDesc e2 = tags.element(2);
    CHECK(e2.type == PropertyType::String);
    CHECK(std::get<std::string>(e2.get(0)) == "c");
    e2.set(0, std::string("z"));
    CHECK(o.tags[2] == "z");

    const std::any saved = tags.save(0);
    tags.insert(0, 1);  // a value-initialised element
    CHECK(o.tags == std::vector<std::string>{"a", "", "b", "z"});
    tags.insert(0, 4);  // index == size appends
    CHECK(o.tags == std::vector<std::string>{"a", "", "b", "z", ""});
    tags.remove(0, 1);
    CHECK(o.tags == std::vector<std::string>{"a", "b", "z", ""});
    // move rotates: the element ends at `to`, the ones between shift by one.
    tags.move(0, 2, 0);
    CHECK(o.tags == std::vector<std::string>{"z", "a", "b", ""});
    tags.move(0, 0, 2);
    CHECK(o.tags == std::vector<std::string>{"a", "b", "z", ""});
    tags.move(0, 0, 1);
    CHECK(o.tags == std::vector<std::string>{"b", "a", "z", ""});
    CHECK_THROWS(tags.insert(0, 9));
    CHECK_THROWS(tags.remove(0, 4));
    CHECK_THROWS(tags.move(0, 0, 4));
    tags.restore(0, saved);
    CHECK(o.tags == std::vector<std::string>{"a", "b", "z"});

    // Arrays of objects: insert value-initialises the struct (its default member values).
    o.lights = {lightOf(2), lightOf(3), lightOf(4)};
    const auto& lights = *prop(s.properties, "lights").array;
    const std::any savedLights = lights.save(0);
    lights.insert(0, 0);
    REQUIRE(o.lights.size() == 4);
    CHECK(o.lights[0].intensity == 1);
    CHECK(o.lights[0].castShadows);
    lights.move(0, 3, 1);
    CHECK(o.lights[1].intensity == 4);
    CHECK(o.lights[2].intensity == 2);
    lights.restore(0, savedLights);
    REQUIRE(o.lights.size() == 3);
    CHECK(o.lights[0].intensity == 2);
    CHECK(o.lights[2].intensity == 4);
}

TEST_CASE("arrays of field types pass their meta to the elements") {
    struct Team {
        std::vector<Layer> layers;
        std::vector<bool> flags;
    };
    Team t;
    t.layers = {Layer::Enemy};
    t.flags = {false, true};
    PropertyMeta m;
    m.enumItems = {{"Default", 0}, {"Enemy", 1}, {"Player", 2}};
    m.category = "Lists";
    wb::PropertyClass<Team> c;
    c.array("layers", &Team::layers, m).array("flags", &Team::flags);
    const auto s = c.bind({&t});
    CHECK(s.properties.at(0).meta.category == "Lists");
    const PropertyDesc l0 = s.properties.at(0).array->element(0);
    CHECK(l0.type == PropertyType::Enum);
    CHECK(l0.meta.enumItems.size() == 3);
    CHECK(std::get<std::int64_t>(l0.get(0)) == 1);
    // std::vector<bool> works through its proxy references.
    const PropertyDesc f1 = s.properties.at(1).array->element(1);
    CHECK(f1.type == PropertyType::Bool);
    CHECK(std::get<bool>(f1.get(0)));
    f1.set(0, false);
    CHECK_FALSE(t.flags[1]);
}

TEST_CASE("property() covers a host type and editor() sets the key") {
    Body b;
    b.position = {1, 2, 3};
    wb::PropertyClass<Body> c;
    PropertyMeta m;
    m.category = "Transform";
    c.property(
         "position", PropertyType::Vector,
         [](const Body& x) {
             return PropertyValue(wb::PropertyVector{{x.position.x, x.position.y, x.position.z, 0}, 3});
         },
         [](Body& x, const PropertyValue& v) {
             const auto& p = std::get<wb::PropertyVector>(v);
             x.position = {static_cast<float>(p.v[0]), static_cast<float>(p.v[1]), static_cast<float>(p.v[2])};
         },
         m)
        .editor("curve");
    c.property("readOnlyLevel", PropertyType::Int,
               [](const Body& x) { return PropertyValue(static_cast<std::int64_t>(x.level)); }, {});
    const auto s = c.bind({&b});
    REQUIRE(s.properties.size() == 2);
    const PropertyDesc& pos = s.properties[0];
    CHECK(pos.type == PropertyType::Vector);
    CHECK(pos.editor == "curve");
    CHECK(pos.label == "Position");
    CHECK(pos.meta.category == "Transform");
    const auto v = std::get<wb::PropertyVector>(pos.get(0));
    CHECK(v.size == 3);
    CHECK(v.v[2] == 3);
    pos.set(0, wb::PropertyVector{{4, 5, 6, 0}, 3});
    CHECK(b.position.z == 6);
    // Without a setter the property is read-only (no set).
    CHECK(s.properties[1].editor.empty());
    CHECK_FALSE(s.properties[1].set);
}

TEST_CASE("a bound set outlives its PropertyClass") {
    Obj o;
    o.lights.resize(1);
    wb::PropertySet s;
    {
        const auto c = objClass();
        s = c.bind({&o});
    }
    prop(prop(s.properties, "light").children(), "intensity").set(0, 9.0);
    CHECK(o.light.intensity == 9);
    prop(s.properties, "lights").array->element(0).children().at(0).set(0, 8.0);
    CHECK(o.lights[0].intensity == 8);
}

TEST_CASE("a grid shows a PropertyClass set and undoes an array edit through it") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    {
        wb::Window& win = ctx.createWindow({.size{600, 800}});
        auto& grid = win.root().add<wb::PropertyGrid>();
        wb::UndoStack stack;
        grid.setUndoStack(&stack);
        std::vector<Obj> objs(2);
        objs[0].lights = {lightOf(2)};
        objs[1].lights = {lightOf(3)};
        objs[0].speed = 1.5f;
        objs[1].speed = 1.5f;
        grid.setProperties(objClass().bind({&objs[0], &objs[1]}));
        ctx.update(0);

        const std::vector<std::string> speed{"speed"}, lights{"lights"};
        REQUIRE(grid.rowFor(speed) != nullptr);
        REQUIRE(grid.rowFor(lights) != nullptr);
        CHECK(grid.rowFor(lights)->nameLabel()->text() == "Lights");

        REQUIRE(grid.insertElement(lights, 0));
        REQUIRE(objs[0].lights.size() == 2);
        CHECK(objs[0].lights[0].intensity == 1);
        CHECK(objs[1].lights[1].intensity == 3);
        CHECK(stack.count() == 1);
        CHECK(stack.undoLabel() == "Add Lights Element");

        // The element rows show the nested PropertyClass.
        grid.rowFor(lights)->setExpanded(true);
        ctx.update(0);
        wb::PropertyRow* e0 = grid.rowFor(std::vector<std::string>{"lights", "0"});
        REQUIRE(e0 != nullptr);
        e0->setExpanded(true);
        ctx.update(0);
        CHECK(grid.rowFor(std::vector<std::string>{"lights", "0", "intensity"}) != nullptr);

        stack.undo();
        ctx.update(0);
        REQUIRE(objs[0].lights.size() == 1);
        CHECK(objs[0].lights[0].intensity == 2);
        CHECK(objs[1].lights[0].intensity == 3);
        CHECK(grid.rowFor(std::vector<std::string>{"lights", "1"}) == nullptr);
        stack.redo();
        ctx.update(0);
        REQUIRE(objs[1].lights.size() == 2);
        CHECK(objs[1].lights[0].intensity == 1);
        CHECK(grid.rowFor(std::vector<std::string>{"lights", "1"}) != nullptr);
    }
    ctx.setPlatform(nullptr);
}

TEST_CASE("members of a base class register on the derived class") {
    struct Base {
        int hp = 3;
        std::vector<std::string> notes;
        Light glow;
    };
    struct Derived : Base {
        float speed = 0;
    };
    Derived d;
    d.notes = {"a"};
    wb::PropertyClass<Derived> c;
    c.field("hp", &Derived::hp).field("speed", &Derived::speed).array("notes", &Derived::notes).object(
        "glow", &Derived::glow, lightClass());
    const auto s = c.bind({&d});
    REQUIRE(s.properties.size() == 4);
    CHECK(std::get<std::int64_t>(s.properties[0].get(0)) == 3);
    s.properties[0].set(0, std::int64_t{9});
    CHECK(d.hp == 9);
    s.properties[2].array->insert(0, 1);
    CHECK(d.notes.size() == 2);
    prop(s.properties[3].children(), "intensity").set(0, 5.0);
    CHECK(d.glow.intensity == 5);
}

TEST_CASE("the elements of a field-type array drop the array's default value and tooltip") {
    struct Team {
        std::vector<int> scores;
    };
    Team t;
    t.scores = {1};
    PropertyMeta m;
    m.tooltip = "The scores";
    m.defaultValue = PropertyValue(std::int64_t{0});
    m.minimum = 0;
    m.maximum = 10;
    wb::PropertyClass<Team> c;
    c.array("scores", &Team::scores, m);
    const auto s = c.bind({&t});
    CHECK(s.properties[0].meta.tooltip == "The scores");
    CHECK(s.properties[0].meta.defaultValue.has_value());
    const PropertyDesc e = s.properties[0].array->element(0);
    CHECK(e.meta.tooltip.empty());
    CHECK_FALSE(e.meta.defaultValue.has_value());
    CHECK(e.meta.maximum == 10);
}

TEST_CASE("an unsigned 64-bit member above the Int range reads as the largest Int") {
    struct Big {
        std::uint64_t id = 0;
    };
    Big b;
    b.id = std::numeric_limits<std::uint64_t>::max();
    wb::PropertyClass<Big> c;
    c.field("id", &Big::id);
    const auto s = c.bind({&b});
    CHECK(std::get<std::int64_t>(s.properties[0].get(0)) == std::numeric_limits<std::int64_t>::max());
    b.id = 5;
    CHECK(std::get<std::int64_t>(s.properties[0].get(0)) == 5);
}
