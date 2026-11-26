// The LSP client's document sync (see lsp_sync.hpp).
#include "lsp_sync.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lsp_convert.hpp"
#include "lsp_rpc.hpp"
#include "widgetbox/code/uri.hpp"
#include "widgetbox/signal.hpp"

namespace wb::code::detail {

struct DocumentSync::Entry {
    struct Open {
        std::shared_ptr<const DocumentInfo> info;
        DiagnosticSink* sink = nullptr;
    };
    // The column (in UTF-16 units) of the last queued change's start, valid in the document at
    // `revision`: the next change's column is found from it.
    struct ColumnCache {
        bool valid = false;
        std::uint64_t revision = 0;
        std::size_t line = 0, column = 0, units = 0;
    };
    // One applied change, for mapping an older revision's lines forward.
    struct Logged {
        std::uint64_t revision = 0;
        TextPosition beforeStart, beforeEnd, afterEnd;
    };

    std::string uri, languageId;
    std::optional<std::string> path;  // uriToPath(uri), for publishes naming the uri differently
    std::shared_ptr<TextDocument> doc;
    std::uint64_t docId = 0;
    std::vector<Open> opens;    // on the bound document
    std::vector<Open> waiting;  // on other documents (served once the entry is rebound to theirs)
    // The bound document's last open closed while others wait: the next open binds the uri to
    // its document, else a posted job binds it to the first waiting one.
    bool unbound = false;
    bool announced = false;     // didOpen sent (or due: the version counted)
    std::uint64_t lastSeen = 0; // the last revision the queue (or the server) has
    bool full = false;          // the next flush sends the whole text
    Json changes = Json::array();
    std::size_t queuedBytes = 0;
    std::deque<std::pair<std::int64_t, std::uint64_t>> versions;  // version -> revision, oldest first
    std::deque<Logged> log;  // consecutive revisions, at most kMaxRevisionLag
    ColumnCache cache;
    // The last diagnostics delivered for the bound document, for an editor that joins later.
    std::vector<Diagnostic> published;
    std::uint64_t publishedRevision = 0;
    ScopedConnection adjustingConn, changedConn, resetConn;
};

namespace {

Json member(std::initializer_list<std::pair<std::string_view, Json>> members) {
    Json o = Json::object();
    for (const auto& [k, v] : members) o.set(std::string(k), v);
    return o;
}

// `p` (a position of the document before the change) in the document after it; a position inside
// the replaced text goes to the end of the inserted text.
TextPosition mapForward(TextPosition p, TextPosition beforeStart, TextPosition beforeEnd, TextPosition afterEnd) {
    if (p < beforeStart) return p;
    if (p >= beforeEnd) {
        if (p.line == beforeEnd.line) return {afterEnd.line, p.column - beforeEnd.column + afterEnd.column};
        return {p.line - beforeEnd.line + afterEnd.line, p.column};
    }
    return afterEnd;
}

}  // namespace

DocumentSync::DocumentSync(Context& ctx) : ctx_(ctx) {}

DocumentSync::~DocumentSync() {
    alive_.reset();
    if (timer_ != TimerId::Invalid) ctx_.cancelTimer(timer_);
}

DocumentSync::Entry* DocumentSync::find(const std::string& uri) {
    const auto it = entries_.find(uri);
    return it == entries_.end() ? nullptr : it->second.get();
}

// Binds the entry to doc's document (a new entry, or a rebind after the last open of the old one
// closed): fresh sync state, connections to the new document.
void DocumentSync::bind(Entry& e, const std::shared_ptr<const DocumentInfo>& doc) {
    e.unbound = false;
    e.languageId = doc->languageId;
    e.doc = doc->document;
    e.docId = e.doc->id();
    e.announced = false;
    e.full = false;
    e.changes = Json::array();
    e.queuedBytes = 0;
    e.versions.clear();
    e.log.clear();
    e.cache.valid = false;
    e.published.clear();
    e.publishedRevision = 0;
    e.adjustingConn = e.doc->adjusting.connect([this, &e](const TextChange& c) { onAdjusting(e, c); });
    e.changedConn = e.doc->changed.connect([this, &e](const TextChange& c) { onChanged(e, c); });
    e.resetConn = e.doc->reset.connect([this, &e] { onReset(e); });
}

void DocumentSync::open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink) {
    if (!doc || !doc->document) return;
    if (Entry* existing = find(doc->uri)) {
        if (existing->unbound) {
            // Reopened (setText, setDocument, a service re-added) right after the last close:
            // the uri follows this document, with the opens waiting on it.
            existing->opens.push_back({doc, &sink});
            rebind(*existing, doc);
        } else if (existing->docId == doc->document->id()) {
            existing->opens.push_back({doc, &sink});
            if (!existing->published.empty()) replay(*existing, sink);
        } else {
            existing->waiting.push_back({doc, &sink});
        }
        return;
    }
    auto entry = std::make_unique<Entry>();
    Entry& e = *entry;
    e.uri = doc->uri;
    e.path = uriToPath(e.uri);
    e.opens.push_back({doc, &sink});
    bind(e, doc);
    entries_.emplace(e.uri, std::move(entry));
    if (active_) announce(e);
}

