// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/service.hpp"
#include <algorithm>
#include <chrono>
#include <map>
#include <utility>
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "core/utf8.hpp"

namespace b3ed::plugins {
namespace {
using namespace std::chrono_literals;
struct Channel {
    std::mutex mutex;
    std::condition_variable_any condition;
    std::string bytes;
    std::string error;
    std::string stderr_text;
    bool done = false;
    bool exited = false;
};
class Session {
public:
    Status start(const std::filesystem::path& executable) {
        channel_ = std::make_shared<Channel>();
        auto process = platform::Process::start({.argv = {fs::to_utf8(executable), "--plugin-host"}},
            [channel = channel_](std::string_view bytes) {
                const std::scoped_lock lock(channel->mutex);
                if (channel->done || channel->bytes.size() + bytes.size() > kWireLimit) { channel->error = "Plugin protocol output exceeded its limit"; }
                else {
                    channel->bytes += bytes;
                    if (const auto end = channel->bytes.find('\n'); end != std::string::npos) {
                        channel->done = true;
                        if (end + 1 != channel->bytes.size()) channel->error = "Unexpected plugin protocol output";
                    }
                }
                channel->condition.notify_all();
            },
            [channel = channel_](std::string_view bytes) {
                const std::scoped_lock lock(channel->mutex);
                if (channel->stderr_text.size() < 32768) channel->stderr_text.append(bytes.substr(0, 32768 - channel->stderr_text.size()));
            },
            [channel = channel_](int) {
                const std::scoped_lock lock(channel->mutex);
                channel->exited = true;
                channel->condition.notify_all();
            });
        if (!process) return process.error();
        process_ = std::move(*process);
        return {};
    }
    Result<json::Value> call(json::Object request, bool activation, const std::function<bool()>& cancelled) {
        if (!process_) return Error{0, "Plugin is disabled until reload"};
        auto channel = channel_;
        {
            const std::scoped_lock lock(channel->mutex);
            channel->bytes.clear(); channel->error.clear(); channel->done = false;
        }
        request.set("wire_version", 1);
        const auto bytes = json::write(request, {.indent = 0}) + "\n";
        if (bytes.size() > kWireLimit) return Error{0, "Plugin request exceeded its size limit"};
        const auto deadline = std::chrono::steady_clock::now() + (activation ? 3s : 1s);
        // Таймер завершает процесс даже при заблокированной записи в stdin.
        const std::jthread watchdog([&](const std::stop_token& stop) {
            std::unique_lock lock(channel->mutex);
            while (!stop.stop_requested() && !channel->done && !channel->exited && channel->error.empty() &&
                   !cancelled() && std::chrono::steady_clock::now() < deadline)
                channel->condition.wait_for(lock, 10ms);
            if (!stop.stop_requested() && !channel->done && !channel->exited) {
                if (channel->error.empty()) channel->error = cancelled() ? "Plugin request cancelled" : "Plugin host exceeded its time limit";
                lock.unlock(); process_->kill(); channel->condition.notify_all();
            }
        });
        const auto sent = process_->write(bytes);
        if (!sent) { process_->kill(); return sent.error(); }
        std::string output;
        {
            std::unique_lock lock(channel->mutex);
            channel->condition.wait(lock, [&] { return channel->done || channel->exited || !channel->error.empty(); });
            if (!channel->error.empty()) return Error{0, channel->error};
            if (!channel->done) return Error{0, "Plugin host stopped unexpectedly: " + channel->stderr_text};
            output = channel->bytes;
        }
        auto result = json::parse(output, {.max_depth = 32});
        if (!result || !result->as_object() || !result->find("ok") || !result->find("ok")->as_bool())
            return Error{0, "Invalid plugin host response"};
        return std::move(*result);
    }
    void disable() { if (process_) { process_->kill(); process_.reset(); } active = false; disabled = true; }
    bool active = false;
    bool disabled = false;
private:
    std::shared_ptr<Channel> channel_;
    std::unique_ptr<platform::Process> process_;
};
json::Value error_result(std::string message) {
    json::Object result; result.set("ok", false); result.set("error", std::move(message)); return result;
}
std::string result_error(const json::Value& result) {
    const auto* error = result.find("error");
    return error && error->as_string() ? *error->as_string() : "Plugin failed";
}
}  // namespace
Service::Service(std::function<void()> wake, std::filesystem::path executable)
    : wake_(std::move(wake)), executable_(std::move(executable)), worker_([this](const std::stop_token& stop) { run(stop); }) {}
Service::~Service() { worker_.request_stop(); condition_.notify_all(); }
std::uint64_t Service::reload(std::filesystem::path root, std::vector<std::string> disabled) {
    const std::scoped_lock lock(mutex_);
    const auto generation = ++generation_;
    pending_.clear(); replies_.clear(); ready_.clear();
    Job job; job.generation = generation; job.method = "reload"; job.root = std::move(root); job.disabled = std::move(disabled);
    pending_.push_back(std::move(job)); condition_.notify_all();
    return generation;
}
Status Service::submit(Job job) {
    const std::scoped_lock lock(mutex_);
    if (job.depth > 8) return Error{0, "Plugin command/event chain is too deep"};
    if (pending_.size() >= 16) return Error{0, "Plugin job queue is full"};
    job.generation = generation_;
    pending_.push_back(std::move(job)); condition_.notify_one(); return {};
}
Status Service::command(std::string plugin, std::string name, Context context, json::Value args, int depth) {
    Job job; job.method = "command"; job.plugin = std::move(plugin); job.name = std::move(name);
    job.context = std::move(context); job.args = std::move(args); job.depth = depth;
    return submit(std::move(job));
}
Status Service::event(std::string name, Context context, int depth) {
    Job job; job.method = "event"; job.name = std::move(name); job.context = std::move(context); job.depth = depth;
    return submit(std::move(job));
}
Status Service::reply(std::string plugin, std::uint64_t generation, std::int64_t token,
                      json::Value context, json::Value result, int depth, bool invoke, std::string focus) {
    const std::scoped_lock lock(mutex_);
    if (generation != generation_) return {};
    if (token <= 0) return Error{0, "Invalid plugin UI callback id"};
    if (replies_.size() >= 128) return Error{0, "Plugin UI reply queue is full"};
    Job job; job.generation = generation; job.plugin = std::move(plugin); job.token = token;
    job.method = invoke && depth <= 8 ? "ui_reply" : "ui_drop";
    job.context.metadata = std::move(context); job.args = std::move(result); job.depth = depth;
    job.context.focus = std::move(focus);
    replies_.push_back(std::move(job)); condition_.notify_all();
    if (depth > 8) return Error{0, "Plugin UI callback chain is too deep"};
    return {};
}
std::deque<Update> Service::take() {
    const std::scoped_lock lock(mutex_);
    auto ready = std::exchange(ready_, {}); condition_.notify_all(); return ready;
}
void Service::publish(Update update) {
    {
        std::unique_lock lock(mutex_);
        if (!condition_.wait(lock, worker_.get_stop_token(), [&] { return ready_.size() < 64 || update.generation != generation_; })) return;
        if (update.generation != generation_) return;
        ready_.push_back(std::move(update));
    }
    if (wake_) wake_();
}
void Service::run(const std::stop_token& stop) {
    std::shared_ptr<const Catalog> catalog;
    std::map<std::string, std::unique_ptr<Session>, std::less<>> sessions;
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            if (!condition_.wait(lock, stop, [&] { return !pending_.empty() || !replies_.empty(); })) return;
            auto& queue = replies_.empty() ? pending_ : replies_;
            job = std::move(queue.front()); queue.pop_front();
        }
        const auto cancelled = [&] { return stop.stop_requested() || generation_ != job.generation; };
        if (cancelled()) continue;
        if (job.method == "reload") {
            sessions.clear();
            catalog = std::make_shared<const Catalog>(discover(job.root, job.disabled));
            Update update; update.generation = job.generation; update.catalog = catalog;
            publish(std::move(update)); continue;
        }
        if (!catalog) continue;
        if (job.method == "ui_reply" || job.method == "ui_drop") {
            // Никогда не активировать новый хост ради старого callback.
            const auto session = sessions.find(job.plugin);
            if (session == sessions.end() || !session->second || !session->second->active || session->second->disabled) continue;
            json::Object request; request.set("method", job.method); request.set("token", job.token);
            request.set("context", job.context.metadata); request.set("args", job.args);
            auto result = session->second->call(std::move(request), false, cancelled);
            Update update; update.generation = job.generation; update.plugin = job.plugin;
            update.context = std::move(job.context.metadata); update.depth = job.depth;
            update.focus = std::move(job.context.focus);
            if (!result) { session->second->disable(); update.result = error_result(result.error().message); }
            else {
                if (const auto* fatal = result->find("fatal"); fatal && fatal->as_bool() == true) session->second->disable();
                update.result = std::move(*result);
            }
            update.stopped = session->second->disabled;
            publish(std::move(update)); continue;
        }
        auto context = std::move(job.context.metadata);
        if (job.context.text) {
            // Снимок захвачен в UI за O(1); обход дерева и проверка текста — только здесь.
            constexpr std::size_t kTextLimit = std::size_t{1} << 20U;
            if (job.context.text->size() <= kTextLimit && context.as_object()) {
                auto text = job.context.text->text();
                if (utf8::is_valid(text)) context.as_object()->set("text", std::move(text));
                else context.as_object()->set("read_only", true);
            } else if (context.as_object()) { context.as_object()->set("read_only", true); }
        }
        std::function<Status(const Manifest&)> ensure = [&](const Manifest& manifest) -> Status {
            if (cancelled()) return Error{0, "Plugin request cancelled"};
            auto& session = sessions[manifest.id];
            if (session && session->active) return {};
            if (session && session->disabled) return Error{0, manifest.id + " is disabled until reload"};
            for (const auto& dependency : manifest.dependencies) {
                const auto item = std::ranges::find(catalog->plugins, dependency, &Manifest::id);
                if (item == catalog->plugins.end()) return Error{0, "Missing plugin dependency"};
                const auto status = ensure(*item);
                if (!status) return status;
            }
            session = std::make_unique<Session>();
            if (manifest.entry.empty()) { session->active = true; return {}; }  // без процесса, с кешем зависимостей
            auto executable = executable_.empty() ? fs::executable_path() : Result<std::filesystem::path>(executable_);
            if (!executable) { session->disable(); return executable.error(); }
            auto started = session->start(*executable);
            if (!started) { session->disable(); return started; }
            json::Object request;
            request.set("method", "activate"); request.set("manifest", manifest.source); request.set("root", fs::to_utf8(manifest.root));
            auto result = session->call(std::move(request), true, cancelled);
            if (!result || result->find("ok")->as_bool() != true) {
                const auto message = result ? result_error(*result) : result.error().message;
                session->disable(); return Error{0, message};
            }
            session->active = true;
            Update update; update.generation = job.generation; update.plugin = manifest.id; update.result = std::move(*result);
            publish(std::move(update)); return {};
        };
        for (const auto& manifest : catalog->plugins) {
            const bool selected = job.method == "command" ? manifest.id == job.plugin
                : std::ranges::find(manifest.events, job.name) != manifest.events.end();
            if (!selected || cancelled()) continue;
            Update update; update.generation = job.generation; update.plugin = manifest.id;
            update.context = context; update.depth = job.depth;
            update.focus = job.context.focus;
            if (job.method == "command" && std::ranges::find(manifest.commands, job.name, &Command::name) == manifest.commands.end()) {
                update.result = error_result("Unknown declared plugin command");
                publish(std::move(update)); continue;
            }
            const auto active = ensure(manifest);
            if (!active) { update.result = error_result(active.error().message); update.stopped = true; }
            else {
                json::Object request;
                request.set("method", job.method); request.set("name", job.name); request.set("context", context); request.set("args", job.args);
                auto result = sessions[manifest.id]->call(std::move(request), false, cancelled);
                if (!result) { sessions[manifest.id]->disable(); update.result = error_result(result.error().message); }
                else {
                    const auto* fatal = result->find("fatal");
                    if (fatal && fatal->as_bool() == true) sessions[manifest.id]->disable();
                    update.result = std::move(*result);
                }
                update.stopped = sessions[manifest.id]->disabled;
            }
            publish(std::move(update));
        }
    }
}
}  // namespace b3ed::plugins
