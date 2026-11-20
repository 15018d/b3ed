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
#include "plugins/effects.hpp"
#include "plugins/settings.hpp"
#include "plugins/file_io.hpp"
#include "plugins/file_write.hpp"
#include "plugins/process_io.hpp"
#include "plugins/http_io.hpp"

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
}  // namespace
class HostSession {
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
    bool startup_sent = false;
private:
    std::shared_ptr<Channel> channel_;
    std::unique_ptr<platform::Process> process_;
};
namespace {
json::Value error_result(std::string message) {
    json::Object result; result.set("ok", false); result.set("error", std::move(message)); return result;
}
std::string result_error(const json::Value& result) {
    const auto* error = result.find("error");
    return error && error->as_string() ? *error->as_string() : "Plugin failed";
}
std::int64_t integer(const json::Value& value, std::string_view key) {
    const auto* item = value.find(key); return item ? item->as_integer().value_or(0) : 0;
}
bool invalid(const std::shared_ptr<CancellationState>& state) { return state && state->cancelled; }
bool discard(const Update& update) { return update.automatic && !update.stopped && (invalid(update.document) || invalid(update.task) || invalid(update.resource)); }
}  // namespace
Service::Service(std::function<void()> wake, std::filesystem::path executable)
    : wake_(std::move(wake)), executable_(std::move(executable)),
      read_wake_(std::make_shared<ReadWake>([this] { const std::scoped_lock lock(mutex_); signal_locked(); })),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}