void DocumentSync::close(const DocumentInfo& doc) {
    const auto it = entries_.find(doc.uri);
    if (it == entries_.end()) return;
    Entry& e = *it->second;
    const auto same = [&](const Entry::Open& o) { return o.info.get() == &doc; };
    if (const auto w = std::find_if(e.waiting.begin(), e.waiting.end(), same); w != e.waiting.end()) {
        e.waiting.erase(w);
        if (e.unbound && e.waiting.empty()) entries_.erase(it);
        return;
    }
    const auto open = std::find_if(e.opens.begin(), e.opens.end(), same);
    if (open == e.opens.end()) return;
    e.opens.erase(open);
    if (!e.opens.empty()) return;
    // The bound document's last close: its queue is dropped (no didChange), didClose goes out.
    if (e.announced && conn_) {
        if (active_ && openClose_) {
            conn_->notify("textDocument/didClose", member({{"textDocument", member({{"uri", e.uri}})}}));
        }
        conn_->closeUri(e.uri);
    }
    if (e.waiting.empty()) {
        entries_.erase(it);
        return;
    }
    // Opens wait on another document. A reopen in the same call (CodeEditor closes and opens
    // again after setText and setDocument) binds the uri to its document; otherwise, from the
    // next update, the uri follows the first waiting document.
    e.unbound = true;
    e.announced = false;
    e.changes = Json::array();
    e.queuedBytes = 0;
    e.full = false;
    e.adjustingConn.disconnect();
    e.changedConn.disconnect();
    e.resetConn.disconnect();
    ctx_.post([this, alive = std::weak_ptr<bool>(alive_), uri = e.uri] {
        if (alive.expired()) return;
        Entry* x = find(uri);
        if (!x || !x->unbound) return;
        const std::shared_ptr<const DocumentInfo> next = x->waiting.front().info;
        rebind(*x, next);
    });
}

// Binds an unbound entry to `doc`'s document: every waiting open on it joins, didOpen follows.
void DocumentSync::rebind(Entry& e, const std::shared_ptr<const DocumentInfo>& doc) {
    const std::uint64_t id = doc->document->id();
    std::vector<Entry::Open> still;
    for (Entry::Open& o : e.waiting) (o.info->document->id() == id ? e.opens : still).push_back(std::move(o));
    e.waiting = std::move(still);
    bind(e, doc);
    if (active_) announce(e);
}

void DocumentSync::start(RpcConnection& conn, int syncKind, bool openClose, bool utf8, std::size_t maxMessageBytes) {
    conn_ = &conn;
    sync_ = syncKind == 1 || syncKind == 2 ? syncKind : 0;
    openClose_ = openClose;
    utf8_ = utf8;
    maxMessageBytes_ = maxMessageBytes;
    active_ = true;
    for (auto& [uri, e] : entries_) announce(*e);
}

