// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Открытые буферы окна: открытие без дублей (тот же файл — тот же буфер), нумерация
// безымянных, недавно закрытые файлы (Ctrl+Shift+T), общее для всех автосохранение.

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "workspace/buffer.hpp"

namespace b3ed {

class Workspace {
public:
    static constexpr std::size_t kMaxClosed = 50;

    // Открыть файл или вернуть уже открытый (сравнение — по самому файлу: ссылки,
    // «..»). opened = false — буфер уже был.
    struct Opened {
        Buffer* buffer;
        bool opened;
    };
    Result<Opened> open(const std::filesystem::path& path);
    // Новый безымянный буфер (номер — наименьший свободный).
    Buffer& new_untitled(std::string_view text = {});
    Buffer& add(std::unique_ptr<Buffer> buffer);
    Buffer& add_recovered(std::unique_ptr<Buffer> buffer, std::string name = {});
    void set_file_verifier(std::shared_ptr<FileVerifier> verifier);
    const std::shared_ptr<FileVerifier>& file_verifier() const noexcept { return verifier_; }

    Buffer* find(const std::filesystem::path& path) const;
    Buffer* find(std::uint64_t id) const;
    // Закрыть буфер (виды должны быть закрыты раньше). Файл запоминается для reopen.
    void close(const Buffer& buffer);
    // Файл или каталог переместили: пути буферов внутри него (и недавно закрытых) — новые.
    // Возвращает затронутые буферы.
    std::vector<Buffer*> relocate(const std::filesystem::path& from, const std::filesystem::path& to);
    // Путь последнего закрытого файла, который сейчас не открыт.
    std::optional<std::filesystem::path> pop_closed();
    // Недавно закрытые (последний — в конце): для сессии.
    const std::vector<std::filesystem::path>& closed() const noexcept { return closed_; }
    void set_closed(std::vector<std::filesystem::path> paths);

    const std::vector<std::unique_ptr<Buffer>>& buffers() const noexcept { return buffers_; }
    std::size_t modified_count() const;

    // ---- автосохранение всех буферов
    void configure_auto_save(AutoSave::Mode mode, std::chrono::milliseconds delay);
    AutoSave::Mode auto_save_mode() const noexcept { return mode_; }
    std::chrono::milliseconds auto_save_delay() const noexcept { return delay_; }
    // Ближайший срок автосохранения среди буферов.
    std::optional<Buffer::Clock::time_point> next_auto_save() const;

private:
    std::shared_ptr<FileVerifier> verifier_;
    std::vector<std::unique_ptr<Buffer>> buffers_;
    std::vector<std::filesystem::path> closed_;  // последний — в конце
    AutoSave::Mode mode_ = AutoSave::Mode::kOff;
    std::chrono::milliseconds delay_{1000};
};

// Один и тот же файл? (существующие — по устройству и inode; иначе — по нормализованному пути)
bool same_file(const std::filesystem::path& a, const std::filesystem::path& b);

}  // namespace b3ed
