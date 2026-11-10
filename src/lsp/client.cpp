// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/client.hpp"

#include <format>
#include <utility>

#include "platform/fs.hpp"
#include "platform/process.hpp"

namespace b3ed::lsp {
namespace {

constexpr std::size_t kMaxLog = std::size_t{1} << 20U;  // журнал — последние ~1 МБ

class ProcessTransport final : public Transport {
public:
    explicit ProcessTransport(platform::ProcessOptions options) : options_(std::move(options)) {}
    ProcessTransport(const ProcessTransport&) = delete;
    ProcessTransport& operator=(const ProcessTransport&) = delete;
    ProcessTransport(ProcessTransport&&) = delete;
    ProcessTransport& operator=(ProcessTransport&&) = delete;
    ~ProcessTransport() override { process_.reset(); }  // убить и дождаться потоков до разрушения колбэков

    Status open() override {
        auto p = platform::Process::start(
            options_, [this](std::string_view d) { if (receive) receive(d); },
            [this](std::string_view d) { if (log) log(d); }, [this](int code) { if (closed) closed(code); });
        if (!p) return Error{p.error()};
        process_ = std::move(*p);
        return {};
    }
    Status send(std::string_view bytes) override {
        if (!process_) return Error{0, "the server is not running"};
        return process_->write(bytes);
    }

private:
    platform::ProcessOptions options_;
    std::unique_ptr<platform::Process> process_;
};

}  // namespace

std::unique_ptr<Transport> process_transport(platform::ProcessOptions options) {
    return std::make_unique<ProcessTransport>(std::move(options));
}

Client::Client(Options options, std::unique_ptr<Transport> transport)
    : options_(std::move(options)), transport_(std::move(transport)) {
    transport_->receive = [this](std::string_view data) {
        {
            const std::scoped_lock lock(mutex_);
            reader_.feed(data);
            for (;;) {
                auto m = reader_.next();
                if (!m) {
                    log_ += m.error().message + "\n";
                    reader_ = MessageReader{};  // поток испорчен — дальше с чистого листа
                    break;
                }
                if (!*m) break;
                incoming_.push_back(std::move(**m));
            }
        }
        if (options_.wake) options_.wake();
    };
    transport_->log = [this](std::string_view text) {
        const std::scoped_lock lock(mutex_);
        log_ += text;
        if (log_.size() > kMaxLog) log_.erase(0, log_.size() - kMaxLog);
    };
    transport_->closed = [this](int code) {
        {
            const std::scoped_lock lock(mutex_);
            closed_ = true;
            closed_code_ = code;
        }
        cv_.notify_all();
        if (options_.wake) options_.wake();
    };
    writer_ = std::jthread([this](const std::stop_token& st) { write_loop(st); });
}

Client::~Client() {
    reply_lifetime_.reset();
    if (state_ == State::kRunning) stop();
    // Писатель дописывает shutdown/exit; дальше транспорт (процесс) уничтожается — с ним и сервер.
    {
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(300), [this] { return outgoing_.empty() || closed_; });
    }
    writer_.request_stop();
    cv_.notify_all();
    writer_ = {};
    transport_.reset();
}

