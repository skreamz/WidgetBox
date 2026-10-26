// The PropertyGrid's built-in editors: "bool" (a Checkbox), "int" and "float" (a NumberField,
// scrubbed by the row's DragLabel) and "string" (a TextField). Each maps its widget's gestures
// onto the row's PropertyEditorContext.
#include <algorithm>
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

// Sets a context's owed-commit flush (PropertyEditorContext::flush_ is private).
class PropertyEditorAccess {
public:
    static void setFlush(PropertyEditorContext& ctx, std::function<void()> fn) { ctx.flush_ = std::move(fn); }
};

namespace {

// The largest integer an Int field sets: 2^53 (NumberField's integer range).
constexpr double kIntLimit = 9007199254740992.0;

// Shown by a text field while the objects' values differ: an em dash.
constexpr const char* kMixedPlaceholder = "\u2014";

// The "string" editor: commits on Enter, Tab-away and blur (apply), reverts on Escape.
class PropertyTextField final : public TextField {
public:
    explicit PropertyTextField(PropertyEditorContext& ctx) : ctx_(ctx) {
        // The grid runs an owed blur commit before another edit begins or the set is replaced.
        // The token keeps a flush that outlives this field from touching it.
        PropertyEditorAccess::setFlush(ctx, [this, alive = alive_] {
            if (*alive) flushOwed();
        });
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
    ~PropertyTextField() override { *alive_ = false; }

    // Whether the user is typing: text that differs from the value shown, focused or owed by a blur.
    bool typing() const { return (hasFocus() || commitOwed_) && text() != shown_; }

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
        flushOwed();
    }

private:
    void flushOwed() {
        if (!commitOwed_) return;
        commitOwed_ = false;
        commit();
    }

    void commit() {
        if (text() == shown_ || !visible() || !enabled()) return;
        std::string t = text();
        shown_ = t;
        ctx_.apply(PropertyValue(std::move(t)));
    }

    PropertyEditorContext& ctx_;
    std::string shown_;
    bool commitOwed_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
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
            if (integer)
                ctx.preview(PropertyValue(static_cast<std::int64_t>(std::llround(std::clamp(v, -kIntLimit, kIntLimit)))));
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
        nf->setValue(d);  // a non-finite value is not shown; a typed entry is kept
        nf->setMixed(ctx.mixed() || ctx.objectCount() == 0 || !std::isfinite(d));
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
