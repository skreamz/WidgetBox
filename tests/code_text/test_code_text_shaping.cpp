// The code editor's texts of code and prose (detail::MixedLabel) with real fonts, where the width of a line depends
// on the direction it reads in: what is measured is what is painted.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "code_detail.hpp"
#include "code_fixture.hpp"
#include "text_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::code::CodePart;
using wb::code::detail::MixedLabel;

// Code lines whose brackets stand elsewhere, and so are wider or narrower, when they read from the left.
const std::vector<std::string> kCode{"\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D(T*)", "\xD7\x90(const T* a, T* b) -> T*"};

// The glyph quads painted in `area`, in physical pixels.
std::vector<wb::Rect> glyphs(const wb::DrawList& dl, const std::vector<wb::TextureId>& pages, wb::Rect area) {
    std::vector<wb::Rect> out;
    for (const auto& c : dl.commands) {
        if (std::ranges::find(pages, c.texture) == pages.end()) continue;
        for (std::uint32_t i = c.indexOffset; i + 5 < c.indexOffset + c.indexCount; i += 6) {
            float x0 = HUGE_VALF, y0 = HUGE_VALF, x1 = -HUGE_VALF, y1 = -HUGE_VALF;
            for (std::uint32_t k = 0; k < 6; ++k) {
                const wb::Vec2 at = dl.vertices[dl.indices[i + k]].pos;
                x0 = std::min(x0, at.x);
                x1 = std::max(x1, at.x);
                y0 = std::min(y0, at.y);
                y1 = std::max(y1, at.y);
            }
            // By its middle: one that is far off is in no label.
            if (area.contains({(x0 + x1) / 2, (y0 + y1) / 2})) out.push_back({x0, y0, x1 - x0, y1 - y0});
        }
    }
    return out;
}

// Whether each glyph of the window stands inside the label. A glyph may reach a little past its own advance.
void checkInside(const wb::DrawList& dl, const std::vector<wb::TextureId>& pages, const wb::Label& l, float scale,
                 std::size_t letters) {
    const wb::Rect b = l.bounds();
    const wb::Rect box{b.x * scale, b.y * scale, b.w * scale, b.h * scale};
    const auto drawn = glyphs(dl, pages, {box.x - 2, box.y - 1, box.w + 4, 1e5f});
    CHECK(drawn.size() == letters);
    for (const wb::Rect& g : drawn) {
        CHECK(g.x > box.x - 2);
        CHECK(g.x + g.w < box.x + box.w + 2);
        CHECK(g.y > box.y - 1);
        CHECK(g.y + g.h < box.y + box.h + 1);
    }
}

// How many glyphs a text shows in Inter, which draws "->" as one arrow.
std::size_t lettersOf(std::string_view s) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); ++i)
        n += s[i] != ' ' && s[i] != '\n' && (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80 && !s.substr(i).starts_with("->");
    return n;
}

std::vector<wb::TextureId> pagesOf(const wb::text::FontSystem& fs) { return {fs.pages().begin(), fs.pages().end()}; }

// One label as wide as its text, in a window as wide as the test wants.
struct Alone {
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    wb::Window& win;
    MixedLabel* label = nullptr;
    Alone(bool realFonts, float scale) : win(ctx.createWindow({.size{600, 600}})) {
        if (realFonts) {
            fs = &wb::text::install(ctx);
            fs->addFont("Inter", wb::test::hebrewFont());
        }
        win.setDpiScale(scale);
        label = &win.root().add<wb::Column>().add<MixedLabel>();
        label->setWrap(true);
        label->layout().crossAlign = wb::Align::Start;
    }
};

}  // namespace

TEST_CASE("code beside prose is painted inside its label with real fonts") {
    for (const float scale : {1.f, 1.25f, 1.5f, 1.75f}) {
        Alone f(true, scale);
        for (const std::string& code : kCode) {
            for (const std::string& s : {code + "\nDo", "Do\n" + code, code + "\nDo\n\n" + code + "\nwhat it is for"}) {
                std::vector<CodePart> parts;
                for (std::size_t at = s.find(code); at != std::string::npos; at = s.find(code, at + 1))
                    parts.push_back({at, at + code.size()});
                f.label->show(s, parts);
                for (const float width : {600.f, 200.f, 120.f, 84.f, 70.f, 61.f, 47.f}) {
                    f.win.resize({width, 600});
                    f.ctx.update(0);
                    CAPTURE(s);
                    CAPTURE(width);
                    CAPTURE(scale);
                    checkInside(f.ctx.paintWindow(f.win), pagesOf(*f.fs), *f.label, scale, lettersOf(s));
                }
            }
        }
    }
}