void DocumentSync::stop() {
    active_ = false;
    for (auto& [uri, e] : entries_) {
        e->full = false;
        e->changes = Json::array();
        e->queuedBytes = 0;
    }
    if (timer_ != TimerId::Invalid) {
        ctx_.cancelTimer(timer_);
        timer_ = TimerId::Invalid;
    }
}

void DocumentSync::announce(Entry& e) {
    if (!active_ || sync_ == 0 || e.announced || e.unbound) return;  // unbound: its bind announces
    const std::int64_t version = ++versions_[e.uri];
    e.announced = true;
    e.lastSeen = e.doc->revision();
    e.full = false;
    e.changes = Json::array();
    e.queuedBytes = 0;
    e.cache.valid = false;
    e.versions.clear();
    e.versions.emplace_back(version, e.lastSeen);
    conn_->openUri(e.uri);
    if (openClose_) {
        conn_->notify("textDocument/didOpen",
                      member({{"textDocument", member({{"uri", e.uri},
                                                       {"languageId", e.languageId},
                                                       {"version", version},
                                                       {"text", e.doc->text()}})}}));
    }
}

void DocumentSync::queueFull(Entry& e) {
    e.full = true;
    e.changes = Json::array();
    e.queuedBytes = 0;
    e.lastSeen = e.doc->revision();
    e.cache.valid = false;
}

// Before every changed handler (hosts use changed): the change is logged, and the flush is
// scheduled even if an earlier changed handler throws and hides the change from onChanged.
void DocumentSync::onAdjusting(Entry& e, const TextChange& c) {
    if (!e.log.empty() && e.log.back().revision + 1 != c.revision) e.log.clear();
    e.log.push_back({c.revision, c.before.start, c.before.end, c.after.end});
    if (e.log.size() > DiagnosticSink::kMaxRevisionLag) e.log.pop_front();
    if (e.announced && active_) schedule();
}

void DocumentSync::onChanged(Entry& e, const TextChange& c) {
    if (!e.announced || !active_) return;
    if (c.revision <= e.lastSeen) return;  // a full text queued meanwhile has it already
    if (e.full) {
        e.lastSeen = c.revision;
        return;
    }
    if (sync_ == 1 || c.revision != e.lastSeen + 1) {
        // Full sync, or a change missed (an earlier changed handler threw): the whole text.
        queueFull(e);
    } else {
        e.lastSeen = c.revision;
        e.queuedBytes += c.inserted.size() + kChangeOverheadBytes;
        const std::size_t limit =
            std::min(std::max(e.doc->length(), kMinFullTextBytes), std::max<std::size_t>(maxMessageBytes_ / 4, 1));
        if (e.queuedBytes > limit) {
            queueFull(e);  // the ranges would cost more than the text (or near the message limit)
        } else {
            e.changes.push(rangedChange(e, c));
        }
    }
    schedule();
}

void DocumentSync::onReset(Entry& e) {
    e.log.clear();
    if (!e.announced || !active_) return;
    queueFull(e);
    schedule();
}

// The change as LSP's TextDocumentContentChangeEvent: the start is the column of the new
// document (the prefix up to it is unchanged), the end follows from the removed text.
Json DocumentSync::rangedChange(Entry& e, const TextChange& c) {
    const TextPosition s = c.before.start;
    const std::string_view removed = c.removed;
    const std::size_t nl = removed.rfind('\n');
    const bool oneLine = nl == std::string_view::npos;
    // The units of the removed text on its last line (all of it when it has no line break).
    const std::string_view tail = oneLine ? removed : removed.substr(nl + 1);
    std::size_t tailUnits = tail.size();
    if (!utf8_) {
        tailUnits = utf16Units(tail);
        scanned_ += tail.size();
    }
    const std::size_t start = utf8_ ? s.column : startUnits(e, c, tailUnits, oneLine);
    const std::size_t endLine = oneLine ? s.line : c.before.end.line;
    const std::size_t endCharacter = oneLine ? start + tailUnits : tailUnits;
    return member({{"range", member({{"start", member({{"line", s.line}, {"character", start}})},
                                     {"end", member({{"line", endLine}, {"character", endCharacter}})}})},
                   {"text", c.inserted}});
}

