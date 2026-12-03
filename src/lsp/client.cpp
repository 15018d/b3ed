// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/client.hpp"

#include <algorithm>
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
    void abort() override { if (process_) process_->kill(); }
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
            if (!accepting_ || !failure_.empty()) return;
            const std::size_t used = incoming_bytes_ + reader_.buffered_bytes();
            if (data.size() > options_.max_queue_bytes - std::min(used, options_.max_queue_bytes)) {
                failure_ = "LSP incoming queue byte limit exceeded";
            } else {
                reader_.feed(data);
                for (;;) {
                    const std::size_t before = reader_.buffered_bytes();
                    auto m = reader_.next();
                    if (!m) {
                        append_log(m.error().message);
                        append_log("\n");
                        reader_ = MessageReader{};
                        break;
                    }
                    if (!*m) break;
                    if (incoming_.size() >= options_.max_queue_messages) {
                        failure_ = "LSP incoming queue message limit exceeded";
                        break;
                    }
                    const auto bytes = before - reader_.buffered_bytes();
                    incoming_bytes_ += bytes;
                    incoming_.push_back({std::move(**m), bytes});
                }
            }
        }
        if (options_.wake) options_.wake();
    };
    transport_->log = [this](std::string_view text) {
        const std::scoped_lock lock(mutex_);
        append_log(text);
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
    pending_.clear();  // не вызываем владельца, который уже может разрушаться
    stop();
    {
        std::unique_lock lock(mutex_);
        cv_.wait_until(lock, shutdown_due_.value_or(Clock::now()), [this] {
            return (outgoing_.empty() && !writing_) || closed_ || !failure_.empty();
        });
    }
    writer_.request_stop();
    cv_.notify_all();
    transport_->abort();  // разблокировать send() до join; сам транспорт ещё жив
    writer_ = {};
    transport_.reset();
}

void Client::append_log(std::string_view text) {
    if (text.size() >= kMaxLog) {
        log_.assign(text.substr(text.size() - kMaxLog));
        return;
    }
    if (log_.size() + text.size() > kMaxLog) log_.erase(0, log_.size() + text.size() - kMaxLog);
    log_.append(text);
}

Status Client::start() {
    if (started_ || state_ == State::kStopped) return Error{0, "LSP client cannot be restarted"};
    started_ = true;
    if (auto st = transport_->open(); !st) {
        fail(st.error().message, false);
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
    initialize_id_ = id;
    Handler initialized = [this](const json::Value* result, const std::string& error) {
        if (state_ == State::kStopped) return;
        if (!result) {
            fail(std::format("{}: initialize failed: {}", options_.name, error));
            return;
        }
        if (const json::Value* caps = result->find("capabilities")) capabilities_ = *caps;
        const json::Value* enc = capabilities_.find("positionEncoding");
        encoding_ = enc && enc->as_string() && *enc->as_string() == "utf-8" ? Encoding::kUtf8 : Encoding::kUtf16;
        state_ = State::kRunning;
        notify("initialized", json::Object{});
        const auto queued = std::exchange(queued_, {});
        queued_bytes_ = 0;
        for (const auto& m : queued) {
            if (state_ == State::kStopped) break;
            send_now(m.message);
        }
        if (state_ == State::kRunning && on_ready) on_ready();
    };
    pending_[id] = {std::move(initialized), Clock::now() + options_.initialize_timeout};
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("method", "initialize");
    msg.set("params", std::move(params));
    send_now(msg);
    return {};
}

Client::RequestId Client::request(std::string method, json::Value params, Handler handler) {
    if (state_ == State::kStopped || pending_.size() >= options_.max_pending) {
        if (handler) handler(nullptr, std::format("{}: request rejected (stopped or too many pending requests)", options_.name));
        return 0;
    }
    const RequestId id = next_id_++;
    pending_[id] = {std::move(handler), Clock::now() + options_.request_timeout};
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("method", std::move(method));
    msg.set("params", std::move(params));
    queue(std::move(msg));
    return state_ == State::kStopped ? 0 : id;
}

void Client::cancel(RequestId id) {
    if (pending_.erase(id) == 0) return;
    if (state_ == State::kStarting) {
        std::erase_if(queued_, [&](const Queued& q) {
            const auto* key = q.message.find("id");
            if (!key || key->as_integer() != id) return false;
            queued_bytes_ -= q.bytes;
            return true;
        });
    } else if (state_ == State::kRunning) {
        json::Object params;
        params.set("id", id);
        notify("$/cancelRequest", std::move(params));
    }
}

std::optional<Client::Clock::time_point> Client::next_deadline() const {
    auto deadline = shutdown_due_;
    for (const auto& [id, pending] : pending_)
        if (!deadline || pending.deadline < *deadline) deadline = pending.deadline;
    return deadline;
}

void Client::notify(std::string method, json::Value params) {
    if (state_ == State::kStopped) return;
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("method", std::move(method));
    msg.set("params", std::move(params));
    queue(std::move(msg));
}

void Client::queue(json::Value message) {
    if (state_ == State::kStarting) {
        const auto bytes = encode_message(message).size();
        if (queued_.size() >= options_.max_queue_messages ||
            bytes > options_.max_queue_bytes - std::min(queued_bytes_, options_.max_queue_bytes)) {
            fail("LSP initialization queue limit exceeded");
            return;
        }
        queued_bytes_ += bytes;
        queued_.push_back({std::move(message), bytes});
        return;
    }
    send_now(message);
}

void Client::reply(const json::Value& id, json::Value result) {
    if (state_ == State::kStopped) return;
    json::Object msg;
    msg.set("jsonrpc", "2.0");
    msg.set("id", id);
    msg.set("result", std::move(result));
    send_now(msg);
}

void Client::send_now(const json::Value& message) {
    auto frame = encode_message(message);
    {
        const std::scoped_lock lock(mutex_);
        if (!failure_.empty() || closed_) return;
        if (outgoing_.size() >= options_.max_queue_messages ||
            frame.size() > options_.max_queue_bytes - std::min(outgoing_bytes_, options_.max_queue_bytes)) {
            failure_ = "LSP outgoing queue limit exceeded";
        } else {
            outgoing_bytes_ += frame.size();
            outgoing_.push_back(std::move(frame));
        }
    }
    cv_.notify_all();
    if (options_.wake) options_.wake();
}

void Client::write_loop(const std::stop_token& stop) {
    for (;;) {
        std::string frame;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [this] { return !outgoing_.empty() || closed_ || !failure_.empty(); });
            if (stop.stop_requested() || outgoing_.empty() || closed_ || !failure_.empty()) return;
            frame = std::move(outgoing_.front());
            outgoing_.pop_front();
            writing_ = true;
        }
        const Status status = transport_->send(frame);
        {
            const std::scoped_lock lock(mutex_);
            outgoing_bytes_ -= frame.size();
            writing_ = false;
            if (!status) {
                append_log(status.error().message);
                append_log("\n");
                if (failure_.empty()) failure_ = status.error().message;
            }
        }
        cv_.notify_all();
        if (!status && options_.wake) options_.wake();
    }
}

