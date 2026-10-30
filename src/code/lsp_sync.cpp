// The LSP client's document sync (see lsp_sync.hpp).
#include "lsp_sync.hpp"

#include <algorithm>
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

    std::string uri, languageId;
    std::shared_ptr<TextDocument> doc;
    std::uint64_t docId = 0;
    std::vector<Open> opens;
    bool announced = false;     // didOpen sent (or due: the version counted)
    std::uint64_t lastSeen = 0; // the last revision the queue (or the server) has
    bool full = false;          // the next flush sends the whole text
    Json changes = Json::array();
    std::deque<std::pair<std::int64_t, std::uint64_t>> versions;  // version -> revision, oldest first
    ColumnCache cache;
    ScopedConnection changedConn, resetConn;
};

namespace {

Json member(std::initializer_list<std::pair<std::string_view, Json>> members) {
    Json o = Json::object();
    for (const auto& [k, v] : members) o.set(std::string(k), v);
    return o;
}

}  // namespace

DocumentSync::DocumentSync(Context& ctx) : ctx_(ctx) {}

DocumentSync::~DocumentSync() {
    alive_.reset();
    if (timer_ != TimerId::Invalid) ctx_.cancelTimer(timer_);
}

bool DocumentSync::serves(const DocumentInfo& doc) const {
    const auto it = entries_.find(doc.uri);
    if (it == entries_.end()) return true;
    return doc.document && doc.document->id() == it->second->docId;
}

void DocumentSync::open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink) {
    if (!doc || !doc->document) return;
    const auto it = entries_.find(doc->uri);
    if (it != entries_.end()) {
        Entry& e = *it->second;
        if (e.docId == doc->document->id()) e.opens.push_back({doc, &sink});
        return;
    }
    auto entry = std::make_unique<Entry>();
    Entry& e = *entry;
    e.uri = doc->uri;
    e.languageId = doc->languageId;
    e.doc = doc->document;
    e.docId = e.doc->id();
    e.opens.push_back({doc, &sink});
    e.changedConn = e.doc->changed.connect([this, &e](const TextChange& c) { onChanged(e, c); });
    e.resetConn = e.doc->reset.connect([this, &e] { onReset(e); });
    entries_.emplace(e.uri, std::move(entry));
    if (active_) announce(e);
}

void DocumentSync::close(const DocumentInfo& doc) {
    const auto it = entries_.find(doc.uri);
    if (it == entries_.end()) return;
    Entry& e = *it->second;
    const auto open = std::find_if(e.opens.begin(), e.opens.end(), [&](const Entry::Open& o) { return o.info.get() == &doc; });
    if (open == e.opens.end()) return;
    e.opens.erase(open);
    if (!e.opens.empty()) return;
    // The last close: the queue is dropped (no didChange), didClose goes out.
    if (e.announced && conn_) {
        if (active_ && openClose_) {
            conn_->notify("textDocument/didClose", member({{"textDocument", member({{"uri", e.uri}})}}));
        }
        conn_->closeUri(e.uri);
    }
    entries_.erase(it);
}

void DocumentSync::start(RpcConnection& conn, int syncKind, bool openClose, bool utf8) {
    conn_ = &conn;
    sync_ = syncKind == 1 || syncKind == 2 ? syncKind : 0;
    openClose_ = openClose;
    utf8_ = utf8;
    active_ = true;
    for (auto& [uri, e] : entries_) announce(*e);
}

void DocumentSync::stop() {
    active_ = false;
    for (auto& [uri, e] : entries_) {
        e->full = false;
        e->changes = Json::array();
    }
    if (timer_ != TimerId::Invalid) {
        ctx_.cancelTimer(timer_);
        timer_ = TimerId::Invalid;
    }
}

void DocumentSync::announce(Entry& e) {
    if (!active_ || sync_ == 0 || e.announced) return;
    const std::int64_t version = ++versions_[e.uri];
    e.announced = true;
    e.lastSeen = e.doc->revision();
    e.full = false;
    e.changes = Json::array();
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
    e.lastSeen = e.doc->revision();
    e.cache.valid = false;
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
        e.changes.push(rangedChange(e, c));
    }
    schedule();
}

void DocumentSync::onReset(Entry& e) {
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
    const auto it = entries_.find(doc.uri);
    if (it == entries_.end() || !doc.document || doc.document->id() != it->second->docId) return false;
    Entry& e = *it->second;
    const bool opened = std::any_of(e.opens.begin(), e.opens.end(), [&](const Entry::Open& o) { return o.info.get() == &doc; });
    if (!opened) return false;
    flush(e);
    return true;
}

void DocumentSync::publishDiagnostics(const Json& params) {
    const auto it = entries_.find(std::string(params["uri"].asString()));
    if (it == entries_.end()) return;
    Entry& e = *it->second;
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
    const std::vector<Diagnostic> ds = toDiagnostics(*e.doc, params["diagnostics"], utf8_);
    deliver(e.uri, e.docId, ds, revision);
}

void DocumentSync::clearDiagnostics() {
    std::vector<std::pair<std::string, std::uint64_t>> uris;
    for (const auto& [uri, e] : entries_) uris.emplace_back(uri, e->docId);
    for (const auto& [uri, docId] : uris) {
        const auto it = entries_.find(uri);
        if (it == entries_.end() || it->second->docId != docId) continue;
        deliver(uri, docId, {}, it->second->doc->revision());
    }
}

// Publishes through every sink open on the uri now. A sink's publish runs host code (the
// editor's diagnosticsChanged), which may close documents or remove the client: each sink is
// looked up again before its call, and the first exception is rethrown after the others.
void DocumentSync::deliver(const std::string& uri, std::uint64_t docId, const std::vector<Diagnostic>& ds,
                           std::uint64_t revision) {
    std::vector<DiagnosticSink*> sinks;
    if (const auto it = entries_.find(uri); it != entries_.end())
        for (const Entry::Open& o : it->second->opens) sinks.push_back(o.sink);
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