// The UTF-16 column of the change's start, from the last change's when it was on the same line
// one revision ago (changes of one edit come last to first, typing goes left to right), so a
// burst of changes on a long line scans it about once; otherwise from the line's start.
std::size_t DocumentSync::startUnits(Entry& e, const TextChange& c, std::size_t removedUnits, bool removedOneLine) {
    const TextPosition s = c.before.start;
    Entry::ColumnCache& k = e.cache;
    std::optional<std::size_t> units;
    if (k.valid && k.revision + 1 == c.revision && k.line == s.line) {
        if (s.column >= k.column) {
            // The text from the cached point to the start precedes the change: unchanged.
            const std::string between = e.doc->text({{s.line, k.column}, s});
            scanned_ += between.size();
            units = k.units + utf16Units(between);
        } else if (removedOneLine && c.before.end.column <= k.column) {
            // The change lies before the cached point on its line: the text from its end to the
            // cached point is unchanged and now follows the inserted text.
            const TextPosition from = c.after.end;
            const TextPosition to{from.line, from.column + (k.column - c.before.end.column)};
            const std::string between = e.doc->text({from, to});
            scanned_ += between.size();
            const std::size_t gap = removedUnits + utf16Units(between);
            if (gap <= k.units) units = k.units - gap;
        }
    }
    if (!units) {
        units = e.doc->utf16Column(s);
        scanned_ += s.column;
    }
    k = {true, c.revision, s.line, s.column, *units};
    return *units;
}

void DocumentSync::schedule() {
    if (timer_ != TimerId::Invalid) return;
    timer_ = ctx_.addTimer(0, [this, alive = std::weak_ptr<bool>(alive_)] {
        if (alive.expired()) return;
        timer_ = TimerId::Invalid;
        flushAll();
    });
}

void DocumentSync::flush(Entry& e) {
    if (!e.announced || !active_) return;
    // A change this entry did not see (the last of an edit whose earlier handler threw).
    if (e.doc->revision() != e.lastSeen) queueFull(e);
    if (!e.full && e.changes.size() == 0) return;
    Json contentChanges = Json::array();
    if (e.full) {
        contentChanges.push(member({{"text", e.doc->text()}}));
    } else {
        contentChanges = std::move(e.changes);
    }
    e.changes = Json::array();
    e.queuedBytes = 0;
    e.full = false;
    const std::int64_t version = ++versions_[e.uri];
    e.versions.emplace_back(version, e.doc->revision());
    while (e.versions.size() > DiagnosticSink::kMaxRevisionLag + 1) e.versions.pop_front();
    conn_->notify("textDocument/didChange",
                  member({{"textDocument", member({{"uri", e.uri}, {"version", version}})},
                          {"contentChanges", std::move(contentChanges)}}));
}

void DocumentSync::flushAll() {
    for (auto& [uri, e] : entries_) flush(*e);
}

bool DocumentSync::prepareRequest(const DocumentInfo& doc) {
    Entry* e = find(doc.uri);
    if (!e || !doc.document || doc.document->id() != e->docId) return false;
    const bool opened = std::any_of(e->opens.begin(), e->opens.end(), [&](const Entry::Open& o) { return o.info.get() == &doc; });
    if (!opened) return false;
    flush(*e);
    return true;
}

namespace {
std::atomic<std::uint64_t> g_diagnosticUnits{0};
}

std::uint64_t diagnosticUnitsScanned() { return g_diagnosticUnits.load(std::memory_order_relaxed); }

