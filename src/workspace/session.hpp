// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Сессия окна: что было открыто и где (папка, буферы, сплиты, вкладки, курсоры, прокрутка)
// и несохранённые правки (hot exit, как в Sublime Text): после перезапуска всё на месте,
// выход не спрашивает о несохранённом — оно не теряется.
//
// Сессия — у каждой папки своя (и одна — для окна без папки). Каталог состояния
// (fs::state_dir()):
//   last.json                     — какая сессия была последней (запуск без аргументов);
//   sessions/<ключ>/              — сессия папки (ключ — хеш пути + имя папки):
//     session.json                — описание сессии (небольшой JSON, атомарная запись);
//     buffers/<key>.txt           — текст несохранённого буфера байтами как есть (внутреннее
//                                   представление, переводы строк — '\n'; формат — в JSON);
//     session.lock                — сессию ведёт одно окно (fs::FileLock).
// Тексты отдельно от JSON: большой буфер не экранируется и не переписывается, пока не
// изменился (ключ меняется вместе с содержимым), невалидный UTF-8 сохраняется как есть.
//
// Порядок записи: новые тексты → session.json → удаление текстов, на которые он больше
// не ссылается. При сбое на любом шаге на диске согласованная старая или новая сессия.
//
// Модель — простые структуры без UI; приложение заполняет их из окна и обратно.
// SessionWriter пишет в фоновом потоке (снапшоты текстов неизменяемы, копия — O(1)).

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/encoding.hpp"
#include "core/json.hpp"
#include "core/line_endings.hpp"
#include "core/piece_tree.hpp"
#include "core/result.hpp"
#include "core/selection.hpp"
#include "core/search_history.hpp"

namespace b3ed {

// Явные «= {}» — для GCC (-Wmissing-field-initializers при designated init).
// NOLINTBEGIN(readability-redundant-member-init)

// Вид (вкладка) в группе.
struct SessionView {
    std::size_t buffer = 0;                  // индекс в Session::buffers
    std::vector<Selection> selections = {};  // anchor/head (goal не хранится)
    std::size_t primary = 0;
    // Прокрутка — в визуальных рядах и ячейках, а не в пикселях: шрифт мог смениться.
    double scroll_row = 0;
    double scroll_column = 0;
};

struct SessionGroup {
    std::vector<SessionView> views = {};  // в порядке вкладок
    std::size_t active = 0;
};

// Раскладка сплитов: дерево, листья — группы в порядке обхода (слева направо, сверху вниз).
struct SessionLayout {
    bool row = true;              // дети слева направо (иначе — сверху вниз)
    std::vector<double> weights = {};           // доли детей
    std::vector<SessionLayout> children = {};  // пусто — лист

