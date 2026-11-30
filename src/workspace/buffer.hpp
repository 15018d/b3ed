// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Буфер — открытый документ вместе со всем, что связывает его с диском: путь, время
// изменения файла при последней загрузке/сохранении, автосохранение. Видов (вкладок,
// сплитов) у буфера может быть несколько — они держат тот же Document.
//
// Без UI: сохранение и решения автосохранения тестируются на временных файлах.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "core/document.hpp"
#include "core/result.hpp"
#include "core/signal.hpp"
#include "workspace/auto_save.hpp"
#include "workspace/document_file.hpp"
#include "workspace/file_verifier.hpp"

namespace b3ed {

class Buffer {
public:
    struct ReloadSource {
        DocumentSnapshot snapshot;
        std::uint64_t version;
    };
    struct ReloadChange {
        ReloadSource source;
        std::size_t offset;
        std::size_t removed;
        std::string inserted;
    };
    ReloadSource reload_source() const { return {doc_->save_snapshot(), doc_->version()}; }
    static Result<ReloadChange> prepare_reload(ReloadSource source, const Buffer& fresh,
                                               const std::function<bool()>& cancelled = {});
    Status finish_reload(const ReloadChange& change, const Buffer& fresh);
    using Clock = AutoSave::Clock;

    // Безымянный (number — «untitled N», 1 — просто «untitled»).
    Buffer(std::shared_ptr<Document> doc, int untitled_number);
    // Файл: doc — загруженное содержимое (пустой документ для ещё не существующего файла).
    Buffer(std::shared_ptr<Document> doc, const std::filesystem::path& path);
    // Открыть файл с диска; несуществующий — пустой буфер, файл создастся при сохранении.
    static Result<std::unique_ptr<Buffer>> open(const std::filesystem::path& path,
                                                const std::function<bool()>& cancelled = {});

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&&) = delete;
    Buffer& operator=(Buffer&&) = delete;
    ~Buffer();

    std::uint64_t id() const noexcept { return id_; }
    Document& document() noexcept { return *doc_; }
    const Document& document() const noexcept { return *doc_; }
    const std::shared_ptr<Document>& document_ptr() const noexcept { return doc_; }
    const std::optional<std::filesystem::path>& path() const noexcept { return path_; }
    int untitled_number() const noexcept { return untitled_number_; }
    // Имя для вкладки и заголовка: имя файла, заданное имя безымянного («Default Settings»)
    // или «untitled N».
    std::string name() const;
    void recover_as_untitled(int number, std::string name);
    void set_display_name(std::string name) { display_name_ = std::move(name); }
    // Служебный буфер (Find Results, справочные вкладки): никогда не «изменён» — без ● и без
    // вопросов при закрытии/выходе; автосохранению не подлежит.
    bool is_modified() const noexcept {
        return !scratch_ && (doc_->is_modified() || disk_missing_ || unsaved_copy_);
    }
    bool scratch() const noexcept { return scratch_; }
    void set_scratch(bool scratch) noexcept { scratch_ = scratch; }
    // Предупреждения загрузки ("looks like a binary file") — показать пользователю.
    const std::string& load_warning() const noexcept { return load_warning_; }

    // Время изменения файла при последней загрузке/сохранении (nullopt — файла не было).
    const std::optional<std::filesystem::file_time_type>& disk_mtime() const noexcept { return disk_mtime_; }
    // Файл на диске изменён (или удалён/создан) не нами после загрузки/сохранения.
    bool changed_on_disk() const;
    // Исходная версия диска, включая восстановленную из сессии до разрешения конфликта.
    const std::optional<std::string>& disk_revision() const noexcept { return disk_revision_; }
    const std::optional<std::string>& disk_digest() const noexcept { return disk_digest_; }
    void set_file_verifier(const std::shared_ptr<FileVerifier>& verifier);
    std::shared_ptr<FileVerifier::Ticket> disk_verification() const;