// Every position of a publish (two per diagnostic object, in order), converted in one sweep per
// line: the positions are sorted by (line, character) and each line's text is read and walked
// once, so a publish costs O(the lines' lengths + positions log positions) in either encoding.
// With `since` (an older revision whose changes the log holds) a position is one of that
// revision's document: the line as given, the column found on that old line's text as it is now
// (its start mapped forward through the log), exact for a line that was not edited. Without it,
// a position of the current document (a line past the last: the end).
std::vector<TextPosition> DocumentSync::convertPositions(const Entry& e, const Json& diagnostics,
                                                         std::optional<std::uint64_t> since) const {
    struct Item {
        std::size_t line, character, slot;
    };
    std::vector<Item> items;
    for (const Json& d : diagnostics.asArray()) {
        if (d.type() != Json::Type::Object) continue;
        for (const char* end : {"start", "end"}) {
            const Json& pos = d["range"][end];
            items.push_back({lspNumber(pos["line"]), lspNumber(pos["character"]), items.size()});
        }
    }
    std::sort(items.begin(), items.end(), [](const Item& x, const Item& y) {
        return x.line != y.line ? x.line < y.line : x.character < y.character;
    });
    const TextDocument& doc = *e.doc;
    std::vector<TextPosition> out(items.size());
    std::string text;
    std::size_t i = 0;
    while (i < items.size()) {
        const std::size_t line = items[i].line;
        std::size_t j = i;
        while (j < items.size() && items[j].line == line) ++j;
        // Where that line's text starts now, and its current line.
        TextPosition at{line, 0};
        if (since) {
            for (const Entry::Logged& c : e.log)
                if (c.revision > *since) at = mapForward(at, c.beforeStart, c.beforeEnd, c.afterEnd);
        }
        if (at.line >= doc.lineCount()) {
            // Past the end: the document's end now; for an older revision as given (the sink
            // clamps it after mapping).
            for (std::size_t k = i; k < j; ++k)
                out[items[k].slot] = since ? TextPosition{line, items[k].character} : doc.endPosition();
            i = j;
            continue;
        }
        doc.lineText(at.line, text);
        const std::size_t from = std::min(at.column, text.size());
        std::size_t byte = from, units = 0;
        for (std::size_t k = i; k < j; ++k) {
            const std::size_t target = items[k].character;
            if (utf8_) {
                // Bytes: the target column, snapped back to its code point's first byte.
                std::size_t b = target > text.size() - from ? text.size() : from + target;
                while (b > from && b < text.size() && (static_cast<unsigned char>(text[b]) & 0xC0) == 0x80) --b;
                g_diagnosticUnits.fetch_add(b > byte ? b - byte : 0, std::memory_order_relaxed);
                byte = std::max(byte, b);
                out[items[k].slot] = {line, b - from};
            } else {
                // UTF-16 units, walked on from the previous target (a unit inside a surrogate
                // pair rounds down; past the end: the line's end).
                std::size_t walked = 0;
                while (byte < text.size()) {
                    const auto c = static_cast<unsigned char>(text[byte]);
                    const std::size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                    const std::size_t w = len == 4 ? 2 : 1;
                    if (units + w > target) break;
                    units += w;
                    byte += len;
                    walked += len;
                }
                g_diagnosticUnits.fetch_add(walked, std::memory_order_relaxed);
                out[items[k].slot] = {line, byte - from};
            }
        }
        g_diagnosticUnits.fetch_add(text.size() + (j - i), std::memory_order_relaxed);
        if (!since) {
            for (std::size_t k = i; k < j; ++k) out[items[k].slot] = doc.clamp({at.line, out[items[k].slot].column});
        }
        i = j;
    }
    return out;
}

