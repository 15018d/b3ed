// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/regex.hpp"

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <algorithm>
#include <format>
#include <string>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed {
namespace {

std::string pcre2_message(int code) {
    PCRE2_UCHAR buf[256];
    const int n = pcre2_get_error_message(code, buf, sizeof(buf));
    if (n < 0) return std::format("PCRE2 error {}", code);
    return {reinterpret_cast<const char*>(buf), static_cast<std::size_t>(n)};
}

PCRE2_SPTR as_sptr(std::string_view s) noexcept { return reinterpret_cast<PCRE2_SPTR>(s.data()); }

struct MatchDataDeleter {
    void operator()(pcre2_match_data* md) const noexcept { pcre2_match_data_free(md); }
};
using MatchDataPtr = std::unique_ptr<pcre2_match_data, MatchDataDeleter>;
struct ContextDeleter {
    void operator()(pcre2_match_context* context) const noexcept { pcre2_match_context_free(context); }
};
using MatchContextPtr = std::unique_ptr<pcre2_match_context, ContextDeleter>;
MatchContextPtr match_context(const RegexOptions& options) {
    MatchContextPtr result;
    if (options.match_limit != 0) {
        result.reset(pcre2_match_context_create(nullptr));
        if (result) {
            pcre2_set_match_limit(result.get(), options.match_limit);
            pcre2_set_depth_limit(result.get(), 128);
        }
    }
    return result;
}

}  // namespace

// ------------------------------------------------------------------------ Regex

struct Regex::Impl {
    pcre2_code* code = nullptr;
    RegexOptions options;
    std::size_t capture_count = 0;
    std::size_t max_lookbehind = 0;  // в символах
    bool jit = false;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() { pcre2_code_free(code); }
};

