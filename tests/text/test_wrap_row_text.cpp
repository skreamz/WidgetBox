// A WrapRow of texts with the real font: at exactly the width they need, none wraps and none starts a
// line of its own.
#include <doctest/doctest.h>

#include <limits>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/wrap_row.hpp"

TEST_CASE("wrap row: texts of the real font that fit exactly stay on one line") {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    wb::test::RecordingRenderer r;
    for (const float scale : {1.f, 1.25f, 1.5f}) {
        for (const float fontScale : {1.f, 1.3f}) {
            CAPTURE(scale);
            CAPTURE(fontScale);
            wb::Context ctx;
            ctx.setRenderer(&r);
            wb::text::install(ctx);
            wb::ScalePreset p = wb::presets::desktop();
            p.fontScale = fontScale;
            ctx.setScalePreset(p);
            ctx.setUserScale(scale);
            auto& win = ctx.createWindow({.size{2400, 1200}});
            auto& col = win.root().add<wb::Column>();
            auto& row = col.add<wb::WrapRow>();
            row.setSpacing(6.7f).setPadding({3.3f, 0, 1.9f, 0});
            row.layout().crossAlign = wb::Align::Start;
            for (const char* text : {"Weather", "To do", "A tag of words", "Trains, planes", "AV", "fi"}) {
                auto& label = row.add<wb::Label>(text);
                label.setWrap(true).setStylePatch(wb::StylePatch{.padding = wb::Insets{2.1f, 0, 2.3f, 0}});
            }
            ctx.update(0);
            // As wide as it measures itself.
            CHECK(row.lineCount() == 1);
            const float line = row.children()[0]->bounds().h;
            const float natural = row.measure({kInf, kInf}).w;
            CHECK(row.bounds().h == line);
            win.resize({natural * scale, 1200});
            ctx.update(0);
            CHECK(row.lineCount() == 1);
            CHECK(row.bounds().h == line);
            // Narrower than its longest text, which wraps.
            win.resize({60 * scale, 1200});
            ctx.update(0);
            CHECK(row.lineCount() > 3);
            CHECK(row.children()[2]->bounds().h > line);
            const wb::Rect last = row.children().back()->bounds();
            CHECK(row.bounds().h == doctest::Approx(last.y + last.h));
        }
    }
}
