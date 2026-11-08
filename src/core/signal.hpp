// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Signal<Args...> — список подписчиков с RAII-отпиской.
//
//   Connection c = doc.on_change().connect([](const DocumentChange& ch) { ... });
//   // подписка живёт, пока жив c (или до c.disconnect())
//
// Свойства:
//  * Connection можно безопасно пережить источник: отписка от уже уничтоженного
//    Signal ничего не делает.
//  * Во время emit() можно подписываться и отписываться (в том числе отписать
//    самого себя): новые слоты не вызываются в текущем emit, отписанные — больше
//    не вызываются.
//  * Не потокобезопасен: используется из одного (UI) потока.

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace b3ed {

class Connection {
public:
    Connection() = default;
    explicit Connection(std::function<void()> disconnect) : disconnect_(std::move(disconnect)) {}
    Connection(Connection&& o) noexcept : disconnect_(std::exchange(o.disconnect_, nullptr)) {}
    Connection& operator=(Connection&& o) noexcept {
        if (this != &o) {
            disconnect();
            disconnect_ = std::exchange(o.disconnect_, nullptr);
        }
        return *this;
    }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() { disconnect(); }

    void disconnect() {
        if (auto fn = std::exchange(disconnect_, nullptr)) fn();
    }
    bool connected() const noexcept { return static_cast<bool>(disconnect_); }

private:
    std::function<void()> disconnect_;
};

template <class... Args>
class Signal {
public:
    using Slot = std::function<void(Args...)>;

    Signal() = default;
    Signal(const Signal&) = delete;
    Signal& operator=(const Signal&) = delete;
    // Перемещение переносит подписчиков: Connection'ы продолжают работать.
    Signal(Signal&&) noexcept = default;
    Signal& operator=(Signal&&) noexcept = default;
    ~Signal() = default;

    [[nodiscard]] Connection connect(Slot slot) {
        const std::size_t id = state_->next_id++;
        state_->slots.push_back({id, std::make_shared<Slot>(std::move(slot))});
        return Connection([weak = std::weak_ptr<State>(state_), id] {
            if (auto s = weak.lock()) s->remove(id);
        });
    }

    void emit(Args... args) const {
        // Копия списка: подписки/отписки внутри слотов не ломают обход.
        const auto snapshot = state_->slots;
        for (const auto& entry : snapshot) {
            if (state_->contains(entry.id)) (*entry.slot)(args...);
        }
    }

    std::size_t size() const noexcept { return state_->slots.size(); }

private:
    struct Entry {
        std::size_t id;
        std::shared_ptr<Slot> slot;  // shared — слот жив до конца текущего emit
    };
    struct State {
        std::vector<Entry> slots;
        std::size_t next_id = 1;

        void remove(std::size_t id) {
            std::erase_if(slots, [id](const Entry& e) { return e.id == id; });
        }
        bool contains(std::size_t id) const {
            return std::ranges::any_of(slots, [id](const Entry& e) { return e.id == id; });
        }
    };

    std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace b3ed
