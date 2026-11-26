#pragma once
// The LSP client's document sync (internal; Decisions "Document sync"): didOpen, didChange and
// didClose per uri, incremental ranges in the negotiated encoding, versions, and the
// publishDiagnostics that come back. UI thread only: it reads documents and calls sinks.
//
// One entry per uri, bound to one TextDocument (by id()) and shared by every open of that uri
// on that document (several CodeEditors on one document), each with its own sink; every publish
// goes to every sink of the bound document. An open of the uri on another TextDocument waits:
// it gets no sync, no request and no diagnostics while the uri is bound to the first document.
// When the bound document's last open closes, didClose is sent and, if opens wait, the uri is
// bound to the document of the next open (CodeEditor reopens at once after setText and
// setDocument), or else, from the next update (a posted job), to the first waiting document;
// either way every waiting open on that document joins and didOpen is sent for it. So two
// editors on one document that both switch to a new one stay served.
// didClose goes out only when the uri's last open closes. An open sends didOpen with the current
// text and the uri's next version (the counter outlives the entry, so versions strictly
// increase per uri).
//
// Changes are queued in emission order from the document's changed signal and flushed as one
// didChange on a 0-delay Context timer, or before a request (prepareRequest). The flush is also
// scheduled from the document's adjusting signal, so a change an earlier changed handler hid
// still gets flushed. The whole text is sent instead of ranges after a change whose revision
// does not follow the last one queued (an earlier changed handler threw), a reset (setText), a
// document whose revision moved past the last change seen at a flush, or once the queued
// changes' bytes pass the document's size (at least kMinFullTextBytes) or a quarter of
// maxMessageBytes, whichever is less. Each flush records version -> revision, for the last
// DiagnosticSink::kMaxRevisionLag + 1 versions.
//
// A publish for an older version is published with the revision its version maps to, so the
// sink maps it forward through the edits since: its lines are given in that revision's terms and
// its columns are converted on the text of that old line as it is now (found through a log of
// the changes since), so text that was not edited lands exactly and only edited lines are
// approximate. Without a complete log (a reset or a missed change in between) it is converted
// against the current document and published for the current revision.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "widgetbox/code/json.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/context.hpp"

namespace wb::code::detail {

class RpcConnection;

class DocumentSync {
public:
    // The queue of ranged changes is replaced by the full text past the document's size, but
    // never below this many bytes (a few ranged changes to a short document stay ranged).
    static constexpr std::size_t kMinFullTextBytes = 4096;
    // The bytes one ranged change costs besides its inserted text (its JSON).
    static constexpr std::size_t kChangeOverheadBytes = 64;

    explicit DocumentSync(Context& ctx);
    // Cancels the flush timer and disconnects from every document; sends nothing.
    ~DocumentSync();
    DocumentSync(const DocumentSync&) = delete;
    DocumentSync& operator=(const DocumentSync&) = delete;

    // LanguageService::open and close (an open on another document than the uri's waits).
    void open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink);
    void close(const DocumentInfo& doc);
    // The server runs: the negotiated textDocumentSync (0 none: nothing is ever sent; 1 full;
    // 2 incremental), openClose, encoding and message limit. Every document opened meanwhile
    // gets its didOpen.
    void start(RpcConnection& conn, int syncKind, bool openClose, bool utf8, std::size_t maxMessageBytes);
    // No more sync messages (shutdown or failure): queued changes are dropped.
    void stop();
    // Before a request on `doc`: flushes that document's queue (with the revision check). False
    // when `doc` is not open on the document its uri is bound to (a waiting open).
    bool prepareRequest(const DocumentInfo& doc);
    // textDocument/publishDiagnostics' params, for the uri (compared exactly, else as paths:
    // percent-decoded, the drive letter in any case). A version the map no longer knows, or a
    // revision lagging the document by more than kMaxRevisionLag changes, is dropped and
    // counted stale.
    void publishDiagnostics(const Json& params);
    // Publishes an empty list to every sink of a bound document (the client stopped or failed).
    void clearDiagnostics();

    bool utf8() const { return utf8_; }
    std::uint64_t stale() const { return stale_; }
    std::uint64_t unitsScanned() const { return scanned_; }

private:
    struct Entry;
    Entry* find(const std::string& uri);
    void bind(Entry& e, const std::shared_ptr<const DocumentInfo>& doc);
    void rebind(Entry& e, const std::shared_ptr<const DocumentInfo>& doc);
    void announce(Entry& e);
    void onAdjusting(Entry& e, const TextChange& c);
    void onChanged(Entry& e, const TextChange& c);
    void onReset(Entry& e);
    void queueFull(Entry& e);
    Json rangedChange(Entry& e, const TextChange& c);
    std::size_t startUnits(Entry& e, const TextChange& c, std::size_t removedUnits, bool removedOneLine);
    std::vector<TextPosition> convertPositions(const Entry& e, const Json& diagnostics,
                                               std::optional<std::uint64_t> since) const;
    void schedule();
    void flush(Entry& e);
    void flushAll();
    void deliver(const std::string& uri, std::uint64_t docId, const std::vector<Diagnostic>& ds,
                 std::uint64_t revision);
    void replay(Entry& e, DiagnosticSink& sink);

    Context& ctx_;
    RpcConnection* conn_ = nullptr;
    bool active_ = false;
    int sync_ = 0;
    bool openClose_ = false;
    bool utf8_ = false;
    std::size_t maxMessageBytes_ = 0;
    std::map<std::string, std::unique_ptr<Entry>> entries_;
    std::map<std::string, std::int64_t> versions_;  // the last version sent per uri
    TimerId timer_ = TimerId::Invalid;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::uint64_t stale_ = 0, scanned_ = 0;
};

// Test hook (process-wide, relaxed): the bytes read and walked converting published diagnostic
// positions (each line's text once, plus one per position).
std::uint64_t diagnosticUnitsScanned();

}  // namespace wb::code::detail
