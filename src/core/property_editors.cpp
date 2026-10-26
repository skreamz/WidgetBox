// The PropertyGrid's built-in editors: "bool" (a Checkbox), "int" and "float" (a NumberField,
// scrubbed by the row's DragLabel) and "string" (a TextField). Each maps its widget's gestures
// onto the row's PropertyEditorContext.
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <variant>

#include "widgetbox/number_field.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace detail {

namespace {

// Shown by a text field while the objects' values differ: an em dash.
constexpr const char* kMixedPlaceholder = "\u2014";

// The "string" editor: commits on Enter, Tab-away and blur (apply), reverts on Escape.
class PropertyTextField final : public TextField {
public:
    explicit PropertyTextField(PropertyEditorContext& ctx) : ctx_(ctx) {
        onSubmit([this](const std::string&) { commit(); });
        blurred.connect([this] {
            if (text() == shown_) return;
            commitOwed_ = true;  // a blur may come from a removal or a hide: commit from afterLayout()
            requestAfterLayout();
        });
    }

    // Shows a value (or the mixed display), discarding any typed text.
    void show(const std::string& value, bool mixed) {
        setPlaceholder(mixed ? kMixedPlaceholder : "");
        setText(mixed ? std::string() : value);
        shown_ = text();  // as cleaned by setText
        commitOwed_ = false;
    }
    // Whether the user is typing: focused, with text that differs from the value shown.
    bool typing() const { return hasFocus() && text() != shown_; }

    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && k->key == Key::Escape && !composing() &&
                                                  text() != shown_) {
            setText(shown_);
            return true;
        }
        return TextField::handleEvent(e);
    }

protected:
    void afterLayout() override {
        TextField::afterLayout();
        if (!commitOwed_) return;
        commitOwed_ = false;
        commit();
    }

private:
    void commit() {
        if (text() == shown_ || !visible() || !enabled()) return;
        std::string t = text();
        shown_ = t;
        ctx_.apply(PropertyValue(std::move(t)));
    }

    PropertyEditorContext& ctx_;
    std::string shown_;
    bool commitOwed_ = false;
};

PropertyEditorFactory boolEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        auto& cb = parent.add<Checkbox>("");
        cb.layout().crossAlign = Align::Start;
        cb.onToggle([&ctx](bool on) { ctx.apply(PropertyValue(on)); });
        return cb;
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* cb = dynamic_cast<Checkbox*>(&editor);
        if (!cb) return;
        if (ctx.mixed()) {
            cb->setIndeterminate(true);
            return;
        }
        const PropertyValue v = ctx.value();
        const bool* b = std::get_if<bool>(&v);
        cb->setChecked(b && *b);
    };
    return f;
}

PropertyEditorFactory numberEditor(bool integer) {
    PropertyEditorFactory f;
    f.create = [integer](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        auto& nf = parent.add<NumberField>();
        nf.setInteger(integer);
        nf.onEditBegun([&ctx] { ctx.begin(); });
        nf.onValueChanged([&ctx, integer](double v) {
            if (integer) ctx.preview(PropertyValue(static_cast<std::int64_t>(std::llround(v))));
            else ctx.preview(PropertyValue(v));
        });
        nf.onEditEnded([&ctx](bool committed) {
            if (committed) ctx.commit();
            else ctx.cancel();
        });
        return nf;
    };
    f.refresh = [integer](Widget& editor, PropertyEditorContext& ctx) {
        auto* nf = dynamic_cast<NumberField*>(&editor);
        if (!nf) return;
        // The meta may have changed (a reused row): re-apply all of it.
        const PropertyMeta& m = ctx.desc().meta;
        nf->setInteger(integer);
        nf->setRange(m.minimum, m.maximum);
        nf->setStep(m.step);
        nf->setDragSpeed(m.dragSpeed);
        if (!integer) nf->setDecimals(m.decimals);
        if (nf->editing()) return;  // its session shows its own values
        const PropertyValue v = ctx.value();
        double d = std::numeric_limits<double>::quiet_NaN();
        if (const auto* i = std::get_if<std::int64_t>(&v)) d = static_cast<double>(*i);
        else if (const auto* x = std::get_if<double>(&v)) d = *x;
        nf->setValue(d);  // NaN is ignored; a typed entry is kept
        nf->setMixed(ctx.mixed() || ctx.objectCount() == 0);
    };
    return f;
}

PropertyEditorFactory stringEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyTextField>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* tf = dynamic_cast<PropertyTextField*>(&editor);
        if (!tf || tf->typing()) return;  // what the user is typing stays
        const PropertyValue v = ctx.value();
        const auto* s = std::get_if<std::string>(&v);
        tf->show(s ? *s : std::string(), ctx.mixed());
    };
    return f;
}

}  // namespace

// The built-in editors by key (declared in property_grid.cpp).
std::map<std::string, std::shared_ptr<const PropertyEditorFactory>, std::less<>> builtinPropertyEditors() {
    std::map<std::string, std::shared_ptr<const PropertyEditorFactory>, std::less<>> out;
    out.emplace("bool", std::make_shared<const PropertyEditorFactory>(boolEditor()));
    out.emplace("int", std::make_shared<const PropertyEditorFactory>(numberEditor(true)));
    out.emplace("float", std::make_shared<const PropertyEditorFactory>(numberEditor(false)));
    out.emplace("string", std::make_shared<const PropertyEditorFactory>(stringEditor()));
    return out;
}

}  // namespace detail

}  // namespace wb