TEST_CASE("which lines are code changes the size of their label") {
    Alone f(true, 1);
    const std::string s = kCode[0] + "\nDo";
    const auto size = [&](std::vector<CodePart> parts) {
        f.label->show(s, parts);
        f.ctx.update(0);
        return wb::Size{f.label->bounds().w, f.label->bounds().h};
    };
    const wb::Size prose = size({}), mixed = size({{0, kCode[0].size()}});
    // The code is as wide as it is on its own, read from the left.
    const float alone = f.fs->measureFor(kCode[0], {f.label->style().fontFamily}, f.label->style().fontSize, 1,
                                         {.direction = wb::TextDirection::LeftToRight}).w;
    CHECK(mixed.w == doctest::Approx(alone));
    CHECK(mixed.w != doctest::Approx(prose.w));
    CHECK(size({}) == prose);  // the same text again, with other parts
}

TEST_CASE("code beside prose is painted inside its label with lines of a broken height") {
    // MonoTestFont at 14: a line is 16.8 high.
    for (const float scale : {1.f, 1.25f, 1.5f}) {
        Alone f(false, scale);
        std::string s;
        std::vector<CodePart> parts;
        for (int i = 0; i < 9; ++i) {
            parts.push_back({s.size(), s.size() + 4});
            s += "code\nand prose\n";
        }
        s.pop_back();
        f.label->show(s, parts);
        f.ctx.update(0);
        CAPTURE(scale);
        CHECK(f.label->bounds().h == doctest::Approx(18 * 1.2f * f.label->style().fontSize));
        const auto drawn = glyphs(f.ctx.paintWindow(f.win), {wb::TextureId{1}}, {0, 0, 1e5f, 1e5f});
        CHECK(drawn.size() >= lettersOf(s));
        float bottom = 0;
        for (const wb::Rect& g : drawn) bottom = std::max(bottom, g.y + g.h);
        CHECK(bottom <= f.label->bounds().h * scale + 1);
    }
}

TEST_CASE("the hover card and the signature hint show all of a text of code and prose with real fonts") {
    for (const std::string& code : kCode) {
        CAPTURE(code);
        const std::string s = code + "\nDo";
        const std::vector<CodePart> parts{{0, code.size()}};
        wb::code::test::CodeFixture f("int x;\n");
        auto& fs = wb::text::install(f.ctx);
        fs.addFont("Inter", wb::test::hebrewFont());
        auto svc = std::make_shared<wb::code::test::HostService>();
        wb::code::CodeOptions o;
        o.uri = "file:///a.cpp";
        o.lexer = wb::code::cppLexer();
        wb::code::CodeEditor ed(f.te, o);
        ed.addService(svc);
        f.caret({0, 4});
        const auto shown = [&](std::string_view tag) {
            f.ctx.update(1);
            f.ctx.update(1);
            std::size_t found = 0;
            const auto look = [&](const auto& self, const wb::Widget& w) -> void {
                for (const auto& c : w.children()) {
                    if (!c->visible()) continue;
                    if (const auto* l = dynamic_cast<const MixedLabel*>(c.get())) {
                        ++found;
                        CHECK(l->text() == s);
                        // Below the label come only the labels after it, so they are not counted in.
                        const wb::Rect b = l->bounds();
                        const auto drawn = glyphs(f.ctx.paintWindow(f.win), pagesOf(fs), {b.x - 2, b.y - 1, 1e5f, b.h + 2});
                        CHECK(drawn.size() == lettersOf(s));
                        for (const wb::Rect& g : drawn) CHECK(g.x + g.w < b.x + b.w + 2);
                    }
                    self(self, *c);
                }
            };
            for (const auto& c : f.win.overlay().children())
                if (const auto* p = dynamic_cast<const wb::Popup*>(c.get()); p && p->tag() == tag) look(look, *p);
            return found;
        };
        REQUIRE(ed.triggerSignatureHelp());
        REQUIRE(svc->signatureReplies.size() == 1);
        wb::code::SignatureInfo sig;
        sig.label = "f()";
        sig.documentation = s;
        sig.documentationCode = parts;
        wb::code::SignatureHelpInfo help;
        help.signatures.push_back(sig);
        svc->signatureReplies[0](help);
        CHECK(shown("code-signature") == 1);
        f.key(wb::Key::Escape);
        f.move(f.at({0, 4}));
        f.ctx.update(wb::TextEdit::kHoverSeconds + 0.1);
        REQUIRE(svc->hoverReplies.size() == 1);
        wb::code::HoverInfo h;
        h.text = s;
        h.codeParts = parts;
        svc->hoverReplies[0](h);
        CHECK(shown("code-hover") == 1);
    }
}
