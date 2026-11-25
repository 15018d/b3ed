// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Регулярные выражения (PCRE2) поверх текста документа.
//
// Семантика (как в Sublime / VS Code):
//  * синтаксис Perl/PCRE2, UTF-8, Unicode-классы (\w, \d, \b понимают кириллицу и т. д.);
//  * ^ и $ — границы строк (MULTILINE); '.' не совпадает с '\n', если не dot_all;
//  * невалидные байты UTF-8 в тексте допустимы — они просто ни с чем не совпадают;
//  * поиск в диапазоне [start, end): совпадения начинаются не раньше start, но текст
//    левее start виден как контекст (\b, ^, lookbehind); end — граница «субъекта»
//    (как при поиске в выделении: $ и \z совпадают на конце диапазона).
//
// Реализация: текст piece tree не непрерывен, поэтому поиск идёт окнами (по умолчанию
// 1 МБ) с префиксом контекста для lookbehind / \b / ^. Окна сшиваются через
// PCRE2_PARTIAL_HARD: если совпадение может продолжиться за краем окна, окно
// расширяется и сопоставление повторяется — жадные a+, .* и $ на границе корректны.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "core/piece_tree.hpp"
#include "core/result.hpp"
#include "core/text_nav.hpp"

namespace b3ed {

class RegexMatch;

struct RegexOptions {
    bool case_sensitive = true;
    bool whole_word = false;  // совпадение не должно граничить с символами класса Word
    bool dot_all = false;     // '.' совпадает и с '\n'
    bool multiline = true;
    std::uint32_t match_limit = 0;  // 0 — предел PCRE2; интерактивные преобразования задают свой
    bool cancellable = false;       // автоматические callout для отмены внутри сопоставления
};

class Regex {
public:
    // Ошибка компиляции содержит текст PCRE2 и позицию в шаблоне.
    static Result<Regex> compile(std::string_view pattern, const RegexOptions& options = {});

    Regex(Regex&&) noexcept;
    Regex& operator=(Regex&&) noexcept;
    Regex(const Regex&) = delete;
    Regex& operator=(const Regex&) = delete;
    ~Regex();

    std::size_t capture_count() const noexcept;  // без группы 0
    // Есть ли совпадение где-нибудь в строке (короткие строки: имена, значения узлов
    // синтаксического дерева). Потокобезопасно: свои данные сопоставления на вызов.
    bool search(std::string_view subject) const;
    bool jit() const noexcept;                   // удалось ли JIT-скомпилировать
    const RegexOptions& options() const noexcept;

    struct Impl;  // детали PCRE2 — только в regex.cpp

private:
    explicit Regex(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;

    friend class RegexMatch;
    friend Status for_each_regex_match(const TextSnapshot& text, const Regex& regex,
                                       TextRange range,
                                       const std::function<bool(const RegexMatch&)>& fn,
                                       std::size_t window, const std::stop_token& stop, bool full_context);
};

// Совпадение. Действительно только внутри колбэка for_each_regex_match.
class RegexMatch {
public:
    TextRange range() const noexcept { return range_; }
    // Диапазон группы i (0 — всё совпадение); nullopt, если группа не участвовала.
    std::optional<TextRange> group(std::size_t i) const noexcept;
    std::string group_text(std::size_t i) const;

    // Подстановка шаблона замены: $1, ${1}, ${name}, $0 / $&, $$, а также \n, \t,
    // \u \l \U \L \E (смена регистра). Синтаксис — PCRE2_SUBSTITUTE_EXTENDED.
    Result<std::string> expand(
        std::string_view replacement,
        std::size_t max_bytes = std::numeric_limits<std::size_t>::max()) const;

private:
    friend Status for_each_regex_match(const TextSnapshot& text, const Regex& regex,
                                       TextRange range,
                                       const std::function<bool(const RegexMatch&)>& fn,
                                       std::size_t window, const std::stop_token& stop, bool full_context);
    RegexMatch() = default;

    const Regex* regex_ = nullptr;
    void* match_data_ = nullptr;     // pcre2_match_data*
    std::string_view buffer_;        // окно, в котором найдено совпадение
    std::size_t buffer_start_ = 0;   // абсолютная позиция buffer_[0]
    std::size_t start_offset_ = 0;   // смещение, с которого шло сопоставление
    TextRange range_;
};

// Перебрать совпадения в range по возрастанию; fn возвращает false, чтобы остановиться.
// Пустые совпадения (например, ^) тоже сообщаются; поиск после них сдвигается на символ.
// Ошибка — при исчерпании лимитов PCRE2 (катастрофический backtracking) и т. п.
// window — размер окна чтения (параметр настройки; в тестах — маленький).
// full_context сохраняет настоящий конец документа для $, lookahead и групп за range.
Status for_each_regex_match(const TextSnapshot& text, const Regex& regex, TextRange range,
                            const std::function<bool(const RegexMatch&)>& fn,
                            std::size_t window = std::size_t{1} << 20U,
                            const std::stop_token& stop = {}, bool full_context = false);

Result<std::optional<TextRange>> regex_find_next(const TextSnapshot& text, const Regex& regex,
                                                 std::size_t from);
// Последнее совпадение, начинающееся до before. Ищется от начала строки, отстоящей
// назад от before (окно растёт вдвое), — для шаблонов с перекрывающимися
// вариантами результат может отличаться от прямого перебора с начала документа.
Result<std::optional<TextRange>> regex_find_prev(const TextSnapshot& text, const Regex& regex,
                                                 std::size_t before);

}  // namespace b3ed