void Client::finish_pending(const std::string& error) {
    for (auto& [id, pending] : std::exchange(pending_, {}))
        if (id != initialize_id_ && pending.handler) pending.handler(nullptr, error);
}

void Client::fail(const std::string& message, bool report) {
    const bool expected = state_ == State::kStopped;
    state_ = State::kStopped;
    shutdown_due_.reset();
    reply_lifetime_.reset();
    queued_.clear();
    queued_bytes_ = 0;
    {
        const std::scoped_lock lock(mutex_);
        accepting_ = false;
        incoming_.clear();
        incoming_bytes_ = 0;
        reader_ = MessageReader{};
        for (const auto& frame : outgoing_) outgoing_bytes_ -= frame.size();
        outgoing_.clear();
        closed_ = true;
    }
    transport_->abort();
    cv_.notify_all();
    finish_pending(message);
    if (report && !expected && on_error) on_error(message);
}

void Client::poll() {
    if (state_ == State::kStopped && !shutdown_due_) return;
    std::string failure;
    {
        const std::scoped_lock lock(mutex_);
        failure = failure_;
    }
    if (!failure.empty()) {
        fail(failure);
        return;
    }
    const auto now = Clock::now();
    if (shutdown_due_ && now >= *shutdown_due_) {
        fail("LSP shutdown timed out", false);
        return;
    }
    std::vector<RequestId> expired;
    for (const auto& [id, pending] : pending_)
        if (now >= pending.deadline) expired.push_back(id);
    for (const auto id : expired) {
        const auto it = pending_.find(id);
        if (it == pending_.end()) continue;
        if (id == initialize_id_) {
            fail(std::format("{}: initialize timed out", options_.name));
            return;
        }
        const auto handler = std::move(it->second.handler);
        cancel(id);
        if (handler) handler(nullptr, "LSP request timed out");
    }
    for (std::size_t i = 0; i < std::max<std::size_t>(1, options_.poll_batch); ++i) {
        Incoming item;
        {
            const std::scoped_lock lock(mutex_);
            if (incoming_.empty()) break;
            item = std::move(incoming_.front());
            incoming_.pop_front();
            incoming_bytes_ -= item.bytes;
        }
        if (state_ != State::kStopped) handle(item.message);
    }
    bool more = false;
    bool closed = false;
    int code = 0;
    {
        const std::scoped_lock lock(mutex_);
        more = !incoming_.empty() || !failure_.empty();
        closed = closed_;
        code = closed_code_;
    }
    // Сервер мог завершиться сразу после ответа: сначала доставить уже полученное,
    // сохраняя лимит работы одного poll, затем отклонить оставшиеся запросы.
    if (closed && !more) {
        fail(std::format("{} exited unexpectedly (code {})", options_.name, code));
        return;
    }
    if (more && options_.wake) options_.wake();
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
    const Handler h = std::move(it->second.handler);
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
    if (state_ == State::kStopped) return;
    const bool ready = state_ == State::kRunning;
    state_ = State::kStopped;
    reply_lifetime_.reset();
    queued_.clear();
    queued_bytes_ = 0;
    shutdown_due_ = Clock::now() + std::chrono::milliseconds(300);
    {
        const std::scoped_lock lock(mutex_);
        accepting_ = false;
        incoming_.clear();
        incoming_bytes_ = 0;
        reader_ = MessageReader{};
    }
    if (ready) {
        json::Object msg;
        msg.set("jsonrpc", "2.0");
        msg.set("id", next_id_++);
        msg.set("method", "shutdown");
        send_now(msg);
        json::Object ex;
        ex.set("jsonrpc", "2.0");
        ex.set("method", "exit");
        send_now(ex);
    } else {
        fail("LSP client stopped", false);
    }
    finish_pending("LSP client stopped");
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
