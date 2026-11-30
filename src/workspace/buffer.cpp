// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/buffer.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <format>
#include <utility>

#include "platform/fs.hpp"
#include "workspace/document_file.hpp"

namespace b3ed {
namespace {

std::uint64_t next_id() {
    static std::atomic<std::uint64_t> counter{0};
    return ++counter;
}

// Пути буферов — абсолютные и нормализованные: от них считаются заголовки, дерево
// проекта, диалоги; текущий каталог процесса не должен влиять на смысл пути.
std::filesystem::path absolute_path(const std::filesystem::path& p) {
    std::error_code ec;
    const std::filesystem::path abs = std::filesystem::absolute(p, ec);
    return (ec ? p : abs).lexically_normal();
}

}  // namespace

Buffer::Buffer(std::shared_ptr<Document> doc, int untitled_number)
    : id_(next_id()), doc_(std::move(doc)), untitled_number_(untitled_number) {
    connect_document();
}

Buffer::Buffer(std::shared_ptr<Document> doc, const std::filesystem::path& path)
    : id_(next_id()), doc_(std::move(doc)), path_(absolute_path(path)) {
    disk_mtime_ = fs::modification_time(*path_);
    update_disk_revision();
    connect_document();
}
Buffer::~Buffer() {
    cancel_disk_check();
}
void Buffer::cancel_disk_check() const {
    if (disk_check_) disk_check_->ticket->cancel();
    disk_check_.reset();
}
void Buffer::set_file_verifier(const std::shared_ptr<FileVerifier>& verifier) {
    cancel_disk_check();
    file_verifier_ = verifier;
}
std::shared_ptr<FileVerifier::Ticket> Buffer::disk_verification() const {
    return disk_check_ && !disk_check_->resolved ? disk_check_->ticket : nullptr;
}

Result<std::unique_ptr<Buffer>> Buffer::open(const std::filesystem::path& path,
                                             const std::function<bool()>& cancelled) {
    if (cancelled && cancelled()) return Error{ECANCELED, "Loading cancelled"};
    const auto before = fs::file_revision(path);
    if (!before) return before.error();
    if (!*before) {
        auto buffer = std::make_unique<Buffer>(std::make_shared<Document>(), path);
        if (buffer->disk_revision() != *before || buffer->changed_on_disk())
            return Error{0, std::format("{} appeared while opening", fs::to_utf8(path))};
        return buffer;  // создастся при сохранении
    }
    auto loaded = load_document(path, native_line_ending(), cancelled);
    if (!loaded) return Error{loaded.error()};
    auto buffer =
        std::make_unique<Buffer>(std::make_shared<Document>(std::move(loaded->document)), path);
    buffer->disk_digest_ = std::move(loaded->digest);
    if (loaded->revision != *before || buffer->disk_revision() != *before ||
        buffer->changed_on_disk())
        return Error{0, std::format("{} changed while loading", fs::to_utf8(path))};
    if (loaded->info.binary) {
        buffer->load_warning_ =
            std::format("{} looks like a binary file", fs::to_utf8(path.filename()));
    } else if (loaded->info.lossy) {
        buffer->load_warning_ =
            std::format("{}: some bytes could not be decoded", fs::to_utf8(path.filename()));
    }
    return buffer;
}

void Buffer::connect_document() {
    // Правки — для автосохранения (у безымянного его нет, пока не появится имя).
    doc_changed_ = doc_->on_change().connect([this](const DocumentChange&) {
        if (path_) auto_save_.on_edit(Clock::now());
    });
}

std::string Buffer::name() const {
    if (path_) return fs::to_utf8(path_->filename());
    if (!display_name_.empty()) return display_name_;
    return untitled_number_ <= 1 ? std::string("untitled")
                                 : std::format("untitled {}", untitled_number_);
}

bool Buffer::changed_on_disk() const {
    if (!path_) return false;
    const auto revision = fs::file_revision(*path_);
    if (disk_missing_ || !revision) {
        cancel_disk_check();
        return true;
    }
    if (*revision == disk_revision_) {
        cancel_disk_check();
        return false;
    }
    if (!*revision || !disk_digest_) {
        cancel_disk_check();
        return true;
    }
    const auto verifier = file_verifier_.lock();
    if (!verifier) {
        cancel_disk_check();
        return true;
    }
    if (disk_check_) {
        if (disk_check_->ticket->ready()) {
            const auto result = disk_check_->ticket->result();
            if (result && *result && *result == *revision) {
                disk_revision_ = *result;
                cancel_disk_check();
                return false;
            }
            disk_check_->resolved = true;
        }
        if (disk_check_->candidate == *revision) return true;
        cancel_disk_check();
    }
    if (auto ticket = verifier->submit(*path_, *disk_digest_))
        disk_check_ = DiskCheck{*revision, std::move(ticket), false};
    return true;
}

void Buffer::update_disk_revision() {
    cancel_disk_check();
    if (!path_) return;
    // Ошибку не принимаем за известное отсутствие файла; последующая проверка
    // либо снова сообщит конфликт, либо сравнит с последней известной версией.
    if (auto revision = fs::file_revision(*path_); revision) disk_revision_ = std::move(*revision);
}

Status Buffer::save() {
    if (!path_) return Error{0, std::format("{} has no file name", name())};
    const std::filesystem::path path = *path_;
    doc_->seal_undo_group();
    const auto snapshot = doc_->save_snapshot();
    const auto result = save_document_snapshot(snapshot, path);
    finish_save(snapshot, path, result, false);
    if (result.error) return *result.error;
    return {};
}

void Buffer::set_path(const std::filesystem::path& path) {
    path_ = absolute_path(path);
    disk_mtime_ = fs::modification_time(
        *path_);  // rename время изменения не меняет — для нас это тот же файл
    update_disk_revision();
}

Status Buffer::save_as(const std::filesystem::path& path) {
    doc_->seal_undo_group();
    const auto snapshot = doc_->save_snapshot();
    const auto result = save_document_snapshot(snapshot, path);
    finish_save(snapshot, path, result, true);
    if (result.error) return *result.error;
    return {};
}

void Buffer::finish_save(const DocumentSnapshot& snapshot, const std::filesystem::path& path,
                         const SavedDocument& result, bool save_as) {
    if (result.published) {
        if (save_as) {
            path_ = absolute_path(path);
            untitled_number_ = 0;
            display_name_.clear();
        }
        disk_mtime_ = result.mtime;
        disk_revision_ = result.revision;
        disk_digest_ = result.digest;
        disk_missing_ = !result.revision;
        cancel_disk_check();
    }
    if (result.error) {
        if (result.error->code == fs::kErrorWriteCancelled) {
            if (is_modified())
                auto_save_.on_edit(Clock::now());
            else
                auto_save_.on_saved();
            return;
        }
        if (result.error->code == fs::kErrorConflict) {
            auto_save_.on_disk_conflict();
        } else {
            auto_save_.on_save_failed();
            const auto current = doc_->save_snapshot();
            if (current.state != snapshot.state || current.encoding != snapshot.encoding ||
                current.bom != snapshot.bom || current.line_ending != snapshot.line_ending)
                auto_save_.on_edit(Clock::now());
        }
        return;
    }
    doc_->mark_saved(snapshot);
    auto_save_.on_saved(is_modified(), Clock::now());
    if (path_) saved_.emit(*path_);
}

bool Buffer::deleted_on_disk() const {
    if (!path_ || (!disk_mtime_ && !disk_missing_)) return false;
    std::error_code ec;
    const bool exists = std::filesystem::exists(*path_, ec);
    return !ec && !exists;
}

bool Buffer::check_disk_deletion() {
    if (!deleted_on_disk()) return false;
    cancel_disk_check();
    disk_missing_ = true;
    auto_save_.on_disk_conflict();
    return true;
}

Status Buffer::replace_text(std::string_view fresh) {
    const std::string current = doc_->text().text();
    // Общие начало и конец не трогаем: правка — только изменившаяся середина.
    std::size_t prefix = 0;
    const std::size_t limit = std::min(fresh.size(), current.size());
    while (prefix < limit && fresh[prefix] == current[prefix]) ++prefix;
    std::size_t suffix = 0;
    while (suffix < limit - prefix &&
           fresh[fresh.size() - 1 - suffix] == current[current.size() - 1 - suffix])
        ++suffix;
    // Не резать многобайтовый символ UTF-8 посередине: правка по границам кодовых точек.
    const auto continuation = [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
    };
    while (prefix > 0 && ((prefix < current.size() && continuation(current[prefix])) ||
                          (prefix < fresh.size() && continuation(fresh[prefix]))))
        --prefix;
    while (suffix > 0 && (continuation(current[current.size() - suffix]) ||
                          continuation(fresh[fresh.size() - suffix])))
        --suffix;
    if (prefix + suffix >= std::max(fresh.size(), current.size())) return {};
    return doc_->replace(prefix, current.size() - prefix - suffix,
                         fresh.substr(prefix, fresh.size() - prefix - suffix));
}

Status Buffer::reload() {
    if (!path_) return Error{0, std::format("{} has no file name", name())};
    const std::filesystem::path path = *path_;
    const auto before = fs::file_revision(path);
    if (!before) return before.error();
    auto loaded = load_document(path);
    if (!loaded) return Error{loaded.error()};
    const auto after = fs::file_revision(path);
    if (!after) return after.error();
    if (loaded->revision != *before || *before != *after)
        return Error{0, std::format("{} changed while loading", name())};
    if (auto st = replace_text(loaded->document.text().text()); !st) return st;
    doc_->set_line_ending(loaded->document.line_ending());
    doc_->set_encoding(loaded->document.encoding(), loaded->document.has_bom());
    doc_->mark_saved();
    disk_mtime_ = fs::modification_time(path);
    disk_revision_ = *after;
    disk_digest_ = std::move(loaded->digest);
    cancel_disk_check();
    disk_missing_ = false;
    auto_save_.on_saved();  // с диском совпадаем: конфликт и ожидание сняты
    return {};
}

Status Buffer::restore_unsaved(std::string_view text, LineEnding line_ending, Encoding encoding,
                               bool bom, bool disk_missing,
                               std::optional<std::string> disk_revision,
                               std::optional<std::string> disk_digest) {
    if (auto st = replace_text(text); !st) return st;
    doc_->seal_undo_group();  // следующий набор — отдельный шаг: Ctrl+Z сначала отменит его
    doc_->set_line_ending(line_ending);
    doc_->set_encoding(encoding, bom);
    // Сохраняем исходную версию, поверх которой пользователь правил текст. Иначе
    // второй перезапуск принял бы конфликтную версию диска за уже согласованную.
    if (disk_revision) {
        cancel_disk_check();
        disk_digest_ = std::move(disk_digest);
        if (disk_revision->empty())
            disk_revision_.reset();
        else
            disk_revision_ = std::move(*disk_revision);
    }
    if (disk_missing && path_) {
        cancel_disk_check();
        disk_missing_ = true;
        auto_save_.on_disk_conflict();
    }
    return {};
}

Buffer::AutoSaveOutcome Buffer::check_auto_save(Clock::time_point now, bool composing) {
    (void)check_disk_deletion();
    if (!is_modified()) {  // например, отменили правки до сохранённого текста
        auto_save_.on_saved();
        return {AutoSaveResult::kClean};
    }
    if (!path_) {
        auto_save_.on_save_failed();
        return {AutoSaveResult::kSkipped};
    }
    if (composing) {
        auto_save_.postpone(now);
        return {AutoSaveResult::kPostponed};
    }
    const std::filesystem::path path = *path_;
    if (changed_on_disk()) {
        if (disk_verification()) {
            auto_save_.wait_for_io();
            return {AutoSaveResult::kPostponed};
        }
        auto_save_.on_disk_conflict();
        return {
            AutoSaveResult::kConflict,
            std::format(
                "Auto Save paused: {} was changed on disk by another program. Ctrl+S overwrites it",
                fs::to_utf8(path.filename())),
        };
    }
    return {AutoSaveResult::kReady};
}

Buffer::AutoSaveOutcome Buffer::auto_save_now(Clock::time_point now, bool composing) {
    auto checked = check_auto_save(now, composing);
    if (checked.result != AutoSaveResult::kReady) return checked;
    if (!path_) return {AutoSaveResult::kSkipped};
    const auto path = *path_;
    doc_->seal_undo_group();
    const auto snapshot = doc_->save_snapshot();
    const auto result =
        save_document_snapshot(snapshot, path, SaveOptions(), {true, disk_revision_, disk_digest_});
    finish_save(snapshot, path, result, false);
    if (result.error)
        return {
            result.error->code == fs::kErrorConflict ? AutoSaveResult::kConflict
                                                     : AutoSaveResult::kFailed,
            "Auto Save failed: " + result.error->message,
        };
    return {AutoSaveResult::kSaved};
}

}  // namespace b3ed
