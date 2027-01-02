// Label: plain and rich text.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

#include "mirror.hpp"
#include "own_text.hpp"
#include "prompt_glyphs.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {
constexpr float kIconHeightEm = 1.5f;  // ButtonPrompt's icon height, in font sizes
constexpr float kMinSpanSize = 1.0f, kMaxSpanSize = 512.0f;

float spanSize(const std::optional<float>& size, float inherited) {
    if (!size || !std::isfinite(*size) || !(*size > 0)) return inherited;
    return std::clamp(*size, kMinSpanSize, kMaxSpanSize);
}

Size itemSize(Size s) {
    const auto ok = [](float v) { return std::isfinite(v) && v > 0 ? v : 0.0f; };
    return {ok(s.w), ok(s.h)};
}
}  // namespace

// The rich text and what laying it out needs: the runs (rebuilt for each layout, in place), and
// per item what its prompt shows.
struct Label::Rich {
    RichText text;
    bool hasPrompts = false;
    std::shared_ptr<const Strings> madeFrom;  // the texts that Label::text_ was made with
    std::vector<TextRun> runs;
    std::vector<std::size_t> itemOfRun;
    struct Prompt {
        detail::PromptShown shown;
        std::string keyText;
        float height = 0;  // the icon height (its text is drawn at height / 1.5)
    };
    std::vector<Prompt> prompts;  // per item (only prompts' entries are used)
    std::vector<TextureName> images;  // per item: an image's interned texture name
    Style promptFont;             // the label's style at a prompt's text size
    std::vector<Color> colors;    // drawDecoratedRuns' scratch
    std::vector<float> shifts;    // placeRich's
    const Context* followed = nullptr;
    ScopedConnection familyConn;

    // Multiplies every size of the built `runs`, prompts and images included.
    void resize(float factor) {
        for (std::size_t i = 0; i < runs.size(); ++i) {
            runs[i].size *= factor;
            runs[i].inlineBox = {runs[i].inlineBox.w * factor, runs[i].inlineBox.h * factor};
            prompts[itemOfRun[i]].height *= factor;
        }
    }

    // With prompts, follows the label's Context's input family: a change relayouts (a prompt's
    // width can change) and repaints. A widget added to a window gets no hook, so the first
    // measure connects it, as ButtonPrompt does.
    void follow(Label& l) {
        Context* c = l.context();
        if (!c || !hasPrompts) {
            familyConn = {};
            followed = nullptr;
        } else if (followed != c) {
            followed = c;
            familyConn = c->inputFamilyChanged.connect([&l](InputFamily) {
                l.invalidateLayout();
                l.invalidatePaint();
            });
        }
    }

    // Builds `runs` for laying out at `scale`.
    void build(Label& l, float scale) {
        Context& ctx = *l.context();
        const Style& st = l.style();
        const FontKey base = detail::fontKeyOf(l, st);
        runs.clear();
        itemOfRun.clear();
        prompts.resize(text.items.size());
        images.assign(text.items.size(), TextureName::Invalid);
        for (std::size_t i = 0; i < text.items.size(); ++i) {
            TextRun r;
            r.font = base;
            r.size = st.fontSize;
            if (const auto* s = std::get_if<RichSpan>(&text.items[i])) {
                r.utf8 = s->text;
                if (s->family && !s->family->empty()) r.font.family = *s->family;
                if (s->weight) r.font.weight = std::clamp(*s->weight, 100, 900);
                if (s->italic) r.font.italic = *s->italic;
                r.size = spanSize(s->size, st.fontSize);
                r.color = s->color;
                r.underline = s->underline;
            } else if (const auto* img = std::get_if<InlineImage>(&text.items[i])) {
                r.inlineBox = itemSize(img->size);
                images[i] = ctx.textureName(img->texture);  // resolved in a later update()
            }
            runs.push_back(r);
            itemOfRun.push_back(i);
        }
        if (!hasPrompts) return;
        // A prompt takes the font and size of the span before it, else after it.
        for (std::size_t i = 0; i < text.items.size(); ++i) {
            const auto* p = std::get_if<InlinePrompt>(&text.items[i]);
            if (!p) continue;
            const TextRun* near = nullptr;
            for (std::size_t k = i; k > 0 && !near; --k)
                if (std::holds_alternative<RichSpan>(text.items[k - 1])) near = &runs[k - 1];
            for (std::size_t k = i + 1; k < text.items.size() && !near; ++k)
                if (std::holds_alternative<RichSpan>(text.items[k])) near = &runs[k];
            TextRun& r = runs[i];
            if (near) {
                r.font = near->font;
                r.size = near->size;
            }
            Prompt& pr = prompts[i];
            std::optional<GamepadButton> button;
            std::optional<Shortcut> key;
            InputFamily family = ctx.inputFamily();
            if (const auto* b = std::get_if<GamepadButton>(&p->input)) {
                button = *b;
                key = p->key;  // shown in KeyboardMouse, as ButtonPrompt::setKey
            } else {
                key = std::get<Shortcut>(p->input);
                family = InputFamily::KeyboardMouse;  // as ButtonPrompt(Shortcut) pins it
            }
            pr.shown = detail::resolvePrompt(l.theme(), ctx.strings(), family, button, key);
            if (key) pr.keyText = key->text(ctx.appleModifiers(), ctx.strings());
            else pr.keyText.clear();
            pr.height = std::max(0.0f, ctx.fonts().metricsFor(r.font, r.size, scale).ascent);
            promptFont = st;
            promptFont.fontSize = pr.height / kIconHeightEm;
            const float w = detail::promptIconWidth(l, promptFont, pr.shown, pr.keyText, pr.height);
            r.inlineBox = pr.shown.kind == detail::PromptShown::Kind::Nothing ? Size{} : Size{w, pr.height};
        }
    }
};

