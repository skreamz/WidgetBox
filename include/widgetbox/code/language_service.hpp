#pragma once
/// @file
/// widgetbox::code language services: the interface through which a host (or LspClient)
/// adds completion, hover, signature help, go-to-definition, formatting and diagnostics to a
/// CodeEditor, and the data they exchange.
///
/// Services are asynchronous: each request carries a Reply the service calls later (or never, or
/// from inside the request), on the UI thread. A Reply goes stale when its answer can no longer
/// be used (see Reply), and a stale or second call does nothing, so a service never needs to know
/// what the editor did meanwhile.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/text_document.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// LSP's severities (and numbering).
enum class Severity : std::uint8_t { Error = 1, Warning, Information, Hint };

/// A diagnostic of a document range. `source` (the tool, "clang") and `code` (its id, "E1") are
/// optional and shown after the message.
struct Diagnostic {
    TextRange range{};
    Severity severity = Severity::Error;
    std::string message{}, source{}, code{};
    friend bool operator==(const Diagnostic&, const Diagnostic&) = default;
};

/// LSP's completion item kinds (and numbering).
enum class CompletionKind : std::uint8_t {
    Text = 1, Method, Function, Constructor, Field, Variable, Class, Interface, Module, Property, Unit, Value,
    Enum, Keyword, Snippet, Color, File, Reference, Folder, EnumMember, Constant, Struct, Event, Operator,
    TypeParameter
};

/// A completion candidate. `insertText` empty means `label`; `snippet` marks it as LSP snippet
/// syntax; `range` nullopt means the identifier before the caret; `additionalEdits` are applied
/// with it (an import, say).
struct CompletionItem {
    std::string label{}, detail{}, documentation{}, filterText{}, sortText{}, insertText{};
    bool snippet = false;
    std::optional<TextRange> range{};
    std::vector<TextReplace> additionalEdits{};
    CompletionKind kind = CompletionKind::Text;
};

/// A completion answer; `incomplete` asks the editor to ask again as typing goes on.
struct CompletionResult {
    std::vector<CompletionItem> items{};
    bool incomplete = false;
};

/// A part of a text that is code: the bytes [begin, end). Every line it reaches into counts as code as a whole.
struct CodePart {
    std::size_t begin = 0;  ///< its first byte
    std::size_t end = 0;    ///< the byte after its last
    /// Equal when both fields are.
    friend bool operator==(const CodePart&, const CodePart&) = default;
};

/// A hover answer: plain text; a non-empty `language` names a lexer for a code-only hover. `codeParts` lists
/// what is code in a text that also has prose, such as a declaration above its description: those lines read from
/// the left, whatever letters they hold, and the others as their own letters do. Nothing else about
/// them looks different.
struct HoverInfo {
    std::string text{}, language{};
    std::optional<TextRange> range{};
    std::vector<CodePart> codeParts{};  ///< the parts of `text` that are code
};

/// One parameter of a signature: the byte range [begin, end) of its text in the signature's label.
/// `documentationCode` lists the parts of its documentation that are code, as HoverInfo::codeParts.
struct ParameterInfo {
    std::size_t begin = 0, end = 0;
    std::string documentation{};
    std::vector<CodePart> documentationCode{};  ///< the parts of `documentation` that are code
};

/// One signature of a signature-help answer: its label, its documentation and its parameters.
/// `documentationCode` lists the parts of the documentation that are code, as HoverInfo::codeParts.
struct SignatureInfo {
    std::string label{}, documentation{};
    std::vector<ParameterInfo> parameters{};
    std::vector<CodePart> documentationCode{};  ///< the parts of `documentation` that are code
};

/// A signature-help answer: the signatures, and which signature and parameter to highlight. An
/// index out of range shows the first signature, or no parameter highlighted.
struct SignatureHelpInfo {
    std::vector<SignatureInfo> signatures{};
    std::size_t activeSignature = 0, activeParameter = 0;
};

