// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// UI только ставит задания и забирает результаты. I/O, процессы и ожидание — в фоне.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <optional>
#include <map>
#include <chrono>
#include <set>
#include "core/piece_tree.hpp"
#include "plugins/manifest.hpp"
#include "plugins/tasks.hpp"

namespace b3ed::plugins {
class HostSession;
class FileRead;
class FileWrite;
class TaskProcess;
class TaskHttp;
class ReadWake;
struct CancellationState {
    std::atomic<bool> cancelled{false};
    std::int64_t version = 0;
};
struct Context {
    json::Value metadata = json::Object{};
    std::optional<TextSnapshot> text;
    std::string focus;
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегатные вызовы без настроек
    config::SettingLayers settings = {};  // приватный снимок; в Lua не передаётся
    std::shared_ptr<CancellationState> resource = nullptr;  // срок жизни действия формы
};
struct Update {
    std::uint64_t generation = 0;
    std::shared_ptr<const Catalog> catalog;
    std::string plugin;
    json::Value context;
    json::Value result;
    int depth = 0;
    bool stopped = false;
    std::string focus;
    std::shared_ptr<CancellationState> document;
    std::shared_ptr<CancellationState> task;
    bool automatic = false;
    std::shared_ptr<CancellationState> resource = nullptr;
    std::int64_t task_token = 0;
    bool command = false;
    bool reply = false;
};
class Service {
public:
    explicit Service(std::function<void()> wake, std::filesystem::path executable = {});
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;
    Service(Service&&) = delete;
    Service& operator=(Service&&) = delete;
    std::uint64_t reload(std::filesystem::path root, std::vector<std::string> disabled);
    Status command(std::string plugin, std::string name, Context context, json::Value args, int depth = 0);
    Status event(std::string name, Context context, int depth = 0, json::Value args = json::Object{});
    Status activate_language(Context context, int depth = 0);
    void invalidate_document(std::uint64_t buffer, std::int64_t version = -1);
    void cancel_tasks();
    void invalidate_resource(const std::shared_ptr<CancellationState>& resource);
    // Ответы UI имеют отдельную очередь: обычные команды не могут вытеснить освобождение callback.
    Status reply(std::string plugin, std::uint64_t generation, std::int64_t token,
                 json::Value context, json::Value result, int depth, bool invoke = true, std::string focus = {},
                 std::shared_ptr<CancellationState> document = {}, std::shared_ptr<CancellationState> resource = {});
    std::deque<Update> take();
private:
    struct Job {
        std::uint64_t generation = 0;
        std::uint64_t task_generation = 0;
        std::string method;
        std::string plugin;
        std::string name;
        Context context;
        json::Value args;
        int depth = 0;
        std::int64_t token = 0;
        std::filesystem::path root;
        std::vector<std::string> disabled;
        std::shared_ptr<CancellationState> document;
        std::shared_ptr<CancellationState> task;
        std::shared_ptr<CancellationState> resource;
        TaskSchedule schedule;
        std::shared_ptr<FileRead> read;
        std::shared_ptr<FileWrite> write;
        std::shared_ptr<TaskProcess> process;
        std::shared_ptr<TaskHttp> http;
        std::string task_error;
    };
    struct Change { Job job; std::chrono::steady_clock::time_point due; };
    Status submit(Job job);
    void publish(Update update);
    void run(const std::stop_token& stop);
    bool next_job(const std::stop_token& stop, Job& job);
    void process(Job job, const std::stop_token& stop);
    void process_callback(Job job, const std::stop_token& stop);
    Status suspend_task(Job& job, const json::Value& result, std::chrono::milliseconds wait, const std::stop_token& stop);
    void process_tasks(const Job& source, const json::Value& result, const std::stop_token& stop);
    Status ensure(const Manifest& manifest, const Job& source, const std::stop_token& stop);
    Job scoped_job(const Job& source, const Manifest& manifest);
    void invoke(const Job& job, const Manifest& manifest, const std::stop_token& stop);
    std::shared_ptr<CancellationState> document_locked(const json::Value& context);
    void invalidate_locked(std::uint64_t buffer, std::int64_t version);
    void signal_locked();
    static bool cancelled(const Job& job);
    static Update update_for(const Job& job, std::string plugin);
    std::function<void()> wake_;
    std::filesystem::path executable_;
    std::atomic<std::uint64_t> generation_{0};
    std::mutex mutex_;
    std::condition_variable_any condition_;
    std::deque<Job> pending_;
    std::deque<Job> replies_;
    std::deque<Update> ready_;
    std::deque<Job> closed_;
    std::deque<Job> tasks_;
    std::map<std::uint64_t, Change> changes_;
    std::map<std::uint64_t, std::shared_ptr<CancellationState>> documents_;
    std::shared_ptr<CancellationState> active_task_;
    std::uint64_t wake_serial_ = 0;
    std::uint64_t task_generation_ = 0;
    std::shared_ptr<const Catalog> catalog_;
    std::map<std::string, std::unique_ptr<HostSession>, std::less<>> sessions_;
    std::set<std::string> settings_diagnostics_;  // только поток сервиса
    std::shared_ptr<ReadWake> read_wake_;
    std::jthread worker_;
};
}  // namespace b3ed::plugins