Status Client::start() {
    if (auto st = transport_->open(); !st) {
        state_ = State::kStopped;
        return st;
    }
    json::Object params;
    params.set("processId", nullptr);
    json::Object info;
    info.set("name", "b3ed");
    info.set("version", B3ED_VERSION);
    params.set("clientInfo", std::move(info));
    params.set("rootUri", uri_from_path(options_.root));
    json::Object folder;
    folder.set("uri", uri_from_path(options_.root));
    folder.set("name", fs::to_utf8(options_.root.filename()));
    params.set("workspaceFolders", json::Array{json::Value(std::move(folder))});
    if (!options_.initialization_options.is_null()) params.set("initializationOptions", options_.initialization_options);
    // Возможности клиента — только то, что мы действительно умеем.
    auto parsed = json::parse(R"({
        "general": { "positionEncodings": ["utf-8", "utf-16"] },
        "textDocument": {
            "synchronization": { "didSave": true, "dynamicRegistration": false },
            "publishDiagnostics": { "relatedInformation": false, "versionSupport": true },
            "hover": { "contentFormat": ["plaintext", "markdown"] },
            "completion": {
                "completionItem": { "snippetSupport": true, "insertReplaceSupport": true,
                                    "documentationFormat": ["plaintext", "markdown"] },
                "contextSupport": true
            },
            "signatureHelp": {
                "signatureInformation": { "documentationFormat": ["plaintext", "markdown"],
                                          "parameterInformation": { "labelOffsetSupport": true },
                                          "activeParameterSupport": true }
            },
            "codeAction": { "dynamicRegistration": false,
                "codeActionLiteralSupport": { "codeActionKind": { "valueSet": ["", "quickfix", "refactor", "refactor.extract", "refactor.inline", "refactor.rewrite", "source", "source.organizeImports", "source.fixAll"] } },
                "isPreferredSupport": true, "disabledSupport": true, "dataSupport": true,
                "resolveSupport": { "properties": ["edit"] }, "honorsChangeAnnotations": false },
            "formatting": { "dynamicRegistration": false },
            "rangeFormatting": { "dynamicRegistration": false },
            "rename": { "dynamicRegistration": false, "prepareSupport": true,
                        "prepareSupportDefaultBehavior": 1, "honorsChangeAnnotations": false },
            "references": { "dynamicRegistration": false },
            "definition": { "linkSupport": true },
            "declaration": { "linkSupport": true }
        },
        "workspace": { "workspaceFolders": true, "configuration": true, "applyEdit": true,
                       "executeCommand": { "dynamicRegistration": false },
                       "workspaceEdit": { "documentChanges": true, "resourceOperations": [],
                                          "failureHandling": "abort", "normalizesLineEndings": true } },
        "window": { "workDoneProgress": false }
    })");
    params.set("capabilities", parsed ? *parsed : json::Value(json::Object{}));

    const std::int64_t id = next_id_++;
    pending_[id] = [this](const json::Value* result, const std::string& error) {
        if (!result) {
            state_ = State::kStopped;
            if (on_error) on_error(std::format("{}: initialize failed: {}", options_.name, error));
            return;
        }
        if (const json::Value* caps = result->find("capabilities")) capabilities_ = *caps;
        const json::Value* enc = capabilities_.find("positionEncoding");
        encoding_ = enc && enc->as_string() && *enc->as_string() == "utf-8" ? Encoding::kUtf8 : Encoding::kUtf16;
        state_ = State::kRunning;
        notify("initialized", json::Object{});
        for (const json::Value& m : queued_) send_now(m);
        queued_.clear();
        if (on_ready) on_ready();
    };
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("method", "initialize");
    msg.set("params", std::move(params));
    send_now(msg);
    return {};
}

void Client::request(std::string method, json::Value params, Handler handler) {
    if (state_ == State::kStopped) {
        if (handler) handler(nullptr, std::format("{} is not running", options_.name));
        return;
    }
    const std::int64_t id = next_id_++;
    pending_[id] = std::move(handler);
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("method", std::move(method));
    msg.set("params", std::move(params));
    if (state_ == State::kStarting) {
        queued_.emplace_back(std::move(msg));
        return;
    }
    send_now(msg);
}

void Client::notify(std::string method, json::Value params) {
    if (state_ == State::kStopped) return;
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("method", std::move(method));
    msg.set("params", std::move(params));
    if (state_ == State::kStarting) {
        queued_.emplace_back(std::move(msg));
        return;
    }
    send_now(msg);
}

void Client::reply(const json::Value& id, json::Value result) {
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("result", std::move(result));
    send_now(msg);
}

void Client::send_now(const json::Value& message) {
    {
        const std::scoped_lock lock(mutex_);
        outgoing_.push_back(encode_message(message));
    }
    cv_.notify_all();
}

void Client::write_loop(const std::stop_token& stop) {
    for (;;) {
        std::string frame;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [this] { return !outgoing_.empty() || closed_; });
            if (outgoing_.empty() || closed_) return;
            frame = std::move(outgoing_.front());
            outgoing_.pop_front();
        }
        if (const Status st = transport_->send(frame); !st) {
            const std::scoped_lock lock(mutex_);
            log_ += st.error().message + "\n";
        }
        cv_.notify_all();  // деструктор ждёт, пока очередь опустеет
    }
}

