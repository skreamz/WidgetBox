#include "fake_lsp_server.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <optional>
#include <utility>

namespace wb::code::test {

namespace {

Json response(const Json& id, Json result) {
    Json r = Json::object();
    r.set("jsonrpc", "2.0");
    r.set("id", id);
    r.set("result", std::move(result));
    return r;
}

Json errorResponse(const Json& id, int code, std::string message) {
    Json e = Json::object();
    e.set("code", code);
    e.set("message", std::move(message));
    Json r = Json::object();
    r.set("jsonrpc", "2.0");
    r.set("id", id);
    r.set("error", std::move(e));
    return r;
}

Json notification(std::string method, Json params) {
    Json n = Json::object();
    n.set("jsonrpc", "2.0");
    n.set("method", std::move(method));
    n.set("params", std::move(params));
    return n;
}

Json logMessage(int type, std::string text) {
    Json p = Json::object();
    p.set("type", type);
    p.set("message", std::move(text));
    return notification("window/logMessage", std::move(p));
}

Json range(int line, int c0, int c1) {
    Json s = Json::object();
    s.set("line", line);
    s.set("character", c0);
    Json e = Json::object();
    e.set("line", line);
    e.set("character", c1);
    Json r = Json::object();
    r.set("start", std::move(s));
    r.set("end", std::move(e));
    return r;
}

Json publish(std::string_view uri, std::int64_t version, Json diagnostics) {
    Json p = Json::object();
    p.set("uri", uri);
    p.set("version", version);
    p.set("diagnostics", std::move(diagnostics));
    return notification("textDocument/publishDiagnostics", std::move(p));
}

// The byte offset of an LSP position in `text`, its character counted in UTF-16 units or bytes
// (a line past the last: the end; a character past the line's end: the line's end).
std::size_t offsetOf(std::string_view text, std::int64_t line, std::int64_t character, bool utf8) {
    std::size_t at = 0;
    for (std::int64_t l = 0; l < line; ++l) {
        const std::size_t nl = text.find('\n', at);
        if (nl == std::string_view::npos) return text.size();
        at = nl + 1;
    }
    std::int64_t units = 0;
    while (at < text.size() && text[at] != '\n' && units < character) {
        const auto b = static_cast<unsigned char>(text[at]);
        const std::size_t len = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
        units += utf8 ? static_cast<std::int64_t>(len) : (len == 4 ? 2 : 1);
        at += len;
    }
    return std::min(at, text.size());
}

// The LSP character of byte `at` on its line.
std::int64_t characterOf(std::string_view text, std::size_t lineStart, std::size_t at, bool utf8) {
    if (utf8) return static_cast<std::int64_t>(at - lineStart);
    std::int64_t units = 0;
    for (std::size_t i = lineStart; i < at; ++i) {
        const auto b = static_cast<unsigned char>(text[i]);
        if ((b & 0xC0) != 0x80) units += b >= 0xF0 ? 2 : 1;
    }
    return units;
}

bool isIdent(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

std::size_t lineStartOf(std::string_view text, std::size_t at) {
    const std::size_t nl = at == 0 ? std::string_view::npos : text.rfind('\n', at - 1);
    return nl == std::string_view::npos ? 0 : nl + 1;
}

}  // namespace

void FakeLspServer::applyChange(std::string& text, const Json& change) const {
    const Json* r = change.find("range");
    if (!r) {
        text = std::string(change["text"].asString());
        return;
    }
    const bool utf8 = opt_.encoding == "utf-8";
    const Json& s = (*r)["start"];
    const Json& e = (*r)["end"];
    const std::size_t a = offsetOf(text, s["line"].asInt(), s["character"].asInt(), utf8);
    const std::size_t b = std::max(a, offsetOf(text, e["line"].asInt(), e["character"].asInt(), utf8));
    text.replace(a, b - a, change["text"].asString());
}

void FakeLspServer::publishBadWords(const std::string& uri, std::string& out) const {
    if (opt_.mode != "normal") return;
    const std::string& text = mirror_.at(uri);
    const bool utf8 = opt_.encoding == "utf-8";
    Json diagnostics = Json::array();
    std::size_t lineStart = 0;
    std::int64_t line = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            ++line;
            lineStart = i + 1;
            continue;
        }
        if (text.compare(i, 3, "bad") != 0) continue;
        const std::int64_t c0 = characterOf(text, lineStart, i, utf8);
        Json d = Json::object();
        d.set("range", range(static_cast<int>(line), static_cast<int>(c0), static_cast<int>(c0 + 3)));
        d.set("severity", 2);
        d.set("source", "fake");
        d.set("message", "bad word");
        diagnostics.push(std::move(d));
    }
    out += frame(publish(uri, versions_.at(uri), std::move(diagnostics)));
}

