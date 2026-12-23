#pragma once
// The CodeEditor tests' window (test_language_service.cpp, test_code_diagnostics.cpp and the
// later code UI tests): a TextEdit filling a Column in a window over FakePlatform, driven by real
// input through ctx.queueEvent as the 2e-2 contract test does, and HostService, a scriptable
// in-process LanguageService that records every request and its reply.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace wb::code::test {

struct CodeFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::TextEdit& te;

    explicit CodeFixture(std::string_view text, wb::Size size = {600, 400})
        : win(ctx.createWindow({.size = size})), te(win.root().add<wb::Column>().add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
    }
    void key(wb::Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    // One TextInputEvent.
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void click(wb::Vec2 p, wb::Modifiers m = {}) {
        pointer(wb::PointerAction::Down, p, 1, m);
        pointer(wb::PointerAction::Up, p, 0, m);
    }
    void move(wb::Vec2 p) { pointer(wb::PointerAction::Move, p, 0, {}); }
    // The centre of p's cluster, in window units (p must be shown).
    wb::Vec2 at(wb::TextPosition p) const {
        const auto r = te.rectAt(p);
        REQUIRE(r);
        return r->center();
    }
    // Focuses the editor with one caret at p, revealed and laid out.
    void caret(wb::TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        ctx.update(0);
    }

private:
    void pointer(wb::PointerAction a, wb::Vec2 p, int clicks, wb::Modifiers m) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0, clicks, m});
        ctx.update(0);
    }
};

// A service answering by script: every request and its Reply are recorded (answer later by
// calling the reply), or, with `synchronous`, answered from inside the request with the sync*
// values. publish() goes through the sink of the last open.
class HostService : public wb::code::LanguageService {
public:
    std::string serviceName = "host";
    unsigned featureSet = FeatureCompletion | FeatureHover | FeatureSignatureHelp | FeatureDefinition |
                          FeatureDiagnostics | FeatureFormatting;
    std::string triggers;  // completionTriggers
    std::vector<CompletionRequest> completions;
    std::vector<Reply<CompletionResult>> completionReplies;
    std::vector<Request> hovers;
    std::vector<Reply<std::optional<HoverInfo>>> hoverReplies;
    std::vector<Request> signatures;
    std::vector<Reply<std::optional<SignatureHelpInfo>>> signatureReplies;
    std::vector<Request> definitions;
    std::vector<Reply<std::vector<Location>>> definitionReplies;
    std::vector<Request> formats;
    std::vector<Reply<std::vector<TextReplace>>> formatReplies;
    bool synchronous = false;
    CompletionResult syncCompletion;
    std::optional<HoverInfo> syncHover;
    std::optional<SignatureHelpInfo> syncSignature;
    std::vector<Location> syncDefinition;
    std::vector<TextReplace> syncFormat;
    int opens = 0, closes = 0;
    bool throwOnNext = false;  // the next request throws std::runtime_error
    // The document of the last open, and whether it is open now.
    std::shared_ptr<const DocumentInfo> doc;
    bool isOpen = false;
    // Diagnostics to publish from inside the next open (nullopt: none).
    std::optional<std::vector<Diagnostic>> publishOnOpen;

    // Publishes for `revision`, by default the opened document's revision now.
    void publish(std::vector<Diagnostic> d, std::optional<std::uint64_t> revision = std::nullopt) {
        REQUIRE(sink_);
        sink_->publish(std::move(d), revision ? *revision : doc->document->revision());
    }

    std::string_view name() const override { return serviceName; }
    unsigned features() const override { return featureSet; }
    void open(const std::shared_ptr<const DocumentInfo>& d, DiagnosticSink& sink) override {
        ++opens;
        doc = d;
        isOpen = true;
        sink_ = &sink;
        if (publishOnOpen) sink.publish(*publishOnOpen, d->document->revision());
    }
    void close(const DocumentInfo& d) override {
        CHECK(doc.get() == &d);
        ++closes;
        isOpen = false;
        sink_ = nullptr;
    }
    std::string completionTriggers(const DocumentInfo&) const override { return triggers; }
    void complete(const CompletionRequest& r, Reply<CompletionResult> reply) override {
        maybeThrow();
        completions.push_back(r);
        completionReplies.push_back(reply);
        if (synchronous) reply(syncCompletion);
    }
    void hover(const Request& r, Reply<std::optional<HoverInfo>> reply) override {
        maybeThrow();
        hovers.push_back(r);
        hoverReplies.push_back(reply);
        if (synchronous) reply(syncHover);
    }
    void signatureHelp(const Request& r, Reply<std::optional<SignatureHelpInfo>> reply) override {
        maybeThrow();
        signatures.push_back(r);
        signatureReplies.push_back(reply);
        if (synchronous) reply(syncSignature);
    }
    void definition(const Request& r, Reply<std::vector<Location>> reply) override {
        maybeThrow();
        definitions.push_back(r);
        definitionReplies.push_back(reply);
        if (synchronous) reply(syncDefinition);
    }
    void format(const Request& r, Reply<std::vector<TextReplace>> reply) override {
        maybeThrow();
        formats.push_back(r);
        formatReplies.push_back(reply);
        if (synchronous) reply(syncFormat);
    }

private:
    void maybeThrow() {
        if (!throwOnNext) return;
        throwOnNext = false;
        throw std::runtime_error("HostService: request failed");
    }
    DiagnosticSink* sink_ = nullptr;
};

}  // namespace wb::code::test
