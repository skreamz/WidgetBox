#pragma once
// A button that shows a drawing instead of a text, with a name of the library's own for a screen
// reader (internal, not installed).
#include <memory>
#include <string>

#include "own_text.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::detail {

class NamedButton : public Button {
public:
    explicit NamedButton(StringId spoken) : Button(std::string()), spoken_(spoken) { refreshName(); }

    void arrange(Rect r) override {
        Button::arrange(r);
        if (textOutdated(namedFrom_, *this)) requestAfterLayout();  // made before it was in a window
    }

protected:
    void stringsChanged() override {
        Button::stringsChanged();
        refreshName();
    }
    void afterLayout() override {
        Button::afterLayout();
        if (textOutdated(namedFrom_, *this)) refreshName();
    }

private:
    void refreshName() {
        noteTable(namedFrom_, *this);
        OwnText::name(*this, stringsOf(*this).get(spoken_));
    }

    StringId spoken_;
    std::shared_ptr<const Strings> namedFrom_;
};

}  // namespace wb::detail
