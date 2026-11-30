// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Настройки: схема + слои + проверка + уведомления.
//
// Каждая настройка ЗАРЕГИСТРИРОВАНА (SettingsSchema): ключ, тип, значение по умолчанию,
// ограничения, описание. Схема — единый источник правды: по ней проверяется
// пользовательский файл (опечатки в ключах, неверные типы и диапазоны) и генерируется
// документированный файл настроек по умолчанию.
//
// Слои (поздний перекрывает ранний): встроенные значения → пользовательский
// settings.json → проектный <папка>/.b3ed/settings.json → командная строка.
//
// Языковые настройки (как в VS Code): в слое — секции "[cpp]": { "tab_size": 2 } или
// "[c][cpp]": {...} для нескольких языков. Только для настроек, помеченных per_language
// (отступы, перенос — то, что относится к виду файла). Значение для языка: секция языка
// в любом слое (поздний слой главнее) важнее общих значений любого слоя.
//
// Ошибка в файле не сбрасывает настройки: синтаксическая ошибка оставляет предыдущие
// значения слоя, ошибочный ключ пропускается, остальные применяются. Все проблемы
// собираются в diagnostics() — для статус-бара и лога.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.hpp"
#include "core/result.hpp"
#include "core/signal.hpp"

namespace b3ed::config {

// Все поля с явными инициализаторами: схема заполняется designated-инициализаторами
// с пропуском необязательных полей (GCC иначе предупреждает -Wmissing-field-initializers).
// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC (см. выше)
struct SettingSpec {
    std::string key = {};
    std::string title = {};     // подпись в окне настроек; пусто — только конфигурационный файл
    std::string category = {};  // id раздела окна настроек
    json::Value default_value = {};  // его тип — тип настройки (integer принимает и 4.0)
    std::string description = {};    // одна-две строки: попадут комментарием в файл по умолчанию
    std::optional<double> min = std::nullopt;  // для чисел
    std::optional<double> max = std::nullopt;
    std::vector<std::string> choices = {};  // для строк-перечислений (пусто — любая строка)
    bool per_language = false;  // можно задать для языка: "[python]": { ... }
    // Только в пользовательском файле (не в проекте): то, что запускает программы, —
    // чужая папка не должна этого решать.
    bool user_only = false;
    // Внешний потребитель сливает слои сам: уведомлять и об изменениях перекрытых слоёв.
    bool notify_layers = false;
};
// NOLINTEND(readability-redundant-member-init)

class SettingsSchema {
public:
    void add(SettingSpec spec);
    const SettingSpec* find(std::string_view key) const noexcept;
    const std::vector<SettingSpec>& all() const noexcept { return specs_; }

    // Проверить значение по спецификации. Пустая строка — ок, иначе — описание проблемы.
    static std::string validate(const SettingSpec& spec, const json::Value& value);
    // Ближайший известный ключ (для подсказки при опечатке) или пусто.
    std::string suggest(std::string_view unknown) const;

    // Документированный файл настроек: JSONC, комментарий над каждой настройкой.
    std::string default_settings_text() const;

private:
    std::vector<SettingSpec> specs_;
};

// Встроенная схема настроек b3ed.
const SettingsSchema& builtin_schema();

// Слои поверх значений по умолчанию (из схемы). Поздний перекрывает ранний.
enum class Layer : std::uint8_t { kUser, kProject, kCommandLine };
inline constexpr std::size_t kLayerCount = 3;

struct SettingOrigin {
    std::optional<Layer> layer;  // nullopt — встроенное значение
    bool language = false;
};

// Снимок слоёв: сначала общие, затем языковые; значения разделяются через COW.
using SettingLayers = std::array<json::Value, kLayerCount * 2>;

class Settings {
public:
    explicit Settings(const SettingsSchema& schema);

    // Задать слой из JSON-текста (source — имя для сообщений, например путь к файлу).
    // Синтаксическая ошибка: слой не меняется, возвращается ошибка. Иначе применяются
    // все корректные ключи; проблемы с отдельными ключами — в diagnostics().
    Status set_layer_text(Layer layer, std::string_view text, std::string_view source);
    void set_layer(Layer layer, const json::Object& values, std::string_view source);
    // Одно значение в слое (командная строка: --font-size и т. п.).
    Status set(Layer layer, std::string_view key, json::Value value);
    void clear_layer(Layer layer);

    // Известные языки (id): секция "[id]" с другим id — ошибка с подсказкой. Пусто — любые.
    void set_known_languages(std::vector<std::string> ids);

    // Загрузить слой из файла; отсутствие файла — не ошибка (пустой слой).
    Status load_file(Layer layer, const std::filesystem::path& path);
    Status load_user_file(const std::filesystem::path& path) { return load_file(Layer::kUser, path); }

    // Итоговое значение: самый поздний слой, где ключ задан, иначе значение по умолчанию.
    // language (id) — с учётом секций "[language]" (для настроек per_language).
    // Незарегистрированный ключ — ошибка программиста (assert), возвращается null.
    const json::Value& get(std::string_view key, std::string_view language = {}) const;
    // Источник того же разрешённого значения; языковые секции важнее общих слоёв.
    SettingOrigin origin(std::string_view key, std::string_view language = {}) const;
    // Значение пользовательских предпочтений без проектных и языковых переопределений.
    const json::Value& user_value(std::string_view key) const;
    SettingLayers layer_values(std::string_view key, std::string_view language = {}) const;
    bool get_bool(std::string_view key, std::string_view language = {}) const;
    std::int64_t get_int(std::string_view key, std::string_view language = {}) const;
    double get_number(std::string_view key, std::string_view language = {}) const;
    std::string get_string(std::string_view key, std::string_view language = {}) const;
    std::vector<std::string> get_strings(std::string_view key, std::string_view language = {}) const;  // массив строк

    // Проблемы последней загрузки слоёв ("settings.json: "tab_size": expected integer, got string").
    std::vector<std::string> diagnostics() const;

    // Изменившиеся итоговые значения (ключи) после set_layer*/set/clear_layer — в том числе
    // значения для какого-нибудь языка.
    Signal<const std::vector<std::string>&>& on_change() noexcept { return changed_; }

    const SettingsSchema& schema() const noexcept { return *schema_; }

private:
    struct ResolvedValue {
        const json::Value* value = nullptr;
        SettingOrigin origin;
    };
    ResolvedValue resolve(std::string_view key, std::string_view language) const;
    struct LayerValues {
        json::Object values;
        std::vector<std::pair<std::string, json::Object>> languages;  // id языка → его секция
    };
    // Итоговые значения до и после изменения (для уведомлений): общие — по ключам схемы,
    // языковые — для каждой пары (язык, ключ), заданной в каком-нибудь слое.
    struct Snapshot {
        std::vector<json::Value> values;
        std::vector<std::pair<std::pair<std::string, std::string>, json::Value>> languages;
    };
    Snapshot effective_snapshot() const;
    void notify_changes(const Snapshot& before);
    void parse_language_section(std::string_view header, const json::Value& value, std::string_view source,
                                LayerValues& out, std::vector<std::string>& diags) const;
    LayerValues parse_layer(Layer layer, const json::Object& values, std::string_view source,
                             std::vector<std::string>& diagnostics) const;

    const SettingsSchema* schema_;
    std::vector<std::string> known_languages_;
    std::array<LayerValues, kLayerCount> layers_;
    std::array<json::Object, kLayerCount> raw_layers_;
    std::array<std::string, kLayerCount> sources_;
    std::array<std::vector<std::string>, kLayerCount> diagnostics_;
    Signal<const std::vector<std::string>&> changed_;
};

}  // namespace b3ed::config
