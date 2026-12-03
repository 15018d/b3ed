// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Клиент языкового сервера: JSON-RPC поверх транспорта (процесс сервера; в тестах — память).
//
// Потоки: транспорт отдаёт байты на своём потоке — они разбираются там же в сообщения и
// кладутся в очередь (wake будит цикл событий); запись идёт отдельным потоком-писателем
// (сервер, который не читает, не подвесит окно). Всё остальное — на UI-потоке в poll():
// ответы — в обработчики запросов, уведомления — в on_notification.
//
// Жизнь: initialize → (ответ) → initialized; запросы и уведомления до готовности ждут в
// очереди. shutdown → exit при остановке.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/json.hpp"
#include "lsp/protocol.hpp"
#include "platform/process.hpp"

namespace b3ed::lsp {

// Канал к серверу. Реализация вызывает receive из своего потока; закрытие — closed.
class Transport {
public:
    Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;
    Transport(Transport&&) = delete;
    Transport& operator=(Transport&&) = delete;
    virtual ~Transport() = default;

    virtual Status open() = 0;  // подключиться (запустить процесс) — колбэки уже назначены
    virtual Status send(std::string_view bytes) = 0;  // блокирует (вызывается потоком-писателем)
    // Потокобезопасно прервать send(); транспорт остаётся жив до завершения писателя.
    virtual void abort() = 0;
    std::function<void(std::string_view)> receive;     // данные от сервера (любой поток)
    std::function<void(std::string_view)> log;         // stderr сервера
    std::function<void(int exit_code)> closed;
};

// Транспорт — процесс сервера (stdin/stdout).
std::unique_ptr<Transport> process_transport(platform::ProcessOptions options);

class Client {
public:
    enum class State : std::uint8_t { kStarting, kRunning, kStopped };
    // result — ответ (nullptr — ошибка), error — сообщение об ошибке.
    using Handler = std::function<void(const json::Value* result, const std::string& error)>;

    using Clock = std::chrono::steady_clock;
    using RequestId = std::int64_t;

    struct Options {
        std::string name;               // "clangd" — для сообщений и журнала
        std::filesystem::path root;     // корень рабочей папки
        json::Value initialization_options = {};  // NOLINT(readability-redundant-member-init)
        std::function<void()> wake;     // данные пришли (с чужого потока)
        std::chrono::milliseconds request_timeout{30000};
        std::chrono::milliseconds initialize_timeout{90000};
        std::size_t max_pending = 128;
        std::size_t max_queue_bytes = std::size_t{32} << 20U;
        std::size_t max_queue_messages = 4096;
        std::size_t poll_batch = 64;
    };

    Client(Options options, std::unique_ptr<Transport> transport);
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    Client(Client&&) = delete;
    Client& operator=(Client&&) = delete;
    ~Client();  // shutdown/exit, если ещё работает

    // Подключить транспорт (запустить сервер) и отправить initialize.
    Status start();
    RequestId request(std::string method, json::Value params, Handler handler);
    // Отмена освобождает обработчик сразу; поздний ответ игнорируется.
    void cancel(RequestId id);
    std::optional<Clock::time_point> next_deadline() const;
    void notify(std::string method, json::Value params);
    // UI-поток: разобрать пришедшее, вызвать обработчики.
    void poll();
    void stop();  // освободить запросы; shutdown/exit с дедлайном завершения

    State state() const noexcept { return state_; }
    const std::string& name() const noexcept { return options_.name; }
    const json::Value& capabilities() const noexcept { return capabilities_; }
    bool has_capability(std::string_view name) const;
    Encoding encoding() const noexcept { return encoding_; }
    // Журнал (stderr сервера, ошибки) — для команды «LSP: Show Log».
    std::string log_text() const;

    std::function<void(const std::string& method, const json::Value& params)> on_notification;
    std::function<void(const std::string& message)> on_error;  // сервер упал, не стартовал
    // workspace/applyEdit: ответ может прийти позже, но вызывается только на UI-потоке.
    // Повторный ответ и ответ после уничтожения клиента игнорируются.
    using EditReply = std::function<void(json::Value)>;
    std::function<void(const json::Value&, EditReply)> on_apply_edit;
    std::function<void()> on_ready;                            // initialize завершён

private:
    void send_now(const json::Value& message);
    void write_loop(const std::stop_token& stop);
    void handle(const json::Value& message);
    void reply(const json::Value& id, json::Value result);
    void queue(json::Value message);
    void fail(const std::string& message, bool report = true);
    void finish_pending(const std::string& error);
    void append_log(std::string_view text);  // mutex_ уже захвачен

    Options options_;
    std::unique_ptr<Transport> transport_;
    State state_ = State::kStarting;
    json::Value capabilities_;
    Encoding encoding_ = Encoding::kUtf16;
    std::int64_t next_id_ = 1;
    struct Pending {
        Handler handler;
        Clock::time_point deadline;
    };
    std::map<RequestId, Pending> pending_;
    RequestId initialize_id_ = 0;
    bool started_ = false;
    struct Queued {
        json::Value message;
        std::size_t bytes = 0;
    };
    std::vector<Queued> queued_;  // до готовности (кроме initialize)
    std::size_t queued_bytes_ = 0;
    std::optional<Clock::time_point> shutdown_due_;

    // Общее с потоками транспорта и писателем.
    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    MessageReader reader_;                // поток транспорта
    struct Incoming {
        json::Value message;
        std::size_t bytes = 0;
    };
    std::deque<Incoming> incoming_;    // разобранные сообщения → UI
    std::deque<std::string> outgoing_;    // готовые кадры → писатель
    std::size_t incoming_bytes_ = 0;
    std::size_t outgoing_bytes_ = 0;  // включая кадр внутри send()
    bool writing_ = false;
    bool accepting_ = true;
    std::string failure_;
    std::string log_;
    bool closed_ = false;
    int closed_code_ = 0;
    std::shared_ptr<bool> reply_lifetime_ = std::make_shared<bool>(true);
    std::jthread writer_;  // последним
};

}  // namespace b3ed::lsp
