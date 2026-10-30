#include "fake_lsp_server.hpp"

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

}  // namespace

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
    out += frame(response(id, nullptr));
}

void FakeLspServer::afterInitialized(std::string& out) {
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
        const std::string floodTarget = firstOpenUri_.empty() ? std::string(floodUri()) : firstOpenUri_;
        for (std::size_t i = 0; i < opt_.floodCount; ++i) {
            out += frame(logMessage(4, "flood " + std::to_string(i)));
            if (i % 10 == 9) {
                Json d = Json::object();
                d.set("range", range(0, 0, 1));
                d.set("message", "flood " + std::to_string(i));
                out += frame(publish(floodTarget, static_cast<std::int64_t>(i / 10 + 1), Json(Json::Array{std::move(d)})));
            }
        }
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