void Client::poll() {
    std::deque<json::Value> batch;
    bool closed = false;
    int code = 0;
    {
        const std::scoped_lock lock(mutex_);
        batch.swap(incoming_);
        closed = closed_ && !exited_;
        code = closed_code_;
    }
    for (const json::Value& m : batch) handle(m);
    if (closed) {
        exited_ = true;
        const bool expected = state_ == State::kStopped;
        state_ = State::kStopped;
        // Ждущие ответа запросы — с ошибкой (обработчики не должны висеть вечно).
        for (auto& [id, h] : std::exchange(pending_, {}))
            if (h) h(nullptr, std::format("{} exited", options_.name));
        if (!expected && on_error) on_error(std::format("{} exited unexpectedly (code {})", options_.name, code));
    }
}

void Client::handle(const json::Value& message) {
    const json::Value* id = message.find("id");
    const json::Value* method = message.find("method");
    if (method && method->as_string()) {
        const json::Value* params = message.find("params");
        static const json::Value kNull;
        const json::Value& p = params ? *params : kNull;
        if (!id) {  // уведомление сервера
            if (on_notification) on_notification(*method->as_string(), p);
            return;
        }
        // Запросы сервера к клиенту: отвечаем по умолчанию, иначе сервер может ждать вечно.
        const std::string& m = *method->as_string();
        if (m == "workspace/configuration") {
            json::Array items;
            if (const json::Value* list = p.find("items"); list && list->as_array())
                for (std::size_t i = 0; i < list->as_array()->size(); ++i) items.emplace_back(nullptr);
            reply(*id, std::move(items));
        } else if (m == "workspace/workspaceFolders") {
            json::Object folder;
            folder.set("uri", uri_from_path(options_.root));
            folder.set("name", fs::to_utf8(options_.root.filename()));
            reply(*id, json::Array{json::Value(std::move(folder))});
        } else if (m == "workspace/applyEdit") {
            if (on_apply_edit) {
                const auto done = std::make_shared<bool>(false);
                on_apply_edit(p, [this, weak = std::weak_ptr(reply_lifetime_), key = *id, done](json::Value result) {
                    if (weak.expired() || std::exchange(*done, true)) return;
                    reply(key, std::move(result));
                });
            } else {
                json::Object result;
                result.set("applied", false);
                result.set("failureReason", "Workspace edits are not handled");
                reply(*id, std::move(result));
            }
        } else {
            reply(*id, nullptr);  // registerCapability, workDoneProgress/create, showMessageRequest
        }
        return;
    }
    const std::optional<std::int64_t> key = id ? id->as_integer() : std::nullopt;
    if (!key) return;
    const auto it = pending_.find(*key);
    if (it == pending_.end()) return;
    const Handler h = std::move(it->second);
    pending_.erase(it);
    if (!h) return;
    if (const json::Value* error = message.find("error")) {
        const json::Value* text = error->find("message");
        h(nullptr, text && text->as_string() ? *text->as_string() : std::string("error"));
        return;
    }
    static const json::Value kNull;
    const json::Value* result = message.find("result");
    h(result ? result : &kNull, {});
}

void Client::stop() {
    if (state_ != State::kRunning) {
        state_ = State::kStopped;
        return;
    }
    const std::int64_t id = next_id_++;
    pending_[id] = nullptr;
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("method", "shutdown");
    send_now(msg);
    json::Object ex;
    ex.set("jsonrpc", "2.0");
    ex.set("method", "exit");
    send_now(ex);
    state_ = State::kStopped;
}

bool Client::has_capability(std::string_view name) const {
    const json::Value* v = capabilities_.find(name);
    if (!v || v->is_null()) return false;
    if (const auto b = v->as_bool()) return *b;
    return true;  // объект с параметрами
}

std::string Client::log_text() const {
    const std::scoped_lock lock(mutex_);
    return log_;
}

}  // namespace b3ed::lsp