/// The units of a Location's columns: UTF-8 bytes, as every TextRange of this interface, or
/// UTF-16 code units (LSP's default position encoding).
enum class ColumnUnits : std::uint8_t { Utf8Bytes, Utf16 };

/// A place in a document, by uri. `columns` says what range's columns count: Utf8Bytes (the
/// default) everywhere a service can convert, and Utf16 only for a range in a document the
/// service could not convert (another uri it has not loaded, as an LSP client answering with
/// the server's UTF-16 positions). CodeEditor converts a Utf16 location in its own document
/// (TextDocument::fromUtf16) before definitionsFound and the jump; one in another document
/// reaches definitionsFound and definitionRequested as given, so the host converts it with
/// fromUtf16 once it has opened that document.
struct Location {
    std::string uri{};
    TextRange range{};
    ColumnUnits columns = ColumnUnits::Utf8Bytes;
};

/// The document a service is opened on: its uri, language id (a lexer's name(), the LSP language
/// id), the document itself (subscribe to its changed for incremental sync; its revision() is a
/// Request's), and the TextEdit's indentation (tabSize: indentWidth() with spaces, else
/// tabWidth()). A CodeEditor makes a new one for every document it opens (setText and setDocument
/// included), so services may key their state by its address.
struct DocumentInfo {
    std::string uri{}, languageId{};
    std::shared_ptr<TextDocument> document{};
    int tabSize = 4;
    bool insertSpaces = true;
};

/// Why completion was asked: by command or an identifier character (Invoked), by one of the
/// service's completionTriggers (Character), or because the last answer was incomplete.
enum class TriggerKind : std::uint8_t { Invoked, Character, Incomplete };

/// A request at `position` of `doc` as it was at `revision` (TextDocument::revision()).
struct Request {
    std::shared_ptr<const DocumentInfo> doc{};
    std::uint64_t revision = 0;
    TextPosition position{};
};

/// A completion Request: what triggered it, and the character typed when that was a
/// completionTriggers character.
struct CompletionRequest : Request {
    TriggerKind trigger = TriggerKind::Invoked;
    std::string triggerCharacter{};
};

namespace detail {

// A Reply's shared state: the editor sets `deliver` when it makes the request and clears it when
// the reply goes stale; `done` is set by the first call. `onStale` is the service's (see
// Reply::onStale): the editor takes it out and calls it when it clears `deliver`; the first call
// drops it.
template <class T>
struct ReplySlot {
    std::function<void(T&&)> deliver;
    bool done = false;
    std::function<void()> onStale;
};

}  // namespace detail

/// The callback a request hands its service. Copyable; every copy shares one state, owned with
/// the editor. The first call delivers the answer (from inside the request too); a second call,
/// a call after the reply went stale, or a call on a default-constructed Reply does nothing. A
/// reply goes stale when its answer can no longer be used: a newer request of the same kind (to
/// the same service), the caret or the document moving on as the feature's rule says (a document
/// replaced always), the service removed, or the editor or its TextEdit gone. UI thread only (a
/// service answering from another thread posts to the UI thread first).
template <class T>
class Reply {
public:
    Reply() = default;
    explicit Reply(std::shared_ptr<detail::ReplySlot<T>> slot) : slot_(std::move(slot)) {}