FakeLspServer::FakeLspServer(Options o) : opt_(std::move(o)) {}

std::string FakeLspServer::frame(const Json& message) {
    std::string body = message.dump();
    std::string out = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    out += body;
    return out;
}

std::string FakeLspServer::stderrFlood() {
    std::string s;
    const std::size_t target = std::size_t{1} << 20;
    s.reserve(target);
    char line[64];
    for (int i = 0; s.size() < target - 64; ++i) {
        const int n = std::snprintf(line, sizeof line, "stderr line %07d\n", i);
        s.append(line, static_cast<std::size_t>(n));
    }
    s += "the last stderr line of the flood\n";
    return s;
}

std::string FakeLspServer::errorOutput() {
    return std::exchange(err_, {});
}

void FakeLspServer::inject(Json message) {
    injected_.push_back(frame(message));
}

void FakeLspServer::injectRaw(std::string bytes) {
    injected_.push_back(std::move(bytes));
}

void FakeLspServer::exitNow(int code) {
    if (exited_) return;
    exited_ = true;
    exitCode_ = code;
}

void FakeLspServer::endOfInput() {
    if (opt_.mode == "ignore-shutdown") return;
    exitNow(shutdown_ ? 0 : 1);
}

std::string FakeLspServer::receive(std::string_view bytes) {
    std::string out;
    if (exited_) return out;
    in_.append(bytes);
    std::size_t pos = 0;
    while (!exited_ && !stoppedReading_) {
        const std::size_t headerEnd = in_.find("\r\n\r\n", pos);
        if (headerEnd == std::string::npos) break;
        const std::string_view header(in_.data() + pos, headerEnd - pos);
        const std::size_t at = header.find("Content-Length: ");
        std::size_t length = 0;
        if (at == std::string_view::npos) {
            exitNow(2);
            break;
        }
        const char* first = header.data() + at + 16;
        const auto [ptr, ec] = std::from_chars(first, header.data() + header.size(), length);
        if (ec != std::errc{}) {
            exitNow(2);
            break;
        }
        (void)ptr;
        const std::size_t bodyStart = headerEnd + 4;
        if (in_.size() - bodyStart < length) break;
        auto message = parseJson(std::string_view(in_).substr(bodyStart, length));
        pos = bodyStart + length;
        if (message) handle(*message, out);
    }
    in_.erase(0, pos);
    return out;
}

std::string FakeLspServer::poll(std::chrono::steady_clock::time_point now) {
    std::string out = std::exchange(out_, {});
    if (exited_) return out;
    for (const std::string& m : injected_) out += m;
    injected_.clear();
    for (std::size_t i = 0; i < held_.size();) {
        if (held_[i].due <= now) {
            Json request = std::move(held_[i].request);
            held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
            answer(request, out);
        } else {
            ++i;
        }
    }
    return out;
}