Label::Label(std::string text) : text_(std::move(text)) {}

Label::~Label() = default;

// A prompt is read as its name, so a rich text's plain text follows the Context's strings.
const std::string& Label::text() const {
    if (rich_ && rich_->hasPrompts && detail::textOutdated(rich_->madeFrom, *this)) {
        text_ = detail::plainText(rich_->text, detail::stringsOf(*this));
        detail::noteTable(rich_->madeFrom, *this);
    }
    return text_;
}

Label& Label::setText(std::string t) {
    detail::OwnText::appSet(*this, detail::OwnText::Text);
    if (t == text_ && !rich_) return *this;
    rich_.reset();
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Label& Label::setRichText(RichText text) {
    detail::OwnText::appSet(*this, detail::OwnText::Text);
    if (rich_ && rich_->text == text) return *this;
    if (!rich_) rich_ = std::make_unique<Rich>();
    rich_->text = std::move(text);
    rich_->hasPrompts = std::ranges::any_of(rich_->text.items, [](const RichText::Item& i) {
        return std::holds_alternative<InlinePrompt>(i);
    });
    text_ = detail::plainText(rich_->text, detail::stringsOf(*this));
    detail::noteTable(rich_->madeFrom, *this);
    rich_->follow(*this);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

const RichText* Label::richText() const { return rich_ ? &rich_->text : nullptr; }

void Label::windowChanged(Window* /*old*/) {
    if (rich_) rich_->follow(*this);
}

TextOptions Label::textOptions(float width, bool bounded) const {
    TextOptions opts;
    if ((wrap_ || elide_ || maxLines_ > 0) && bounded) {
        opts.maxWidth = std::max(0.f, width);
        opts.wrap = wrap_;
        opts.elide = elide_ && !wrap_;
    }
    opts.maxLines = maxLines_;
    opts.direction = direction_;
    return opts;
}

Label& Label::setReserveText(std::string sample) {
    if (sample == reserve_) return *this;
    reserve_ = std::move(sample);
    invalidateLayout();
    return *this;
}

Size Label::measure(Size available) {
    Context* ctx = context();
    if (!ctx) return {0, 0};
    const Style& s = style();
    const TextOptions opts =
        textOptions(available.w - s.padding.left - s.padding.right, std::isfinite(available.w));
    Size t;
    if (rich_) {
        rich_->follow(*this);
        const float scale = detail::textScaleOf(*this, *ctx);
        rich_->build(*this, scale);
        const TextOptions o =
            detail::wrappingOptions(*ctx, detail::multiLineOptions(s, detail::styledOptions(s, opts)));
        t = ctx->textCache().shapeRuns(ctx->fonts(), rich_->runs, scale, o)->size;
    } else {
        t = detail::measureText(*this, text_, detail::multiLineOptions(s, opts));
    }
    if (!reserve_.empty()) t.w = std::max(t.w, detail::measureText(*this, reserve_, detail::multiLineOptions(s, opts)).w);
    return {t.w + s.padding.left + s.padding.right, t.h + s.padding.top + s.padding.bottom};
}

void Label::paintContent(Painter& p) {
    const Rect content = detail::paddedBox(*this, style().padding);
    // An overflowing run clips to the bounds, not the content box. Fill draws like Start.
    const Align h = textAlign_ == Align::Fill ? Align::Start : textAlign_;
    if (!rich_) {
        const TextOptions o = detail::multiLineOptions(style(), textOptions(content.w, true));
        const float size = fit_ ? detail::fittedSize(*fit_, *this, text_, o, {content.w, content.h}) : style().fontSize;
        detail::paintTextAt(p, *this, size, text_, content, textColor(), o, h, bounds());
        return;
    }
    Context* ctx = context();
    if (!ctx) return;
    const Style& s = style();
    TextOptions o = detail::wrappingOptions(
        *ctx, detail::multiLineOptions(s, detail::styledOptions(s, textOptions(content.w, true))));
    o.align = detail::sided(h, detail::rtl(*this));  // a provider takes the screen's sides
    Rich& r = *rich_;
    // The size is found at the scale that measure() uses, so that a zoom (a render transform) doesn't change it.
    const float scale = fit_ ? detail::textScaleOf(*this, *ctx) : p.scale();
    r.build(*this, scale);
    const float factor = fit_ ? detail::fittedFactor(*fit_, *this, r.runs, o, {content.w, content.h}) : 1.0f;
    if (scale != p.scale()) r.build(*this, p.scale());
    if (factor < 1) r.resize(factor);
    const std::shared_ptr<const GlyphRun> shaped = ctx->textCache().shapeRuns(ctx->fonts(), r.runs, p.scale(), o);
    const GlyphRun& run = *shaped;
    const detail::RichPlace place = detail::placeRich(*this, run, r.runs, o, content, bounds(), p.scale(), h, r.shifts);
    const Vec2 origin{content.x + place.x, content.y + (content.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    const bool overflow = run.size.w > content.w + kEps || run.size.h > content.h + kEps;
    if (overflow) p.pushClip(bounds());
    const Color fill = textColor();
    detail::drawDecoratedRuns(p, *ctx, s, r.runs, o, run, origin, fill, r.colors, place.shifts);
    const auto lineX = [&](std::uint32_t line) {
        return origin.x + (line < place.shifts.size() ? place.shifts[line] : 0.0f);
    };
    for (const TextUnderline& u : run.underlines) {
        const Color c = u.color.value_or(fill);
        if (c.a > 0) p.fillRect({u.rect.x + lineX(u.line), u.rect.y + origin.y, u.rect.w, u.rect.h}, c);
    }
    for (const InlineBox& b : run.inlineBoxes) {
        const Rect box{b.rect.x + lineX(b.line), b.rect.y + origin.y, b.rect.w, b.rect.h};
        const std::size_t item = r.itemOfRun[b.run];
        if (std::holds_alternative<InlinePrompt>(r.text.items[item])) {
            const Rich::Prompt& pr = r.prompts[item];
            r.promptFont = s;
            r.promptFont.fontSize = pr.height / kIconHeightEm;
            r.promptFont.letterSpacing *= factor;  // the box was measured with all of it, then scaled
            detail::paintPromptIcon(p, *this, r.promptFont, pr.shown, pr.keyText, box);
        } else if (std::holds_alternative<InlineImage>(r.text.items[item])) {
            // A texture name, resolved through the host's resolver (the lookup a skin's named
            // images use); unresolved, nothing is drawn.
            const TextureRef* ref = ctx->lookupTexture(r.images[item]);
            if (!ref) continue;
            Rect uv{0, 0, 1, 1};
            if (ref->region.w > 0 && ref->region.h > 0)
                uv = {ref->region.x / ref->textureSize.w, ref->region.y / ref->textureSize.h,
                      ref->region.w / ref->textureSize.w, ref->region.h / ref->textureSize.h};
            p.image(ref->texture, box, uv);
        }
    }
    if (overflow) p.popClip();
}

}  // namespace wb
