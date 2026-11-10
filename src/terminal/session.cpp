// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "terminal/session.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace b3ed::terminal {
struct Session::Impl {
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    enum class Kind { Text, Paste, Key, Resize, Clear, Colors, Raw, Exit };
    struct Request {
        Kind kind = Kind::Clear;
        std::string bytes = {};  // NOLINT(readability-redundant-member-init): designated init GCC
        Input input = {};        // NOLINT(readability-redundant-member-init): designated init GCC
        Palette palette = {};  // NOLINT(readability-redundant-member-init)
        int rows = 0;
        int columns = 0;
        int exit_code = 0;
    };
    static constexpr std::size_t kMaxInput = std::size_t{4} << 20U;
    platform::ProcessOptions options;
    int rows;
    int columns;
    std::size_t scrollback;
    std::function<void()> wake;
    std::stop_source stop;
    std::mutex queue_mutex;
    std::condition_variable condition;
    std::deque<Request> queue;
    std::size_t queued_bytes = 0;
    std::mutex snapshot_mutex;
    std::shared_ptr<const Snapshot> published = std::make_shared<Snapshot>();
    std::atomic<bool> wake_pending{false};
    std::atomic<bool> done{false};
    std::jthread worker;  // последним: общие данные живут дольше потока

    Impl(platform::ProcessOptions process, int height, int width, std::size_t history,
         std::function<void()> notify)
        : options(std::move(process)),
          rows(height),
          columns(width),
          scrollback(history),
          wake(std::move(notify)),
          worker([this] { run(); }) {}
    ~Impl() {
        close();
        worker.join();
    }
    void close() {
        stop.request_stop();
        condition.notify_all();
    }
    bool enqueue(Request request) {
        if (stop.stop_requested()) return false;
        {
            const std::scoped_lock lock(queue_mutex);
            if (queued_bytes + request.bytes.size() > kMaxInput || queue.size() >= 8192)
                return false;
            if (request.kind == Kind::Resize && !queue.empty() &&
                queue.back().kind == Kind::Resize) {
                queue.back() = std::move(request);
            } else {
                queued_bytes += request.bytes.size();
                queue.push_back(std::move(request));
            }
        }
        condition.notify_one();
        return true;
    }
    void publish(std::shared_ptr<const Frame> frame, std::optional<State> state = {},
                 std::string message = {}, int code = 0) {
        {
            const std::scoped_lock lock(snapshot_mutex);
            auto update = std::make_shared<Snapshot>(*published);
            if (frame) update->frame = std::move(frame);
            if (state) {
                update->state = *state;
                update->exit_code = code;
            }
            if (!message.empty()) update->error = std::move(message);
            published = std::move(update);
        }
        if (!wake_pending.exchange(true) && wake) wake();
    }
    void run() {
        Model model(rows, columns, scrollback);
        std::mutex model_mutex;
        publish(model.frame());
        if (stop.stop_requested()) {
            publish({}, State::Exited);
            done = true;
            return;
        }
        auto process = platform::Pty::start(options, rows, columns);
        if (!process) {
            close();
            publish({}, State::Failed, process.error().message);
            done = true;
            return;
        }
        auto& pty = **process;
        publish({}, State::Running);
        std::jthread reader([&] {
            std::array<char, 8192> buffer{};
            for (;;) {
                auto count = pty.read(buffer, stop.get_token());
                if (!count) {
                    if (!stop.stop_requested()) {
                        publish({}, {}, count.error().message);
                        close();
                    }
                    break;
                }
                if (*count == 0) break;
                std::shared_ptr<const Frame> frame;
                std::string output;
                {
                    const std::scoped_lock lock(model_mutex);
                    model.feed(std::string_view(buffer.data(), *count));
                    output = model.take_output();
                    frame = model.frame();
                }
                publish(std::move(frame));
                if (!output.empty() && !stop.stop_requested() &&
                    !enqueue({.kind = Kind::Raw, .bytes = std::move(output)})) {
                    publish({}, {}, "Terminal input queue exceeded its limit");
                    close();
                }
            }
        });
        std::jthread waiter([&] {
            const int code = pty.wait();
            // Даже заполненная очередь не должна препятствовать завершению.
            {
                const std::scoped_lock lock(queue_mutex);
                queue.push_front({.kind = Kind::Exit, .exit_code = code});
            }
            condition.notify_one();
        });
        int exit_code = -1;
        for (;;) {
            Request request;
            {
                std::unique_lock lock(queue_mutex);
                condition.wait(lock, [&] { return stop.stop_requested() || !queue.empty(); });
                if (stop.stop_requested()) break;
                request = std::move(queue.front());
                queue.pop_front();
                queued_bytes -= request.bytes.size();
            }
            if (request.kind == Kind::Exit) {
                exit_code = request.exit_code;
                break;
            }
            std::string bytes;
            if (request.kind == Kind::Raw) {
                bytes = std::move(request.bytes);
            } else {
                std::shared_ptr<const Frame> frame;
                {
                    const std::scoped_lock lock(model_mutex);
                    switch (request.kind) {
                        case Kind::Text:
                            model.text(request.bytes);
                            break;
                        case Kind::Paste:
                            model.paste(request.bytes);
                            break;
                        case Kind::Key:
                            model.key(request.input);
                            break;
                        case Kind::Resize:
                            model.resize(request.rows, request.columns);
                            break;
                        case Kind::Colors:
                            model.set_palette(request.palette);
                            break;
                        case Kind::Clear:
                            model.clear_history();
                            break;
                        default:
                            break;
                    }
                    bytes = model.take_output();
                    frame = model.frame();
                }
                publish(std::move(frame));
                if (request.kind == Kind::Resize)
                    if (const auto status = pty.resize(request.rows, request.columns); !status)
                        publish({}, {}, status.error().message);
            }
            if (!bytes.empty())
                if (const auto status = pty.write(bytes, stop.get_token()); !status) {
                    if (!stop.stop_requested()) publish({}, {}, status.error().message);
                    break;
                }
        }
        close();
        pty.terminate();  // Windows: читатель ещё активен и дочитает финальные кадры ConPTY
        reader.join();
        waiter.join();
        publish(model.frame(), State::Exited, {}, exit_code);
        done = true;
        if (wake) wake();
    }
};
Session::Session(platform::ProcessOptions options, int rows, int columns, std::size_t scrollback,
                 std::function<void()> wake)
    : impl_(
          std::make_unique<Impl>(std::move(options), rows, columns, scrollback, std::move(wake))) {}
Session::~Session() = default;
bool Session::text(std::string_view text) {
    return impl_->enqueue({.kind = Impl::Kind::Text, .bytes = std::string(text)});
}
bool Session::paste(std::string_view text) {
    return impl_->enqueue({.kind = Impl::Kind::Paste, .bytes = std::string(text)});
}
bool Session::key(const Input& key) {
    return impl_->enqueue({.kind = Impl::Kind::Key, .input = key});
}
void Session::resize(int rows, int columns) {
    impl_->enqueue({.kind = Impl::Kind::Resize, .rows = rows, .columns = columns});
}
void Session::clear_history() {
    impl_->enqueue({.kind = Impl::Kind::Clear});
}
void Session::close() {
    impl_->close();
}
bool Session::finished() const {
    return impl_->done.load();
}
std::shared_ptr<const Snapshot> Session::snapshot() {
    const std::scoped_lock lock(impl_->snapshot_mutex);
    impl_->wake_pending = false;
    return impl_->published;
}
void Session::set_palette(const Palette& palette) {
    impl_->enqueue({.kind = Impl::Kind::Colors, .palette = palette});
}
}  // namespace b3ed::terminal