void FakeLspServer::handle(const Json& message, std::string& out) {
    const std::string method(message["method"].asString());
    methods_.push_back(method);
    messages_.push_back(message);
    if (opt_.mode == "hang") return;
    const Json* id = message.find("id");
    if (method.empty()) return;  // a response to one of our requests: recorded only
    if (!id) {
        if (method == "textDocument/didOpen") {
            const Json& doc = message["params"]["textDocument"];
            const std::string uri(doc["uri"].asString());
            if (firstOpenUri_.empty()) firstOpenUri_ = uri;
            mirror_[uri] = std::string(doc["text"].asString());
            versions_[uri] = doc["version"].asInt();
            publishBadWords(uri, out);
            if (opt_.mode == "flood" && initialized_ && !flooded_) flood(out);
        } else if (method == "textDocument/didChange") {
            const Json& params = message["params"];
            const std::string uri(params["textDocument"]["uri"].asString());
            const auto it = mirror_.find(uri);
            if (it == mirror_.end()) return;  // not open: ignored
            for (const Json& change : params["contentChanges"].asArray()) applyChange(it->second, change);
            versions_[uri] = params["textDocument"]["version"].asInt();
            publishBadWords(uri, out);
        } else if (method == "textDocument/didClose") {
            const std::string uri(message["params"]["textDocument"]["uri"].asString());
            mirror_.erase(uri);
            versions_.erase(uri);
        } else if (method == "initialized") {
            afterInitialized(out);
        } else if (method == "exit") {
            if (opt_.mode != "ignore-shutdown") exitNow(shutdown_ ? 0 : 1);
        } else if (method == "$/cancelRequest") {
            const std::int64_t target = message["params"]["id"].asInt(-1);
            for (std::size_t i = 0; i < held_.size(); ++i) {
                if (held_[i].request["id"].asInt(-2) == target) {
                    Json request = std::move(held_[i].request);
                    held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
                    out += frame(errorResponse(request["id"], -32800, "request cancelled"));
                    break;
                }
            }
        }
        return;
    }
    if (method == "initialize" && opt_.mode == "crash-on-initialize") {
        err_ += "starting\nboom\n";
        exitNow(3);
        return;
    }
    if (method == "textDocument/completion" && opt_.mode == "crash-on-completion") {
        err_ += "crashed in completion\n";
        exitNow(4);
        return;
    }
    if (method == "initialize" || method == "shutdown" || opt_.replyDelayMs <= 0) {
        answer(message, out);
        return;
    }
    held_.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(opt_.replyDelayMs), message});
}

void FakeLspServer::answer(const Json& request, std::string& out) {
    const std::string method(request["method"].asString());
    const Json& id = request["id"];
    if (method == "initialize") {
        Json caps = Json::object();
        bool offered = false;
        for (const Json& e : request["params"]["capabilities"]["general"]["positionEncodings"].asArray())
            if (e.asString() == opt_.encoding) offered = true;
        if (offered) caps.set("positionEncoding", opt_.encoding);
        Json sync = Json::object();
        sync.set("openClose", opt_.openClose);
        sync.set("change", opt_.sync);
        caps.set("textDocumentSync", std::move(sync));
        Json triggers = Json::array();
        for (char c : opt_.completionTriggers) triggers.push(std::string(1, c));
        Json completion = Json::object();
        completion.set("triggerCharacters", std::move(triggers));
        caps.set("completionProvider", std::move(completion));
        caps.set("hoverProvider", true);
        Json sig = Json::object();
        sig.set("triggerCharacters", Json(Json::Array{Json("("), Json(",")}));
        caps.set("signatureHelpProvider", std::move(sig));
        caps.set("definitionProvider", true);
        caps.set("documentFormattingProvider", true);
        Json result = Json::object();
        result.set("capabilities", std::move(caps));
        Json info = Json::object();
        info.set("name", "fake");
        result.set("serverInfo", std::move(info));
        out += frame(response(id, std::move(result)));
        return;
    }
    if (method == "shutdown") {
        if (opt_.mode == "ignore-shutdown") return;
        shutdown_ = true;
        out += frame(response(id, nullptr));
        return;
    }
    if (method == "textDocument/hover" && opt_.mode == "malformed-json") {
        const std::string_view body = "{\"jsonrpc\":";
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
        out += body;
    }
    out += frame(response(id, featureAnswer(method, request["params"])));
}