Service::~Service() { read_wake_->close(); worker_.request_stop(); condition_.notify_all(); }
void Service::signal_locked() { ++wake_serial_; condition_.notify_all(); }
bool Service::cancelled(const Job& job) { return invalid(job.document) || invalid(job.task) || invalid(job.resource); }
Update Service::update_for(const Job& job, std::string plugin) {
    Update update; update.generation = job.generation; update.plugin = std::move(plugin);
    update.context = job.context.metadata; update.depth = job.depth; update.focus = job.context.focus;
    update.document = job.document; update.task = job.task; update.resource = job.resource;
    update.task_token = job.method == "task_step" || job.method == "task_drop" ? job.token : 0;
    update.command = job.method == "command";
    update.reply = job.method == "ui_reply" || job.method == "ui_drop";
    update.automatic = job.resource || job.method == "task_step" || job.method == "task_drop" || job.method == "activate_language" ||
        (job.method == "event" && job.name != "startup" && job.name != "document_closed");
    return update;
}
std::shared_ptr<CancellationState> Service::document_locked(const json::Value& context) {
    const auto id = integer(context, "buffer");
    if (id <= 0) return {};
    auto& current = documents_[static_cast<std::uint64_t>(id)];
    const auto version = integer(context, "version");
    if (!current) { current = std::make_shared<CancellationState>(); current->version = version; }
    if (current->version == version) return current;
    auto stale = std::make_shared<CancellationState>(); stale->version = version; stale->cancelled = true; return stale;
}
void Service::invalidate_locked(std::uint64_t buffer, std::int64_t version) {
    const auto found = documents_.find(buffer);
    if (found != documents_.end()) { found->second->cancelled = true; documents_.erase(found); }
    if (version < 0) changes_.erase(buffer);
    if (version >= 0) {
        auto state = std::make_shared<CancellationState>(); state->version = version;
        documents_[buffer] = std::move(state);
    }
}
void Service::invalidate_document(std::uint64_t buffer, std::int64_t version) {
    const std::scoped_lock lock(mutex_); invalidate_locked(buffer, version); signal_locked();
}
void Service::invalidate_resource(const std::shared_ptr<CancellationState>& resource) {
    if (!resource) return;
    resource->cancelled = true;
    const std::scoped_lock lock(mutex_); signal_locked();
}
void Service::cancel_tasks() {
    const std::scoped_lock lock(mutex_);
    ++task_generation_;
    for (const auto& job : tasks_) if (job.task) job.task->cancelled = true;
    if (active_task_) active_task_->cancelled = true;
    // Завершённый callback мог ждать доставки в UI.
    for (const auto& update : ready_) if (update.task) update.task->cancelled = true;
    signal_locked();
}
std::uint64_t Service::reload(std::filesystem::path root, std::vector<std::string> disabled) {
    const std::scoped_lock lock(mutex_);
    const auto generation = ++generation_;
    for (auto& [unused, state] : documents_) state->cancelled = true;
    documents_.clear(); pending_.clear(); replies_.clear(); closed_.clear(); changes_.clear(); tasks_.clear(); ready_.clear();
    if (active_task_) active_task_->cancelled = true;
    Job job; job.generation = generation; job.method = "reload"; job.root = std::move(root); job.disabled = std::move(disabled);
    pending_.push_back(std::move(job)); signal_locked(); return generation;
}
Status Service::submit(Job job) {
    const std::scoped_lock lock(mutex_);
    if (job.depth > 8) return Error{0, "Plugin command/event chain is too deep"};
    if (pending_.size() >= 16) return Error{0, "Plugin job queue is full"};
    job.generation = generation_; job.task_generation = task_generation_; job.document = document_locked(job.context.metadata);
    job.resource = job.context.resource;
    pending_.push_back(std::move(job)); signal_locked(); return {};
}
Status Service::command(std::string plugin, std::string name, Context context, json::Value args, int depth) {
    Job job; job.method = "command"; job.plugin = std::move(plugin); job.name = std::move(name);
    job.context = std::move(context); job.args = std::move(args); job.depth = depth; return submit(std::move(job));
}
Status Service::activate_language(Context context, int depth) {
    Job job; job.method = "activate_language"; job.context = std::move(context); job.depth = depth; job.args = json::Object{};
    return submit(std::move(job));
}
Status Service::event(std::string name, Context context, int depth, json::Value args) {
    Job job; job.method = "event"; job.name = std::move(name); job.context = std::move(context); job.depth = depth; job.args = std::move(args);
    if (job.name != "document_changed" && job.name != "document_closed") return submit(std::move(job));
    const std::scoped_lock lock(mutex_);
    if (depth > 8) return Error{0, "Plugin command/event chain is too deep"};
    const auto id = integer(job.context.metadata, "buffer");
    if (id <= 0) return Error{0, "Document events require a source buffer"};
    job.generation = generation_;
    job.task_generation = task_generation_;
    if (job.name == "document_closed") {
        invalidate_locked(static_cast<std::uint64_t>(id), -1);
        if (closed_.size() >= 128) return Error{0, "Plugin document close queue is full"};
        if (job.context.metadata.as_object()) {
            job.context.metadata.as_object()->erase("text");
            job.context.metadata.as_object()->set("closed", true); job.context.metadata.as_object()->set("read_only", true);
        }
        job.context.text.reset(); closed_.push_back(std::move(job));
    } else {
        const auto buffer = static_cast<std::uint64_t>(id);
        const auto state = documents_.find(buffer);
        if (state == documents_.end() || state->second->version != integer(job.context.metadata, "version"))
            invalidate_locked(buffer, integer(job.context.metadata, "version"));
        const auto previous = changes_.find(buffer);
        if (previous == changes_.end() && changes_.size() >= 64) return Error{0, "Plugin document change queue is full"};
        if (previous != changes_.end() && job.args.as_object()) {
            job.args.as_object()->set("previous_version", integer(previous->second.job.args, "previous_version"));
            job.args.as_object()->set("count", std::min(std::int64_t{1000000000}, integer(previous->second.job.args, "count") + integer(job.args, "count")));
            const auto* cause = job.args.find("cause"); const auto* old_cause = previous->second.job.args.find("cause");
            if (cause && old_cause && *cause != *old_cause) job.args.as_object()->set("cause", "mixed");
        }
        job.document = document_locked(job.context.metadata);
        changes_[buffer] = Change{std::move(job), std::chrono::steady_clock::now() + 75ms};
    }
    signal_locked(); return {};
}
Status Service::reply(std::string plugin, std::uint64_t generation, std::int64_t token,
                      json::Value context, json::Value result, int depth, bool invoke, std::string focus,
                      std::shared_ptr<CancellationState> document, std::shared_ptr<CancellationState> resource) {
    const std::scoped_lock lock(mutex_);
    if (generation != generation_) return {};
    if (token <= 0) return Error{0, "Invalid plugin UI callback id"};
    if (replies_.size() >= 128) return Error{0, "Plugin UI reply queue is full"};
    Job job; job.generation = generation; job.plugin = std::move(plugin); job.token = token;
    job.method = invoke && depth <= 8 ? "ui_reply" : "ui_drop";
    job.context.metadata = std::move(context); job.args = std::move(result); job.depth = depth; job.context.focus = std::move(focus);
    job.task_generation = task_generation_;
    job.document = document ? std::move(document) : document_locked(job.context.metadata);
    job.resource = std::move(resource); job.context.resource = job.resource;
    replies_.push_back(std::move(job)); signal_locked();
    if (depth > 8) return Error{0, "Plugin UI callback chain is too deep"};
    return {};
}
std::deque<Update> Service::take() {
    const std::scoped_lock lock(mutex_);
    auto ready = std::exchange(ready_, {});
    std::erase_if(ready, discard); signal_locked(); return ready;
}
void Service::publish(Update update) {
    {
        std::unique_lock lock(mutex_);
        if (!condition_.wait(lock, worker_.get_stop_token(), [&] { return ready_.size() < 64 || update.generation != generation_ || discard(update); })) return;
        if (update.generation != generation_ || discard(update)) return;
        ready_.push_back(std::move(update));
    }
    if (wake_) wake_();
}
bool Service::next_job(const std::stop_token& stop, Job& job) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        const auto now = std::chrono::steady_clock::now();
        const auto change = std::ranges::min_element(changes_, {}, [](const auto& entry) { return entry.second.due; });
        const auto drop = std::ranges::find_if(tasks_, [&](const auto& task) { return cancelled(task) || task.schedule.expired(now); });
        std::deque<Job>* queue = nullptr;
        if (!replies_.empty()) { queue = &replies_; }
        else if (!closed_.empty()) { queue = &closed_; }
        else if (drop != tasks_.end()) {
            job = std::move(*drop); tasks_.erase(drop); job.method = "task_drop";
            if (!cancelled(job)) job.task_error = "Plugin task exceeded its scheduling budget";
            return true;
        } else if (!pending_.empty()) { queue = &pending_; }
        else if (change != changes_.end() && change->second.due <= now) {
            job = std::move(change->second.job); changes_.erase(change); return true;
        }
        if (queue) {
            job = std::move(queue->front()); queue->pop_front(); active_task_ = job.task; return true;
        }
        const auto runnable = std::ranges::find_if(tasks_, [&](const auto& task) {
            if (task.read) return task.read->ready();
            if (task.write) return task.write->ready();
            if (task.process) return task.process->ready();
            if (task.http) return task.http->ready();
            return task.schedule.runnable(now);
        });
        if (runnable != tasks_.end()) {
            job = std::move(*runnable); tasks_.erase(runnable); active_task_ = job.task; return true;
        }
        const auto serial = wake_serial_;
        std::optional<std::chrono::steady_clock::time_point> due;
        if (change != changes_.end()) due = change->second.due;
        for (const auto& task : tasks_) {
            if (!due || task.schedule.wake_at() < *due) due = task.schedule.wake_at();
            if (task.read && (!due || task.read->deadline() < *due)) due = task.read->deadline();
            if (task.write && (!due || task.write->deadline() < *due)) due = task.write->deadline();
            if (task.process && (!due || task.process->deadline() < *due)) due = task.process->deadline();
            if (task.http && (!due || task.http->deadline() < *due)) due = task.http->deadline();
        }
        if (due) condition_.wait_until(lock, stop, *due, [&] { return wake_serial_ != serial; });
        else condition_.wait(lock, stop, [&] { return wake_serial_ != serial; });
    }
    return false;
}
Service::Job Service::scoped_job(const Job& source, const Manifest& manifest) {
    Job result = source;
    result.plugin = manifest.id;
    auto resolved = resolve_settings(manifest, source.context.settings);
    if (auto* object = result.context.metadata.as_object()) object->set("settings", std::move(resolved.values));
    for (const auto& diagnostic : resolved.diagnostics) {
        if (settings_diagnostics_.size() >= 256 || !settings_diagnostics_.insert(diagnostic).second) continue;
        Update update; update.generation = source.generation; update.plugin = manifest.id;
        update.result = error_result(diagnostic); publish(std::move(update));
    }
    return result;
}
Status Service::ensure(const Manifest& manifest, const Job& source, const std::stop_token& stop) {
    const auto generation = source.generation;
    const auto obsolete = [&] { return stop.stop_requested() || generation_ != generation; };
    if (obsolete()) return Error{0, "Plugin request cancelled"};
    auto& session = sessions_[manifest.id];
    if (session && session->active) return {};
    if (session && session->disabled) return Error{0, manifest.id + " is disabled until reload"};
    for (const auto& dependency : manifest.dependencies) {
        const auto item = std::ranges::find(catalog_->plugins, dependency, &Manifest::id);
        if (item == catalog_->plugins.end()) return Error{0, "Missing plugin dependency"};
        const auto status = ensure(*item, source, stop); if (!status) return status;
    }
    session = std::make_unique<HostSession>();
    if (manifest.entry.empty()) { session->active = true; return {}; }
    auto executable = executable_.empty() ? fs::executable_path() : Result<std::filesystem::path>(executable_);
    if (!executable) { session->disable(); return executable.error(); }
    auto started = session->start(*executable);
    if (!started) { session->disable(); return started; }
    json::Object request; request.set("method", "activate"); request.set("manifest", manifest.source); request.set("root", fs::to_utf8(manifest.root));
    auto result = session->call(std::move(request), true, obsolete);
    if (!result || result->find("ok")->as_bool() != true) {
        const auto message = result ? result_error(*result) : result.error().message;
        session->disable(); return Error{0, message};
    }
    session->active = true;
    Update update; update.generation = generation; update.plugin = manifest.id; update.result = std::move(*result);
    publish(std::move(update));
    if (manifest.activation_languages && std::ranges::find(manifest.events, "startup") != manifest.events.end()) {
        session->startup_sent = true;
        auto startup = scoped_job(source, manifest); startup.method = "event"; startup.name = "startup"; startup.args = json::Object{};
        invoke(startup, manifest, stop);
        if (session->disabled) return Error{0, "Plugin stopped during deferred startup"};
    }
    return {};
}
void Service::process_tasks(const Job& source, const json::Value& result, const std::stop_token& stop) {
    const auto* text = source.context.metadata.find("text");
    auto plan = plan_effects(result, text && text->as_string() ? std::string_view(*text->as_string()) : std::string_view{});
    if (!plan || plan->tasks.empty()) return;
    for (const auto& operation : plan->tasks) {
        Job task = source; task.method = "task_step"; task.name = operation.id; task.token = operation.token;
        task.depth = source.depth + 1; task.schedule = TaskSchedule{};
        task.read.reset();
        task.write.reset();
        task.process.reset();
        task.http.reset();
        task.context.text.reset(); task.task = std::make_shared<CancellationState>();
        task.args = json::Object{};
        bool admitted = false;
        bool scheduling_cancelled = false;
        {
            const std::scoped_lock lock(mutex_);
            std::erase_if(tasks_, [&](const auto& old) {
                const bool same = old.plugin == source.plugin && old.name == operation.id &&
                    integer(old.context.metadata, "buffer") == integer(source.context.metadata, "buffer");
                if (same && old.resource && old.resource != source.resource) old.resource->cancelled = true;
                return same;
            });
            const auto* closed = source.context.metadata.find("closed");
            scheduling_cancelled = cancelled(source) || source.generation != generation_ || source.task_generation != task_generation_;
            if (operation.token > 0 && integer(source.context.metadata, "buffer") > 0 && (!closed || closed->as_bool() != true) &&
                !scheduling_cancelled && source.depth < 8 && tasks_.size() < 16) {
                tasks_.push_back(std::move(task)); admitted = true; signal_locked();
            }
        }
        if (operation.token <= 0 || admitted) continue;
        const auto session = sessions_.find(source.plugin);
        if (session == sessions_.end() || !session->second || !session->second->active || session->second->disabled) continue;
        json::Object drop; drop.set("method", "task_drop"); drop.set("token", operation.token);
        const auto dropped = session->second->call(std::move(drop), false, [&] { return stop.stop_requested() || source.generation != generation_; });
        if (!dropped) session->second->disable();
        if (!scheduling_cancelled || session->second->disabled) {
            auto update = update_for(source, source.plugin); update.result = error_result("Plugin task queue is full or task chain is too deep");
            update.stopped = session->second->disabled; publish(std::move(update));
        }
    }
}
Status Service::suspend_task(Job& job, const json::Value& result, std::chrono::milliseconds wait, const std::stop_token& stop) {
    const auto failed = [&](json::Value error) {
        json::Object args; args.set("io_result", std::move(error)); job.args = std::move(args);
        job.schedule.defer(std::chrono::steady_clock::now(), std::chrono::milliseconds{0});
    };
    auto schedule = job.schedule; schedule.suspend();
    const auto cancelled = [document = job.document, task = job.task, resource = job.resource, stop, schedule] {
        return invalid(document) || invalid(task) || invalid(resource) || stop.stop_requested() || schedule.expired(std::chrono::steady_clock::now());
    };
    const auto wake = [signal = read_wake_] { signal->notify(); };
    if (const auto* options = result.find("task_read_file")) {
        const auto request = parse_read_request(*options);
        if (!request) return request.error();
        const auto executable = executable_.empty() ? fs::executable_path() : Result<std::filesystem::path>(executable_);
        auto read = executable ? FileRead::start(*executable, *request, wake) : Result<std::shared_ptr<FileRead>>(executable.error());
        if (read) { job.read = std::move(*read); job.schedule = schedule; }
        else { failed(read_error("worker_failed", read.error().message)); }
    } else if (const auto* write_options = result.find("task_write_file")) {
        const auto request = parse_write_operation(*write_options);
        if (!request) return request.error();
        auto write = FileWrite::start(*request, wake, cancelled);
        if (write) { job.write = std::move(*write); job.schedule = schedule; }
        else { failed(write_error("worker_failed", write.error().message)); }
    } else if (const auto* http_options = result.find("task_http_request")) {
        const auto request = parse_http_request(*http_options);
        if (!request) return request.error();
        const auto executable = executable_.empty() ? fs::executable_path() : Result<std::filesystem::path>(executable_);
        auto http = executable ? TaskHttp::start(*request, *executable, wake, cancelled) : Result<std::shared_ptr<TaskHttp>>(executable.error());
        if (http) { job.http = std::move(*http); job.schedule = schedule; }
        else { failed(read_error("worker_failed", http.error().message)); }
    } else if (const auto* process_options = result.find("task_run_process")) {
        const auto request = parse_process_request(*process_options);
        if (!request) return request.error();
        auto process = TaskProcess::start(*request, wake, cancelled);
        if (process) { job.process = std::move(*process); job.schedule = schedule; }
        else { failed(process_error("worker_failed", process.error().message)); }
    } else {
        job.schedule.defer(std::chrono::steady_clock::now(), wait);
    }
    return {};
}
void Service::process_callback(Job job, const std::stop_token& stop) {
    const auto session = sessions_.find(job.plugin);
    if (session == sessions_.end() || !session->second || !session->second->active || session->second->disabled) return;
    if (job.method == "task_step" && cancelled(job)) job.method = "task_drop";
    if (job.method == "ui_reply" && invalid(job.resource)) job.method = "ui_drop";
    json::Object request; request.set("method", job.method); request.set("token", job.token);
    if (job.read) {
        if (job.method == "task_step") request.set("io_result", job.read->take());
        job.read.reset();
    }
    if (job.write) {
        if (job.method == "task_step") request.set("io_result", job.write->take());
        job.write.reset();
    }
    if (job.process) {
        if (job.method == "task_step") request.set("io_result", job.process->take());
        job.process.reset();
    }
    if (job.http) {
        if (job.method == "task_step") request.set("io_result", job.http->take());
        job.http.reset();
    }
    if (job.method == "task_step" && !job.args.is_null() && job.args.find("io_result")) {
        request.set("io_result", *job.args.find("io_result"));
        job.args = json::Object{};
    }
    if (job.method == "ui_reply" || job.method == "ui_drop") {
        request.set("context", job.context.metadata); request.set("args", job.args);
    }
    auto result = session->second->call(std::move(request), false, [&] { return stop.stop_requested() || generation_ != job.generation; });
    if (result) {
        if (const auto* fatal = result->find("fatal"); fatal && fatal->as_bool() == true) session->second->disable();
        if (!session->second->disabled && job.method == "task_step" && result->find("task_pending") && result->find("task_pending")->as_bool() == true) {
            const auto wait = parse_task_wait(*result);
            if (!wait) {
                result = wait.error();
            } else if (cancelled(job)) {
                job.method = "task_drop"; process_callback(std::move(job), stop);
                return;
            } else {
                if (const auto suspended = suspend_task(job, *result, *wait, stop); !suspended) {
                    session->second->disable();
                    {
                        const std::scoped_lock lock(mutex_);
                        std::erase_if(tasks_, [&](const auto& task) { return task.plugin == job.plugin; });
                    }
                    auto invalid = update_for(job, job.plugin); invalid.stopped = true;
                    invalid.result = error_result(suspended.error().message); publish(std::move(invalid)); return;
                }
                const std::scoped_lock lock(mutex_); tasks_.push_back(std::move(job)); signal_locked();
                return;
            }
        }
    }
    auto update = update_for(job, job.plugin);
    if (!result) { session->second->disable(); update.result = error_result(result.error().message); }
    else {
        if (!session->second->disabled) process_tasks(job, *result, stop);
        update.result = std::move(*result);
    }
    update.stopped = session->second->disabled;
    if (update.stopped) { const std::scoped_lock lock(mutex_); std::erase_if(tasks_, [&](const auto& task) { return task.plugin == job.plugin; }); }
    if (job.method == "task_drop" && !update.stopped) {
        if (job.task_error.empty()) return;
        update.result = error_result(job.task_error);
    }
    publish(std::move(update));
}
void Service::process(Job job, const std::stop_token& stop) {
    if (!catalog_) return;
    if (job.resource && cancelled(job) && job.method == "command") return;
    if (job.method == "ui_reply" || job.method == "ui_drop" || job.method == "task_step" || job.method == "task_drop") {
        process_callback(std::move(job), stop); return;
    }
    if ((job.method == "activate_language" || (job.method == "event" && job.name != "startup")) && cancelled(job)) return;
    if (job.context.text && job.context.metadata.as_object()) {
        if (job.context.text->size() <= (std::size_t{1} << 20U)) {
            auto text = job.context.text->text();
            if (utf8::is_valid(text)) job.context.metadata.as_object()->set("text", std::move(text));
            else job.context.metadata.as_object()->set("read_only", true);
        } else { job.context.metadata.as_object()->set("read_only", true); }
        job.context.text.reset();
    }
    for (const auto& manifest : catalog_->plugins) {
        if ((job.method == "activate_language" || (job.method == "event" && job.name != "startup")) && cancelled(job)) break;
        const auto existing = sessions_.find(manifest.id);
        const bool active = existing != sessions_.end() && existing->second && existing->second->active;
        const auto* language = job.context.metadata.find("language");
        const bool matches = manifest.activation_languages && language && language->as_string() &&
            std::ranges::find(*manifest.activation_languages, *language->as_string()) != manifest.activation_languages->end();
        const bool activation = (job.name == "document_opened" || job.method == "activate_language") && !active && matches;
        const bool subscribed = std::ranges::find(manifest.events, job.name) != manifest.events.end();
        bool selected = (subscribed || activation) && (!manifest.activation_languages || active || activation);
        if (job.method == "command") selected = manifest.id == job.plugin;
        else if (job.method == "activate_language") selected = activation;
        if (!selected || stop.stop_requested() || generation_ != job.generation) continue;
        auto source = scoped_job(job, manifest);
        auto update = update_for(source, manifest.id);
        if (job.method == "command" && std::ranges::find(manifest.commands, job.name, &Command::name) == manifest.commands.end()) {
            update.result = error_result("Unknown declared plugin command"); publish(std::move(update)); continue;
        }
        const auto status = ensure(manifest, job, stop);
        if (!status) {
            update.result = error_result(status.error().message); update.stopped = true; publish(std::move(update)); continue;
        }
        if ((job.method == "activate_language" || (job.method == "event" && job.name != "startup")) && cancelled(job)) continue;
        if (job.method == "activate_language") { source.method = "event"; source.name = "document_opened"; }
        const auto& session = sessions_[manifest.id];
        if ((manifest.activation_languages && source.method == "event" && source.name == "startup" && session->startup_sent) ||
            (source.method == "event" && std::ranges::find(manifest.events, source.name) == manifest.events.end())) continue;
        if (source.name == "startup" && source.method == "event") session->startup_sent = true;
        invoke(source, manifest, stop);
    }
}
void Service::invoke(const Job& job, const Manifest& manifest, const std::stop_token& stop) {
    auto update = update_for(job, manifest.id);
    auto& session = sessions_[manifest.id];
    json::Object request; request.set("method", job.method); request.set("name", job.name);
    request.set("context", job.context.metadata); request.set("args", job.args);
    auto result = session->call(std::move(request), false, [&] { return stop.stop_requested() || generation_ != job.generation; });
    if (!result) { session->disable(); update.result = error_result(result.error().message); }
    else {
        if (const auto* fatal = result->find("fatal"); fatal && fatal->as_bool() == true) session->disable();
        if (!session->disabled) process_tasks(job, *result, stop);
        update.result = std::move(*result);
    }
    update.stopped = session->disabled;
    if (update.stopped) { const std::scoped_lock lock(mutex_); std::erase_if(tasks_, [&](const auto& task) { return task.plugin == manifest.id; }); }
    publish(std::move(update));
}

void Service::run(const std::stop_token& stop) {
    Job job;
    while (next_job(stop, job)) {
        if (stop.stop_requested() || job.generation != generation_) continue;
        if (job.method == "reload") {
            sessions_.clear(); settings_diagnostics_.clear(); catalog_ = std::make_shared<const Catalog>(discover(job.root, job.disabled));
            Update update; update.generation = job.generation; update.catalog = catalog_; publish(std::move(update));
        } else { process(std::move(job), stop); }
    }
    sessions_.clear();
}
}  // namespace b3ed::plugins