void DocumentSync::publishDiagnostics(const Json& params) {
    const std::string uri(params["uri"].asString());
    Entry* found = find(uri);
    if (!found) {
        // A server may canonicalise the uri ("file:///c%3A/x" for "file:///C:/x"): compared as
        // paths, each entry's computed once when it was made.
        const std::optional<std::string> path = uriToPath(uri);
        if (!path) return;
        for (auto& [key, entry] : entries_) {
            if (entry->path == path) {
                found = entry.get();
                break;
            }
        }
        if (!found) return;
    }
    Entry& e = *found;
    if (!e.announced || e.versions.empty()) return;
    std::uint64_t revision = e.versions.back().second;
    const Json& version = params["version"];
    if (version.type() == Json::Type::Int || version.type() == Json::Type::Double) {
        const std::int64_t v = version.asInt();
        const auto known = std::find_if(e.versions.begin(), e.versions.end(), [v](const auto& p) { return p.first == v; });
        if (known == e.versions.end()) {
            ++stale_;  // older than the map's window (or a version never sent)
            return;
        }
        revision = known->second;
    }
    const std::uint64_t now = e.doc->revision();
    if (revision > now || now - revision > DiagnosticSink::kMaxRevisionLag) {
        ++stale_;  // the sink could not map it forward
        return;
    }
    const Json& diagnostics = params["diagnostics"];
    // The log covers every change since `revision`: positions in that revision's terms, mapped
    // forward by the sink. Otherwise (a reset or a missed change between): the current document.
    const bool logged = revision == now || (!e.log.empty() && e.log.front().revision <= revision + 1 &&
                                            e.log.back().revision == now);
    const std::optional<std::uint64_t> since = revision == now || !logged ? std::nullopt : std::optional(revision);
    const std::vector<Diagnostic> ds = toDiagnostics(diagnostics, convertPositions(e, diagnostics, since));
    if (!since) revision = now;
    deliver(e.uri, e.docId, ds, revision);
}

void DocumentSync::clearDiagnostics() {
    std::vector<std::pair<std::string, std::uint64_t>> uris;
    for (const auto& [uri, e] : entries_) uris.emplace_back(uri, e->docId);
    std::exception_ptr error;
    for (const auto& [uri, docId] : uris) {
        const auto it = entries_.find(uri);
        if (it == entries_.end() || it->second->docId != docId) continue;
        try {
            deliver(uri, docId, {}, it->second->doc->revision());
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (error) std::rethrow_exception(error);
}

// Publishes through every sink open on the uri's bound document now. A sink's publish runs host
// code (the editor's diagnosticsChanged), which may close documents or remove the client: each
// sink is looked up again before its call, and the first exception is rethrown after the others.
// An editor joining an entry whose document has diagnostics gets them from the next update
// (not inside open(): that is the editor's addService), while the document is still at their
// revision: its own change log starts at its opening, so it could not map older ones forward.
// After an edit the server's next publish reaches every open.
void DocumentSync::replay(Entry& e, DiagnosticSink& sink) {
    ctx_.post([this, alive = std::weak_ptr<bool>(alive_), uri = e.uri, docId = e.docId, s = &sink] {
        if (alive.expired()) return;
        Entry* x = find(uri);
        if (!x || x->docId != docId || x->published.empty()) return;
        if (x->publishedRevision != x->doc->revision()) return;
        if (std::none_of(x->opens.begin(), x->opens.end(), [s](const Entry::Open& o) { return o.sink == s; }))
            return;  // closed again first
        s->publish(x->published, x->publishedRevision);
    });
}

void DocumentSync::deliver(const std::string& uri, std::uint64_t docId, const std::vector<Diagnostic>& ds,
                           std::uint64_t revision) {
    std::vector<DiagnosticSink*> sinks;
    if (const auto it = entries_.find(uri); it != entries_.end() && it->second->docId == docId) {
        it->second->published = ds;
        it->second->publishedRevision = revision;
        for (const Entry::Open& o : it->second->opens) sinks.push_back(o.sink);
    }
    const std::weak_ptr<bool> alive = alive_;
    std::exception_ptr error;
    for (DiagnosticSink* sink : sinks) {
        if (alive.expired()) break;
        const auto it = entries_.find(uri);
        if (it == entries_.end() || it->second->docId != docId) break;
        const auto& opens = it->second->opens;
        if (std::none_of(opens.begin(), opens.end(), [&](const Entry::Open& o) { return o.sink == sink; })) continue;
        try {
            sink->publish(ds, revision);
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    }
    if (error) std::rethrow_exception(error);
}

}  // namespace wb::code::detail