Json FakeLspServer::featureAnswer(const std::string& method, const Json& params) const {
    const std::string uri(params["textDocument"]["uri"].asString());
    const auto it = mirror_.find(uri);
    if (it == mirror_.end()) return nullptr;
    const std::string& text = it->second;
    const bool utf8 = opt_.encoding == "utf-8";
    const std::int64_t line = params["position"]["line"].asInt();
    const std::size_t at = offsetOf(text, line, params["position"]["character"].asInt(), utf8);
    const std::size_t lineStart = lineStartOf(text, at);
    // The identifier before the position, and the whole word around it.
    std::size_t start = at;
    while (start > lineStart && isIdent(text[start - 1])) --start;
    std::size_t end = at;
    while (end < text.size() && isIdent(text[end])) ++end;
    const std::string prefix = text.substr(start, at - start);
    const std::string word = text.substr(start, end - start);
    const int c0 = static_cast<int>(characterOf(text, lineStart, start, utf8));
    const int c1 = static_cast<int>(characterOf(text, lineStart, at, utf8));
    if (method == "textDocument/completion") {
        Json items = Json::array();
        const auto item = [&](const std::string& label, int kind, std::string newText, bool snippet) {
            Json edit = Json::object();
            edit.set("range", range(static_cast<int>(line), c0, c1));
            edit.set("newText", std::move(newText));
            Json i = Json::object();
            i.set("label", label);
            i.set("kind", kind);
            if (snippet) i.set("insertTextFormat", 2);
            i.set("textEdit", std::move(edit));
            items.push(std::move(i));
        };
        for (const std::string& w : opt_.words)
            if (w.starts_with(prefix)) item(w, 6, w, false);
        if (opt_.snippetItem && std::string_view("snip").starts_with(prefix)) item("snip", 15, "snip(${1:x})$0", true);
        char label[32];
        for (std::size_t k = 0; k < opt_.completionCount; ++k) {
            std::snprintf(label, sizeof label, "w%05zu", k);
            Json i = Json::object();
            i.set("label", label);
            i.set("insertText", label);
            items.push(std::move(i));
        }
        Json list = Json::object();
        list.set("isIncomplete", false);
        list.set("items", std::move(items));
        return list;
    }
    if (method == "textDocument/hover") {
        if (word.empty()) return nullptr;
        Json contents = Json::object();
        contents.set("kind", "markdown");
        contents.set("value", "**" + word + "**\n```lua\nlocal " + word + "\n```");
        Json h = Json::object();
        h.set("contents", std::move(contents));
        return h;
    }
    if (method == "textDocument/signatureHelp") {
        const std::size_t open = text.rfind('(', at == 0 ? 0 : at - 1);
        if (at == 0 || open == std::string::npos || open < lineStart) return nullptr;
        const auto commas = std::count(text.begin() + static_cast<std::ptrdiff_t>(open),
                                       text.begin() + static_cast<std::ptrdiff_t>(at), ',');
        const auto param = [](int a, int b) {
            Json p = Json::object();
            p.set("label", Json(Json::Array{Json(a), Json(b)}));
            return p;
        };
        Json sig = Json::object();
        sig.set("label", "fn(int a, int b)");
        sig.set("parameters", Json(Json::Array{param(3, 8), param(10, 15)}));
        Json h = Json::object();
        h.set("signatures", Json(Json::Array{std::move(sig)}));
        h.set("activeSignature", 0);
        h.set("activeParameter", static_cast<std::int64_t>(commas));
        return h;
    }
    if (method == "textDocument/definition") {
        if (word.empty()) return nullptr;
        Json loc = Json::object();
        if (!opt_.definitionUri.empty()) {
            loc.set("uri", opt_.definitionUri);
            loc.set("range", range(1, 4, 9));
            return loc;
        }
        // The first occurrence of the word as a whole word.
        std::size_t found = 0;
        for (;;) {
            found = text.find(word, found);
            if (found == std::string::npos) return nullptr;
            const bool before = found == 0 || !isIdent(text[found - 1]);
            const bool after = found + word.size() >= text.size() || !isIdent(text[found + word.size()]);
            if (before && after) break;
            ++found;
        }
        const std::size_t ls = lineStartOf(text, found);
        const auto l = static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(found), '\n'));
        loc.set("uri", uri);
        loc.set("range", range(l, static_cast<int>(characterOf(text, ls, found, utf8)),
                               static_cast<int>(characterOf(text, ls, found + word.size(), utf8))));
        return loc;
    }
    if (method == "textDocument/formatting") {
        // An edit removing each line's trailing spaces and tabs.
        Json edits = Json::array();
        std::size_t ls = 0;
        int l = 0;
        for (;;) {
            std::size_t le = text.find('\n', ls);
            if (le == std::string::npos) le = text.size();
            std::size_t t = le;
            while (t > ls && (text[t - 1] == ' ' || text[t - 1] == '\t')) --t;
            if (t < le) {
                Json e = Json::object();
                e.set("range", range(l, static_cast<int>(characterOf(text, ls, t, utf8)),
                                     static_cast<int>(characterOf(text, ls, le, utf8))));
                e.set("newText", "");
                edits.push(std::move(e));
            }
            if (le == text.size()) break;
            ls = le + 1;
            ++l;
        }
        return edits;
    }
    return nullptr;
}