    // Явное сохранение (решение пользователя: перезаписывает и изменённый на диске файл).
    Status save();
    // Сохранить под новым именем: буфер становится этим файлом.
    Status save_as(const std::filesystem::path& path);
    // Применяется только в UI после фоновой записи. Более новые правки остаются
    // изменёнными; путь Save As меняется лишь после публикации файла.
    void finish_save(const DocumentSnapshot& snapshot, const std::filesystem::path& path,
                     const SavedDocument& result, bool save_as);
    // Перечитать файл с диска (внешнее изменение или «Revert File»). Это одна правка в
    // истории: Ctrl+Z вернёт прежний текст. Заменяется только изменившаяся середина —
    // курсоры во всех видах остаются на месте. Файла нет — ошибка, буфер не меняется.
    Status reload();
    // Файл переименовали или переместили (дерево проекта): буфер теперь — этот файл.
    void set_path(const std::filesystem::path& path);
    // Восстановить несохранённые правки (hot exit): текст становится одной правкой поверх
    // загруженного (Ctrl+Z вернёт версию с диска), формат — как был при выходе. Буфер —
    // «изменён» при отличиях текста/формата или подтверждённом удалении (disk_missing).
    // disk_revision: nullopt — без смены исходной версии, пустая строка — файла не было.
    Status restore_unsaved(std::string_view text, LineEnding line_ending, Encoding encoding,
                           bool bom, bool disk_missing = false,
                           std::optional<std::string> disk_revision = std::nullopt,
                           std::optional<std::string> disk_digest = std::nullopt);
    // Файл удалён с диска (после загрузки/сохранения он был).
    bool deleted_on_disk() const;
    // Подтверждённое удаление делает буфер несохранённым, даже если текст не менялся.
    // Проверяется при файловом событии и перед закрытием; отрисовка не делает I/O.
    // true — файла сейчас нет. Ошибка доступа не считается удалением.
    bool check_disk_deletion();
    // Удаление уже замечено; хранится до успешного сохранения/перечитывания.
    bool disk_missing() const noexcept { return disk_missing_; }

    // ---- автосохранение
    AutoSave& auto_save() noexcept { return auto_save_; }
    const AutoSave& auto_save() const noexcept { return auto_save_; }

    enum class AutoSaveResult : std::uint8_t {
        kClean,  // сохранять нечего (в т. ч. правки отменены до сохранённого текста)
        kSaved,
        kReady,      // проверки пройдены, можно передать снимок работнику
        kPostponed,  // идёт композиция IME — позже
        kSkipped,    // безымянный: автосохранение не спрашивает имя файла
        kConflict,   // файл изменён другой программой — не перезаписываем
        kFailed,     // ошибка записи — пауза до следующей правки
    };
    struct AutoSaveOutcome {
        AutoSaveResult result = AutoSaveResult::kClean;
        std::string message = {};  // NOLINT(readability-redundant-member-init): для kConflict и kFailed
    };
    // Попытаться сохранить сейчас (по сроку автосохранения или при закрытии/выходе).
    // composing — в одном из видов буфера идёт набор IME.
    AutoSaveOutcome auto_save_now(Clock::time_point now, bool composing);
    AutoSaveOutcome check_auto_save(Clock::time_point now, bool composing);

    // Успешное сохранение (ручное или авто): путь — для перечитывания settings.json и т. п.
    Signal<const std::filesystem::path&>& on_saved() noexcept { return saved_; }

private:
    void connect_document();
    // Заменить текст документа на fresh одной правкой — только изменившуюся середину
    // (курсоры видов остаются на месте).
    Status replace_text(std::string_view fresh);
    void update_disk_revision();
    void cancel_disk_check() const;

    std::uint64_t id_;
    std::shared_ptr<Document> doc_;
    std::optional<std::filesystem::path> path_;
    int untitled_number_ = 0;
    std::string display_name_;  // для безымянных: «Default Settings» и т. п.
    bool scratch_ = false;
    bool disk_missing_ = false;
    bool unsaved_copy_ = false;  // отдельная копия требует собственного успешного сохранения
    std::optional<std::filesystem::file_time_type> disk_mtime_;  // при последней загрузке/сохранении
    mutable std::optional<std::string> disk_revision_;
    std::optional<std::string> disk_digest_;
    std::weak_ptr<FileVerifier> file_verifier_;
    struct DiskCheck {
        std::optional<std::string> candidate;
        std::shared_ptr<FileVerifier::Ticket> ticket;
        bool resolved = false;
    };
    mutable std::optional<DiskCheck> disk_check_;
    std::string load_warning_;
    AutoSave auto_save_;
    Connection doc_changed_;
    Signal<const std::filesystem::path&> saved_;
};

}  // namespace b3ed
