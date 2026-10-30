#pragma once
// The LSP client's document sync (internal; Decisions "Document sync"): didOpen, didChange and
// didClose per uri, incremental ranges in the negotiated encoding, versions, and the
// publishDiagnostics that come back. UI thread only: it reads documents and calls sinks.
//
// One entry per uri, bound to one TextDocument (by id()) and shared by every open of that uri
// (several CodeEditors on one document), each with its own sink; every publish goes to every
// sink. A uri open on another TextDocument is not served (serves() is false). The last close
// drops the queued changes and sends didClose; an open sends didOpen with the current text and
// the uri's next version (the counter outlives the entry, so versions strictly increase per uri).
// Changes are queued in emission order from the document's changed signal and flushed as one
// didChange on a 0-delay Context timer, or before a request (prepareRequest). A change whose
// revision does not follow the last one queued (an earlier changed handler threw), a reset
// (setText), or a document whose revision moved past the last change seen at a flush, sends the
// whole text instead. Each flush records version -> revision, for the last
// DiagnosticSink::kMaxRevisionLag + 1 versions, so a publish for an older version is published
// with its revision and mapped forward by the sink.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/code/json.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/context.hpp"

namespace wb::code::detail {

class RpcConnection;

class DocumentSync {
public:
    explicit DocumentSync(Context& ctx);
    // Cancels the flush timer and disconnects from every document; sends nothing.
    ~DocumentSync();
    DocumentSync(const DocumentSync&) = delete;
    DocumentSync& operator=(const DocumentSync&) = delete;

    // False when doc's uri is open on a different TextDocument.
    bool serves(const DocumentInfo& doc) const;
    // LanguageService::open and close. An open of a uri bound to another document is ignored.
    void open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink);
    void close(const DocumentInfo& doc);
    // The server runs: the negotiated textDocumentSync (0 none: nothing is ever sent; 1 full;
    // 2 incremental), openClose and encoding. Every document opened meanwhile gets its didOpen.
    void start(RpcConnection& conn, int syncKind, bool openClose, bool utf8);
    // No more sync messages (shutdown or failure): queued changes are dropped.
    void stop();
    // Before a request on `doc`: flushes that document's queue (with the revision check). False
    // when `doc` is not open on the document its uri is bound to.
    bool prepareRequest(const DocumentInfo& doc);
    // textDocument/publishDiagnostics' params: converted against the current document and
    // published through every sink of the uri with the revision its version maps to (no version:
    // the last flush's). A version the map no longer knows, or a revision lagging the document by
    // more than kMaxRevisionLag changes, is dropped and counted stale.
    void publishDiagnostics(const Json& params);
    // Publishes an empty list to every open sink (the client stopped or failed).
    void clearDiagnostics();

    bool utf8() const { return utf8_; }
    std::uint64_t stale() const { return stale_; }
    std::uint64_t unitsScanned() const { return scanned_; }

private:
    struct Entry;
    void announce(Entry& e);
    void onChanged(Entry& e, const TextChange& c);
    void onReset(Entry& e);
    void queueFull(Entry& e);
    Json rangedChange(Entry& e, const TextChange& c);
    std::size_t startUnits(Entry& e, const TextChange& c, std::size_t removedUnits, bool removedOneLine);
    void schedule();
    void flush(Entry& e);
    void flushAll();
    void deliver(const std::string& uri, std::uint64_t docId, const std::vector<Diagnostic>& ds,
                 std::uint64_t revision);

    Context& ctx_;
    RpcConnection* conn_ = nullptr;
    bool active_ = false;
    int sync_ = 0;
    bool openClose_ = false;
    bool utf8_ = false;
    std::map<std::string, std::unique_ptr<Entry>> entries_;
    std::map<std::string, std::int64_t> versions_;  // the last version sent per uri
    TimerId timer_ = TimerId::Invalid;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::uint64_t stale_ = 0, scanned_ = 0;
};

}  // namespace wb::code::detail