void FakeLspServer::flood(std::string& out) {
    flooded_ = true;
    for (std::size_t i = 0; i < opt_.floodCount; ++i) {
        out += frame(logMessage(4, "flood " + std::to_string(i)));
        if (i % 10 == 9) {
            Json d = Json::object();
            d.set("range", range(0, 0, 1));
            d.set("message", "flood " + std::to_string(i));
            out += frame(publish(firstOpenUri_, static_cast<std::int64_t>(i / 10 + 1), Json(Json::Array{std::move(d)})));
        }
    }
}

void FakeLspServer::afterInitialized(std::string& out) {
    initialized_ = true;
    const std::string& mode = opt_.mode;
    if (mode == "normal" || mode == "ignore-shutdown" || mode == "malformed-json") {
        Json item = Json::object();
        item.set("section", opt_.configurationSection);
        Json params = Json::object();
        params.set("items", Json(Json::Array{std::move(item)}));
        Json request = Json::object();
        request.set("jsonrpc", "2.0");
        request.set("id", kConfigurationRequestId);
        request.set("method", "workspace/configuration");
        request.set("params", std::move(params));
        out += frame(request);
        out += frame(logMessage(3, "fake server ready"));
    } else if (mode == "flood") {
        if (!firstOpenUri_.empty() && !flooded_) flood(out);  // else at the first didOpen
    } else if (mode == "malformed-header") {
        out += "Content-Length: abc\r\n\r\n{}";
    } else if (mode == "oversize") {
        Json diagnostics = Json::array();
        std::string text(1000, 'x');
        for (int i = 0; i < 2100; ++i) {
            Json d = Json::object();
            d.set("range", range(i, 0, 1));
            d.set("message", text);
            diagnostics.push(std::move(d));
        }
        out += frame(publish("file:///big.txt", 1, std::move(diagnostics)));
    } else if (mode == "stderr-flood") {
        err_ += stderrFlood();
    } else if (mode == "stop-reading") {
        stoppedReading_ = true;
    }
}

}  // namespace wb::code::test
