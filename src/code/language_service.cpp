// LanguageService's defaults (out of line, so its vtable has one home).
#include "widgetbox/code/language_service.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wb::code {

LanguageService::~LanguageService() = default;

bool LanguageService::handles(const DocumentInfo&) const { return true; }

void LanguageService::open(const std::shared_ptr<const DocumentInfo>&, DiagnosticSink&) {}

void LanguageService::close(const DocumentInfo&) {}

std::string LanguageService::completionTriggers(const DocumentInfo&) const { return {}; }

std::string LanguageService::signatureTriggers(const DocumentInfo&) const { return "(,"; }

void LanguageService::complete(const CompletionRequest&, Reply<CompletionResult>) {}

void LanguageService::hover(const Request&, Reply<std::optional<HoverInfo>>) {}

void LanguageService::signatureHelp(const Request&, Reply<std::optional<SignatureHelpInfo>>) {}

void LanguageService::definition(const Request&, Reply<std::vector<Location>>) {}

void LanguageService::format(const Request&, Reply<std::vector<TextReplace>>) {}

}  // namespace wb::code