    void operator()(T value) const {
        const std::shared_ptr<detail::ReplySlot<T>> s = slot_;  // this Reply may go during the call
        if (!s || s->done || !s->deliver) return;
        s->done = true;
        const std::function<void(T&&)> fn = std::move(s->deliver);
        s->deliver = nullptr;
        s->onStale = nullptr;  // answered: it never goes stale
        fn(std::move(value));
    }
    /// Whether calling it would do nothing (answered, stale, or empty).
    bool stale() const { return !slot_ || slot_->done || !slot_->deliver; }
    /// Sets the callback the editor calls once, on the UI thread, when this reply goes stale for any
    /// reason (a newer request, the caret or document moving on, the service removed, the editor
    /// or its TextEdit gone), so a service can cancel exactly this request (LSP $/cancelRequest).
    /// It is never called for a reply that was answered. On a reply that is stale already (and not
    /// answered: a default Reply too) it is called at once; on an answered one it is dropped. A
    /// later call replaces an earlier callback. The editor calls it from its own calls and
    /// handlers (after its state is consistent), or, when a document change or reset (setText,
    /// a replacement seen in a change) made the reply stale, after the edit call: from a job
    /// posted to the Context, or first thing in the editor's next call or handler, whichever comes
    /// first (never inside TextDocument::changed or reset). So it may re-enter the editor and
    /// edit. An exception from it propagates from that call (or Context::update), except while
    /// the editor or its TextEdit is being destroyed, where it is dropped.
    void onStale(std::function<void()> fn) const {
        if (!fn) return;
        if (slot_ && slot_->done) return;
        if (!slot_ || !slot_->deliver) return fn();
        slot_->onStale = std::move(fn);
    }

private:
    std::shared_ptr<detail::ReplySlot<T>> slot_;
};

/// The features a service offers (LanguageService::features, a bit set).
enum Feature : unsigned {
    FeatureCompletion = 1,
    FeatureHover = 2,
    FeatureSignatureHelp = 4,
    FeatureDefinition = 8,
    FeatureDiagnostics = 16,
    FeatureFormatting = 32
};

/// Where a service publishes its diagnostics for one document: one per service and document, UI
/// thread only. Each call replaces that service's diagnostics for the document (an empty list
/// clears them). Valid from LanguageService::open until close returns.
///
/// `revision` is the document's TextDocument::revision() the diagnostics were computed for. The
/// editor maps older ones forward through the changes made since (kept for the last
/// kMaxRevisionLag changes; older ones, and revisions from before the document was opened, are
/// dropped), and keeps a publish made while a change is still being delivered (from a changed
/// handler that ran before the editor's own; any revision) until the end of that edit call. A revision past the
/// document's is dropped.
class DiagnosticSink {
public:
    /// The most changes a publish may lag behind the document and still be mapped forward.
    static constexpr std::size_t kMaxRevisionLag = 256;
    virtual ~DiagnosticSink() = default;
    virtual void publish(std::vector<Diagnostic> diagnostics, std::uint64_t revision) = 0;
};

/// A source of language intelligence for the documents a CodeEditor shows. Every member may be
/// called again at any time and is host code (it may throw, re-enter the editor, or destroy it):
/// the editor reads features() and the trigger strings at each decision (each typed character,
/// key, click and menu), never caching them, so a service may change them (an LSP client offers
/// nothing until its server runs). Diagnostics are accepted through the sink whatever features()
/// says.
class LanguageService {
public:
    virtual ~LanguageService();
    /// A short name for messages and logs.
    virtual std::string_view name() const = 0;
    /// The Feature bits this service answers now.
    virtual unsigned features() const = 0;
    /// Whether it serves this document (default: every one); asked at each open.
    virtual bool handles(const DocumentInfo&) const;
    /// The document is shown: diagnostics go to `sink` until close.
    virtual void open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink);
    /// The document is no longer shown (replaced, the service removed, the editor gone).
    virtual void close(const DocumentInfo& doc);
    /// Characters that ask for completion (".", "::" as ":"), and that ask for signature help
    /// (default "(,").
    virtual std::string completionTriggers(const DocumentInfo& doc) const;
    virtual std::string signatureTriggers(const DocumentInfo& doc) const;
    virtual void complete(const CompletionRequest& request, Reply<CompletionResult> reply);
    virtual void hover(const Request& request, Reply<std::optional<HoverInfo>> reply);
    virtual void signatureHelp(const Request& request, Reply<std::optional<SignatureHelpInfo>> reply);
    virtual void definition(const Request& request, Reply<std::vector<Location>> reply);
    virtual void format(const Request& request, Reply<std::vector<TextReplace>> reply);
};

/// @}

}  // namespace wb::code