Regex::Regex(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Regex::Regex(Regex&&) noexcept = default;
Regex& Regex::operator=(Regex&&) noexcept = default;
Regex::~Regex() = default;

std::size_t Regex::capture_count() const noexcept { return impl_->capture_count; }
bool Regex::jit() const noexcept { return impl_->jit; }

bool Regex::search(std::string_view subject) const {
    const MatchDataPtr md(pcre2_match_data_create_from_pattern(impl_->code, nullptr));
    if (!md) return false;
    const auto context = match_context(impl_->options);
    if (impl_->options.match_limit != 0 && !context) return false;
    const int rc = pcre2_match(impl_->code, as_sptr(subject), subject.size(), 0, 0, md.get(), context.get());
    return rc >= 0;
}
const RegexOptions& Regex::options() const noexcept { return impl_->options; }

Result<Regex> Regex::compile(std::string_view pattern, const RegexOptions& options) {
    uint32_t flags = PCRE2_UTF | PCRE2_UCP | PCRE2_MATCH_INVALID_UTF;
    if (options.multiline) flags |= PCRE2_MULTILINE;
    if (!options.case_sensitive) flags |= PCRE2_CASELESS;
    if (options.dot_all) flags |= PCRE2_DOTALL;
    if (options.cancellable) flags |= PCRE2_AUTO_CALLOUT;

    pcre2_compile_context* cctx = pcre2_compile_context_create(nullptr);
    if (!cctx) return Error{0, "out of memory"};
    pcre2_set_newline(cctx, PCRE2_NEWLINE_LF);  // текст документа всегда с '\n'

    int err = 0;
    PCRE2_SIZE err_offset = 0;
    pcre2_code* code = pcre2_compile(as_sptr(pattern), pattern.size(), flags, &err, &err_offset, cctx);
    pcre2_compile_context_free(cctx);
    if (!code)
        return Error{err, std::format("{} (at position {})", pcre2_message(err), err_offset)};

    auto impl = std::make_unique<Impl>();
    impl->code = code;
    impl->options = options;
    // JIT необязателен: если платформа не поддерживается, работает интерпретатор.
    impl->jit = pcre2_jit_compile(code, PCRE2_JIT_COMPLETE | PCRE2_JIT_PARTIAL_HARD) == 0;

    uint32_t captures = 0;
    uint32_t lookbehind = 0;
    pcre2_pattern_info(code, PCRE2_INFO_CAPTURECOUNT, &captures);
    pcre2_pattern_info(code, PCRE2_INFO_MAXLOOKBEHIND, &lookbehind);
    impl->capture_count = captures;
    impl->max_lookbehind = lookbehind;
    return Regex(std::move(impl));
}

// ------------------------------------------------------------------- RegexMatch

std::optional<TextRange> RegexMatch::group(std::size_t i) const noexcept {
    auto* md = static_cast<pcre2_match_data*>(match_data_);
    if (i >= pcre2_get_ovector_count(md)) return std::nullopt;
    const PCRE2_SIZE* ov = pcre2_get_ovector_pointer(md);
    if (ov[2 * i] == PCRE2_UNSET) return std::nullopt;
    return TextRange{buffer_start_ + ov[2 * i], buffer_start_ + ov[(2 * i) + 1]};
}

std::string RegexMatch::group_text(std::size_t i) const {
    const auto g = group(i);
    if (!g) return {};
    return std::string(buffer_.substr(g->start - buffer_start_, g->length()));
}

Result<std::string> RegexMatch::expand(std::string_view replacement, std::size_t max_bytes) const {
    auto* md = static_cast<pcre2_match_data*>(match_data_);
    constexpr uint32_t kFlags = PCRE2_SUBSTITUTE_MATCHED | PCRE2_SUBSTITUTE_REPLACEMENT_ONLY |
                                PCRE2_SUBSTITUTE_EXTENDED | PCRE2_SUBSTITUTE_UNSET_EMPTY |
                                PCRE2_SUBSTITUTE_OVERFLOW_LENGTH;
    const auto capacity =
        max_bytes == std::numeric_limits<std::size_t>::max() ? max_bytes : max_bytes + 1;
    std::string out(
        std::min(capacity,
                 std::max<std::size_t>(64, std::min<std::size_t>(replacement.size(), 4096) * 2)),
        '\0');
    for (int attempt = 0; attempt < 2; ++attempt) {
        PCRE2_SIZE out_len = out.size();
        const int rc = pcre2_substitute(regex_->impl_->code, as_sptr(buffer_), buffer_.size(),
                                        start_offset_, kFlags, md, nullptr, as_sptr(replacement),
                                        replacement.size(),
                                        reinterpret_cast<PCRE2_UCHAR*>(out.data()), &out_len);
        if (rc >= 0) {
            if (out_len > max_bytes) return Error{0, "Replacement text exceeds its size limit"};
            out.resize(out_len);
            return out;
        }
        if (rc != PCRE2_ERROR_NOMEMORY) return Error{rc, "invalid replacement: " + pcre2_message(rc)};
        if (out_len == 0 || out_len - 1 > max_bytes)
            return Error{0, "Replacement text exceeds its size limit"};
        out.resize(out_len);  // OVERFLOW_LENGTH сообщил нужный размер — повторяем один раз
    }
    return Error{PCRE2_ERROR_NOMEMORY, "replacement is too large"};
}

// ----------------------------------------------------------------------- поиск

Status for_each_regex_match(const TextSnapshot& text, const Regex& regex, TextRange range,
                            const std::function<bool(const RegexMatch&)>& fn, std::size_t window,
                            const std::stop_token& stop, bool full_context) {
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    range.end = std::min(range.end, text.size());
    if (range.start > range.end) return {};
    const auto subject_end = full_context ? text.size() : range.end;
    const Regex::Impl& re = *regex.impl_;

    const MatchDataPtr md(pcre2_match_data_create_from_pattern(re.code, nullptr));
    if (!md) return Error{0, "out of memory"};
    auto context_limit = match_context(re.options);
    if (re.options.match_limit != 0 && !context_limit) return Error{0, "out of memory"};
    struct Cancellation {
        const std::stop_token* token;
    } cancellation{&stop};
    if (stop.stop_possible()) {
        if (!context_limit) context_limit.reset(pcre2_match_context_create(nullptr));
        if (!context_limit) return Error{0, "out of memory"};
        pcre2_set_callout(
            context_limit.get(),
            [](pcre2_callout_block*, void* data) {
                return static_cast<const Cancellation*>(data)->token->stop_requested()
                           ? PCRE2_ERROR_CALLOUT
                           : 0;
            },
            &cancellation);
    }

    // Контекст перед окном: lookbehind (до 4 байт на символ) и предыдущий символ для \b и ^.
    const std::size_t context = (re.max_lookbehind + 1) * 4;
    const std::size_t base_window = std::max<std::size_t>(window, 64);

    std::string buf;
    std::size_t pos = range.start;  // откуда ищем (абсолютно)
    std::size_t win = base_window;
    std::optional<std::size_t> last_empty;  // пустое совпадение не сообщаем дважды на стыке окон

    for (;;) {
        if (stop.stop_requested()) return Error{0, "Search cancelled"};
        // Контекст берём и левее range.start: \b, ^ и lookbehind должны видеть реальный
        // текст перед позицией поиска (иначе \bfoo нашлось бы с середины "xfoo").
        const std::size_t ctx_start = pos - std::min(pos, context);
        std::size_t win_end = subject_end - pos > win ? pos + win : subject_end;
        // Граница окна — только на начале символа: обрезанный посреди UTF-8 хвост
        // PCRE2 (MATCH_INVALID_UTF) счёл бы невалидным и завершил бы на нём совпадение
        // (\w+ перед «Я»), не сообщив о частичном.
        for (int k = 0; k < 3 && win_end < subject_end && win_end > pos &&
                        utf8::is_continuation(static_cast<unsigned char>(text.at(win_end)));
             ++k)
            --win_end;
        const bool final = win_end == subject_end;
        buf = text.substr(ctx_start, win_end - ctx_start);
        const uint32_t opts = final ? 0 : PCRE2_PARTIAL_HARD;

        std::size_t off = pos - ctx_start;
        for (;;) {
            if (stop.stop_requested()) return Error{0, "Search cancelled"};
            const int rc = pcre2_match(re.code, as_sptr(buf), buf.size(), off, opts, md.get(), context_limit.get());
            if (rc == PCRE2_ERROR_NOMATCH) {
                if (final || win_end >= range.end) return {};
                pos = win_end;
                win = base_window;
                break;
            }
            const PCRE2_SIZE* ov = pcre2_get_ovector_pointer(md.get());
            if (rc == PCRE2_ERROR_PARTIAL) {
                // Совпадение может продолжиться за краем окна — расширяем окно и повторяем
                // с начала частичного совпадения. Окно конечно: дойдём до final.
                pos = ctx_start + ov[0];
                if (pos > range.end) return {};
                win *= 2;
                break;
            }
            if (rc < 0) return Error{rc, "regex matching failed: " + pcre2_message(rc)};

            const std::size_t s = ctx_start + std::min(ov[0], ov[1]);  // \K в lookahead: start > end
            const std::size_t e = ctx_start + ov[1];
            const TextRange m{s, e};
            if (s > range.end) return {};
            const bool duplicate_empty = s == e && last_empty == s;
            std::size_t next = 0;
            if (e <= range.end && !duplicate_empty &&
                (!re.options.whole_word || is_whole_word(text, m))) {
                RegexMatch match;
                match.regex_ = &regex;
                match.match_data_ = md.get();
                match.buffer_ = buf;
                match.buffer_start_ = ctx_start;
                match.start_offset_ = off;
                match.range_ = m;
                if (!fn(match)) return {};
                if (s == e) last_empty = s;
                next = e;
            } else {
                next = s;  // отвергнутое совпадение: следующую попытку начинаем с символа после s
            }
            if (next == s) {  // пустое или отвергнутое — сдвигаемся на один символ
                const std::size_t rel = next - ctx_start;
                next += rel < buf.size() ? std::max<std::size_t>(1, utf8::decode(buf, rel).len) : 1;
            }
            win = base_window;

            if (next > range.end) return {};
            if (!final && next >= win_end) {
                pos = next;
                break;
            }
            off = next - ctx_start;
            if (off > buf.size()) return {};
        }
    }
}

Result<std::optional<TextRange>> regex_find_next(const TextSnapshot& text, const Regex& regex,
                                                 std::size_t from) {
    std::optional<TextRange> found;
    const Status st = for_each_regex_match(text, regex, {std::min(from, text.size()), text.size()},
                                           [&](const RegexMatch& m) {
                                               found = m.range();
                                               return false;
                                           });
    if (!st) return st.error();
    return found;
}

Result<std::optional<TextRange>> regex_find_prev(const TextSnapshot& text, const Regex& regex,
                                                 std::size_t before) {
    before = std::min(before, text.size());
    std::size_t back = std::size_t{64} * 1024;
    for (;;) {
        const std::size_t lo = line_start_at(text, before > back ? before - back : 0);
        std::optional<TextRange> last;
        const Status st = for_each_regex_match(text, regex, {lo, text.size()}, [&](const RegexMatch& m) {
            if (m.range().start >= before) return false;
            last = m.range();
            return true;
        });
        if (!st) return st.error();
        if (last || lo == 0) return last;
        back *= 2;
    }
}

}  // namespace b3ed
