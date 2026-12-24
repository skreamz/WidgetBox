#pragma once
// The code IDE's host language service: what a project's own tooling might plug into
// widgetbox::code without a language server. It knows the Starfall World API in each of the
// project's four languages and reads the text itself (no parser), one line at a time.
//
// - Completion: after the world object and its member separator ("world_." in C++, "world:" in
//   Lua, "world." in Python, "_world." in C#) the World's members as snippets (Enter inserts
//   "spawn(archetype, at)" with the first argument selected, Tab moves to the next); anywhere
//   else the language's keywords and the project's types.
// - Hover: a World member's signature and what it does.
// - Diagnostics: every call of a World member that does not exist, outside strings and
//   comments: an Error in C++ and C# (as their compilers would say it, with a "did you mean"
//   when a member's name is close), a Warning in Lua and Python. Published when the document
//   opens and 0.3 s after the last edit (a wb::Timer).
//
// One instance serves one CodeEditor (one document at a time).

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <widgetbox/code.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/timer.hpp>

namespace code_ide {

class StarfallService final : public wb::code::LanguageService {
public:
    static constexpr double kPublishDelaySeconds = 0.3;

    explicit StarfallService(wb::Context& ctx) : ctx_(ctx) {}

    std::string_view name() const override { return "starfall-api"; }
    unsigned features() const override;
    void open(const std::shared_ptr<const wb::code::DocumentInfo>& doc, wb::code::DiagnosticSink& sink) override;
    void close(const wb::code::DocumentInfo& doc) override;
    std::string completionTriggers(const wb::code::DocumentInfo& doc) const override;
    void complete(const wb::code::CompletionRequest& r, wb::code::Reply<wb::code::CompletionResult> reply) override;
    void hover(const wb::code::Request& r, wb::code::Reply<std::optional<wb::code::HoverInfo>> reply) override;

private:
    void publish();

    wb::Context& ctx_;
    std::shared_ptr<const wb::code::DocumentInfo> doc_;
    wb::code::DiagnosticSink* sink_ = nullptr;
    wb::ScopedConnection changed_;
    wb::Timer timer_{ctx_};  // the publish debounce; last, so it goes before what publish() reads
};

}  // namespace code_ide
