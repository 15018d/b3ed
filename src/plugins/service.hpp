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
#include "core/piece_tree.hpp"
#include "plugins/manifest.hpp"

namespace b3ed::plugins {
struct Context {
    json::Value metadata = json::Object{};
    std::optional<TextSnapshot> text;
    std::string focus;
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
    Status event(std::string name, Context context, int depth = 0);
    // Ответы UI имеют отдельную очередь: обычные команды не могут вытеснить освобождение callback.
    Status reply(std::string plugin, std::uint64_t generation, std::int64_t token,
                 json::Value context, json::Value result, int depth, bool invoke = true, std::string focus = {});
    std::deque<Update> take();
private:
    struct Job {
        std::uint64_t generation = 0;
        std::string method;
        std::string plugin;
        std::string name;
        Context context;
        json::Value args;
        int depth = 0;
        std::int64_t token = 0;
        std::filesystem::path root;
        std::vector<std::string> disabled;
    };
    Status submit(Job job);
    void publish(Update update);
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    std::filesystem::path executable_;
    std::atomic<std::uint64_t> generation_{0};
    std::mutex mutex_;
    std::condition_variable_any condition_;
    std::deque<Job> pending_;
    std::deque<Job> replies_;
    std::deque<Update> ready_;
    std::jthread worker_;
};
}  // namespace b3ed::plugins