    bool leaf() const noexcept { return children.empty(); }
    std::size_t leaf_count() const noexcept;
    friend bool operator==(const SessionLayout&, const SessionLayout&) = default;
};

// Несохранённый текст буфера.
struct SessionText {
    std::string key;  // имя файла в buffers/: меняется вместе с содержимым ([A-Za-z0-9_-])
    TextSnapshot text;
    LineEnding line_ending = LineEnding::LF;
    Encoding encoding = Encoding::Utf8;
    bool bom = false;
    // Время изменения файла, поверх которого сделаны правки (file_time_type, отсчёты): при
    // восстановлении другое время — файл изменили, пока редактор был закрыт.
    std::optional<std::int64_t> disk_mtime = std::nullopt;
    // Удалённый файл тоже требует сохранения, включая пустой текст без изменений.
    bool disk_missing = false;
    // nullopt — старая сессия (только mtime), пустая строка — файла изначально не было.
    std::optional<std::string> disk_revision = std::nullopt;
    std::optional<std::string> disk_digest = std::nullopt;
};

struct SessionBuffer {
    std::optional<std::filesystem::path> path;  // nullopt — безымянный
    std::string syntax = {};                     // Set Syntax; пусто — автоматически
    std::optional<SessionText> unsaved = std::nullopt;
};

// NOLINTEND(readability-redundant-member-init)

struct Session {
    std::optional<std::filesystem::path> folder;
    bool sidebar_visible = false;
    double sidebar_width = 0;  // логические пиксели; 0 — по настройке
    std::vector<SessionBuffer> buffers;
    SessionLayout layout;              // листьев — столько же, сколько групп
    std::vector<SessionGroup> groups;  // всегда хотя бы одна
    std::size_t active_group = 0;
    std::vector<std::filesystem::path> recently_closed;  // последний — в конце
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    SearchHistory search_history = {};
};

// Убрать пустые группы (раскладка схлопывается, как при закрытии сплита) и буферы без
// видов (индексы видов пересчитываются). Остаётся хотя бы одна группа.
void prune_session(Session& s);

// JSON без текстов (они — в buffers/<key>.txt).
json::Value session_to_json(const Session& s);
// Разбор с проверкой: битые ссылки и индексы отбрасываются с предупреждением, раскладка,
// не совпадающая с числом групп, заменяется рядом. Тексты не загружены (text пустой).
Result<Session> session_from_json(const json::Value& v, std::vector<std::string>& warnings);

// Время изменения файла — числом для session.json (сравнивается только с самим собой).
inline std::optional<std::int64_t> mtime_ticks(
    const std::optional<std::filesystem::file_time_type>& t) {
    if (!t) return std::nullopt;
    return static_cast<std::int64_t>(t->time_since_epoch().count());
}

// ---- сессии папок в каталоге состояния
// Каталог сессии папки (nullopt — окно без папки).
std::filesystem::path session_dir(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder);
// Папка последней сессии: nullopt — сведений нет; внутри nullopt — это была сессия без папки.
std::optional<std::optional<std::filesystem::path>> read_last_session(const std::filesystem::path& state);
Status write_last_session(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder);
// Сессия прежнего формата (одна на всё: <state>/session.json и buffers/) переносится в
// каталог своей папки — несохранённые правки не теряются при обновлении b3ed.
void migrate_legacy_session(const std::filesystem::path& state);

// Чтение и запись сессии в каталоге. Не потокобезопасен: писатель один (SessionWriter).
class SessionStore {
public:
    static constexpr int kFormatVersion = 1;

    explicit SessionStore(std::filesystem::path dir) : dir_(std::move(dir)) {}

    const std::filesystem::path& dir() const noexcept { return dir_; }
    std::filesystem::path session_file() const { return dir_ / "session.json"; }

    // nullopt — сессии нет. Отсутствующий текст — буфер без несохранённых правок и
    // предупреждение. Успешная загрузка удаляет тексты, на которые сессия не ссылается
    // (остатки сбоя); при ошибке разбора ничего не удаляется — данные можно спасти вручную.
    // require_backups: ошибка чтения резервного текста останавливает восстановление.
    Result<std::optional<Session>> load(std::vector<std::string>& warnings,
                                        const std::function<bool()>& cancelled = {},
                                        bool require_backups = false);
    // Записать сессию (то, что не изменилось с прошлой записи, не переписывается).
    Status save(const Session& s);

private:
    std::filesystem::path text_file(const std::string& key) const;

    std::filesystem::path dir_;
    std::set<std::string> texts_;  // ключи текстов, которые сейчас лежат в buffers/
    std::string last_json_;        // последний записанный session.json
};

// Фоновая запись сессии: submit() не ждёт диска (новая сессия заменяет ещё не записанную),
// save_now() — синхронно (выход). Ошибки фоновой записи — через take_error().
class SessionWriter {
public:
    // wake — с фонового потока после ошибки (разбудить цикл событий).
    SessionWriter(std::filesystem::path dir, std::function<void()> wake);
    SessionWriter(const SessionWriter&) = delete;
    SessionWriter& operator=(const SessionWriter&) = delete;
    SessionWriter(SessionWriter&&) = delete;
    SessionWriter& operator=(SessionWriter&&) = delete;
    ~SessionWriter();  // незаписанная сессия дописывается

    // Загрузить сохранённую сессию (до первой записи).
    Result<std::optional<Session>> load(std::vector<std::string>& warnings);
    void submit(Session s);
    Status save_now(const Session& s);
    std::optional<std::string> take_error();

private:
    void run(const std::stop_token& stop);
    Status write(const Session& s, std::uint64_t seq);

    std::function<void()> wake_;
    std::mutex mutex_;  // pending_, seq_, error_
    std::condition_variable_any cv_;
    std::optional<Session> pending_;
    std::uint64_t seq_ = 0;
    std::optional<std::string> error_;
    std::mutex io_mutex_;  // store_, written_seq_: запись — по одной
    SessionStore store_;
    std::uint64_t written_seq_ = 0;  // более старая сессия не перезаписывает новую
    std::jthread thread_;  // последним: поток видит готовые поля
};

}  // namespace b3ed
