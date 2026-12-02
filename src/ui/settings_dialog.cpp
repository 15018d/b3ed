// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/settings_dialog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "core/case_fold.hpp"
#include "ui/status_bar.hpp"
#include "ui/wrap_map.hpp"

namespace b3ed::ui {
namespace {
constexpr auto kCategories = std::to_array<SettingsCategory>({
    {"all", "All settings", "Browse all user preferences."},
    {"appearance", "Appearance", "Fonts, colors and file icons."},
    {"editing", "Editor", "Text display, scrolling and indentation."},
    {"files", "Files", "Saving files and restoring your workspace."},
    {"menu", "Interface", "Side bar and visible menu sections."},
    {"tools", "Languages", "Syntax highlighting and language server assistance."},
    {"git", "Git", "Change tracking with the installed Git."},
    {"terminal", "Terminal", "Embedded terminal preferences."},
    {"extensions", "Extensions", "Optional tools powered by Lua extensions."},
});

std::string input_text(const json::Value& value) {
    return value.as_string() ? *value.as_string() : json::write(value, {.indent = 0});
}

std::string display_value(const json::Value& value) {
    if (const auto boolean = value.as_bool()) return *boolean ? "On" : "Off";
    return input_text(value);
}

std::size_t adjacent(std::size_t index, std::size_t count, int direction) {
    if (direction < 0) return index == 0 ? count - 1 : index - 1;
    return (index + 1) % count;
}

bool custom_choice(const config::SettingSpec& spec) {
    return spec.key == "font_face" || spec.key == "ui_font_face" || spec.key == "color_theme" ||
           spec.key == "icon_theme";
}

bool modified_setting(const config::Settings& settings, const config::SettingSpec& spec) {
    const auto& value = settings.user_value(spec.key);
    // JSON различает 15 и 15.0, но для числовой настройки это одно значение.
    if (value.is_number() && spec.default_value.is_number())
        return value.as_number() != spec.default_value.as_number();
    return value != spec.default_value;
}

std::string search_text(std::string text) {
    std::ranges::replace(text, '\n', ' ');
    std::ranges::replace(text, '\r', ' ');
    return text;
}

bool search_separator(char c) {
    return c == '_' || c == '-' || c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

std::string search_words(std::string_view text) {
    std::string result = folded(text);
    std::ranges::replace_if(result, search_separator, ' ');
    return result;
}

std::string search_joined(std::string text) {
    std::erase(text, ' ');
    return text;
}

bool matches_setting_words(std::string_view words, std::string_view text, std::string_view joined) {
    for (auto begin = words.find_first_not_of(' '); begin != std::string_view::npos;
         begin = words.find_first_not_of(' ')) {
        const auto end = words.find(' ', begin);
        const auto term = words.substr(begin, end - begin);
        if (text.find(term) == std::string_view::npos && joined.find(term) == std::string_view::npos) return false;
        if (end == std::string_view::npos) break;
        words.remove_prefix(end);
    }
    return true;
}

std::optional<int> setting_match_rank(const config::SettingSpec& spec, std::string_view words,
                                      std::string_view joined) {
    if (joined.empty()) return 0;
    const auto title = search_joined(search_words(spec.title));
    const auto key = search_joined(search_words(spec.key));
    if (title == joined || key == joined) return 0;
    if (title.starts_with(joined) || key.starts_with(joined)) return 1;

    const auto names = search_words(spec.title + " " + spec.key);
    if (matches_setting_words(words, names, search_joined(names))) return 2;

    const auto text = names + " " + search_words(spec.description + " " + spec.category);
    if (matches_setting_words(words, text, search_joined(text))) return 3;
    return std::nullopt;
}

bool uses_override(const config::SettingOrigin& origin) {
    return origin.language || (origin.layer && *origin.layer != config::Layer::kUser);
}

std::string origin_label(const config::SettingOrigin& origin, std::string_view language) {
    std::string label = "Built-in default";
    if (origin.layer) {
        switch (*origin.layer) {
            case config::Layer::kUser:
                label = "User";
                break;
            case config::Layer::kProject:
                label = "Project";
                break;
            case config::Layer::kCommandLine:
                label = "Command line";
                break;
        }
    }
    if (origin.language) label += " [" + std::string(language) + "]";
    return label;
}
}  // namespace

std::span<const SettingsCategory> settings_categories() noexcept {
    return kCategories;
}

std::vector<const config::SettingSpec*> filter_settings(const config::Settings& settings,
                                                        std::string_view category,
                                                        std::string_view query,
                                                        bool modified_only) {
    if (query.size() > 512) return {};
    const auto words = search_words(query);
    const auto joined = search_joined(words);
    std::vector<std::pair<int, const config::SettingSpec*>> matches;
    for (const auto& group : kCategories) {
        if (group.id == "all" || (!category.empty() && category != "all" && group.id != category))
            continue;
        for (const auto& spec : settings.schema().all()) {
            if (spec.title.empty() || spec.category != group.id) continue;
            if (modified_only && !modified_setting(settings, spec)) continue;
            if (const auto rank = setting_match_rank(spec, words, joined))
                matches.emplace_back(*rank, &spec);
        }
    }
    std::ranges::stable_sort(matches, {}, [](const auto& match) { return match.first; });
    std::vector<const config::SettingSpec*> result;
    result.reserve(matches.size());
    for (const auto& match : matches) result.push_back(match.second);
    return result;
}

SettingsDialogLayout settings_dialog_layout(const render::Rect& bounds, float cell, float line) {
    const float pad = std::min(cell * 2, bounds.w * 0.04F);
    const float side = std::min(cell * 23, bounds.w * 0.26F);
    const bool compact = bounds.h < line * 24;
    const float header = std::min(line * (compact ? 2.8F : 3.4F), bounds.h * 0.25F);
    const float footer = std::min(line * 2.6F, bounds.h * 0.18F);
    const float heading = std::min(line * (compact ? 1.5F : 2.5F), bounds.h * 0.15F);
    const float details = std::min(bounds.h * 0.25F, line * (compact ? 0.0F : 7.2F));
    const float main_x = bounds.x + side + pad;
    const float width = std::max(0.0F, bounds.right() - pad - main_x);
    const float filter = std::min(cell * 16, width * 0.36F);
    const float input_height = std::min(line * 1.7F, header * 0.6F);
    const float input_y = bounds.y + ((header - input_height) / 2);
    const float content_y = bounds.y + header + heading;
    const float detail_y = std::max(content_y, bounds.bottom() - footer - details);
    return {
        .sidebar =
            {
                bounds.x + (pad * 0.5F),
                bounds.y + header,
                std::max(0.0F, side - pad),
                std::max(0.0F, bounds.h - header - footer),
            },
        .search = {main_x, input_y, std::max(0.0F, width - filter - pad * 0.5F), input_height},
        .modified = {main_x + width - filter, input_y, filter, input_height},
        .heading = {main_x, bounds.y + header, width, heading},
        .list = {main_x, content_y, width, std::max(0.0F, detail_y - content_y)},
        .details = {main_x, detail_y, width, std::max(0.0F, bounds.bottom() - footer - detail_y)},
        .footer = {bounds.x, bounds.bottom() - footer, bounds.w, footer},
        .stacked = width < cell * 58,
        .compact = compact,
    };
}

Result<json::Value> parse_setting_input(const config::SettingSpec& spec, std::string_view text) {
    json::Value value;
    if (spec.default_value.as_string()) {
        if (text.find_first_of("\r\n") != std::string_view::npos)
            return Error{0, "Enter a single-line value"};
        value = std::string(text);
    } else {
        const auto parsed = json::parse(text);
        if (!parsed) return Error{0, "Enter a valid number or value"};
        value = *parsed;
    }
    if (const auto error = config::SettingsSchema::validate(spec, value); !error.empty())
        return Error{0, error};
    return value;
}

QuickItem setting_choice(const json::Value& value, std::string label) {
    if (label.empty()) {
        label = input_text(value);
        std::ranges::replace(label, '_', ' ');
        if (!label.empty() && label.front() >= 'a' && label.front() <= 'z')
            label.front() = static_cast<char>(label.front() - 'a' + 'A');
    }
    return {.id = json::write(value, {.indent = 0}), .label = std::move(label)};
}

std::vector<QuickItem> setting_choices(const config::SettingSpec& spec) {
    std::vector<QuickItem> result;
    result.reserve(spec.choices.size());
    for (const auto& value : spec.choices) result.push_back(setting_choice(value));
    if (!result.empty()) return result;
    // Короткий целочисленный диапазон удобнее выбирать целиком (например, ширина таба).
    if (spec.default_value.type() == json::Type::kInteger && spec.min && spec.max &&
        *spec.min >= -1000000 && *spec.max <= 1000000 && *spec.min <= *spec.max &&
        *spec.max - *spec.min < 32 && std::floor(*spec.min) == *spec.min &&
        std::floor(*spec.max) == *spec.max) {
        result.reserve(static_cast<std::size_t>(*spec.max - *spec.min) + 1);
        for (auto value = static_cast<std::int64_t>(*spec.min);
             value <= static_cast<std::int64_t>(*spec.max); ++value)
            result.push_back(setting_choice(value));
    }
    return result;
}

SettingsDialog::SettingsDialog(const config::Settings& settings, FontMeasurer& measurer,
                               render::GlyphCache& glyphs, Clipboard& clipboard)
    : settings_(&settings),
      measurer_(&measurer),
      glyphs_(&glyphs),
      clipboard_(&clipboard),
      input_doc_(std::make_shared<Document>()),
      search_doc_(std::make_shared<Document>()) {
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, measurer, clipboard, glyphs,
        EditorOptions{
            .auto_indent = false,
            .scroll_margin_lines = 0,
            .scroll_beyond_last_line = false,
        },
        EditorWidgetOptions{
            .view = {.gutter = false, .highlight_current_line = false},
            .caret_blink = false,
        }));
    search_ = add_child(std::make_unique<EditorWidget>(
        search_doc_, measurer, clipboard, glyphs,
        EditorOptions{
            .auto_indent = false,
            .scroll_margin_lines = 0,
            .scroll_beyond_last_line = false,
        },
        EditorWidgetOptions{
            .view = {.gutter = false, .highlight_current_line = false},
            .caret_blink = false,
        }));
    search_changed_ = search_doc_->on_change().connect([this](const DocumentChange&) {
        if (!suppress_search_) filter_pending_ = true;
    });
    choices_popup_ = add_child(std::make_unique<QuickPanel>(measurer, glyphs, clipboard));
    choices_popup_->on_mouse_accept = [this] {
        if (choices_popup_->item_count() == 0) return;
        const auto item = choices_popup_->item(choices_popup_->selected());
        const auto query = choices_popup_->query();
        pending_ = [this, item, query] { choose_value(item, query); };
    };
    set_visible(false);
}

const config::SettingSpec* SettingsDialog::selected() const {
    return selected_ < items_.size() ? items_[selected_] : nullptr;
}

void SettingsDialog::open(std::string_view category, std::string_view language) {
    language_ = language;
    query_.clear();
    modified_only_ = false;
    filter_pending_ = false;
    search_focus_ = false;
    suppress_search_ = true;
    (void)search_doc_->replace(0, search_doc_->text().size(), "");
    suppress_search_ = false;
    const auto* const found = std::ranges::find(kCategories, category, &SettingsCategory::id);
    select_category(
        found == kCategories.end() ? 1 : static_cast<std::size_t>(found - kCategories.begin()));
    set_visible(true);
}

void SettingsDialog::close() {
    choices_popup_->close();
    set_visible(false);
    message_.clear();
    pending_ = nullptr;
    filter_pending_ = false;
}

void SettingsDialog::dispatch_pending() {
    if (auto const action = std::exchange(pending_, nullptr)) action();
    if (choices_popup_->is_open() && search_focused()) {
        (void)cancel_choices();
        search_focus_ = true;
        if (host()) host()->set_focus(search_);
    }
    if (visible() && std::exchange(filter_pending_, false)) apply_filter();
}

void SettingsDialog::select_category(std::size_t index) {
    category_ = index;
    if (index != 0) browsing_category_ = index;
    scroll_ = 0;
    selected_ = 0;
    rebuild_items();
    focus_value();
}

void SettingsDialog::rebuild_items(std::string_view preserve_key) {
    const std::string key(preserve_key);
    const bool search_focus = search_focused();
    const auto matching = filter_settings(*settings_, "all", query_, modified_only_);
    items_.clear();
    category_counts_.assign(kCategories.size(), 0);
    category_counts_[0] = matching.size();
    const auto group = kCategories[category_].id;
    for (const auto* spec : matching) {
        const auto* category = std::ranges::find(kCategories, spec->category, &SettingsCategory::id);
        if (category != kCategories.end())
            ++category_counts_[static_cast<std::size_t>(category - kCategories.begin())];
        if (group == "all" || spec->category == group) items_.push_back(spec);
    }
    has_overrides_ = std::ranges::any_of(items_, [&](const auto* spec) {
        return uses_override(settings_->origin(spec->key, language_));
    });
    const auto found =
        std::ranges::find_if(items_, [&](const auto* spec) { return spec->key == key; });
    const auto index = found == items_.end()
                           ? std::min(selected_, items_.empty() ? 0 : items_.size() - 1)
                           : static_cast<std::size_t>(found - items_.begin());
    refresh_choices();
    select(index);
    remember_values();
    if (search_focus && host()) {
        search_focus_ = true;
        host()->set_focus(search_);
    }
}

void SettingsDialog::remember_values() {
    user_values_.clear();
    user_values_.reserve(settings_->schema().all().size());
    for (const auto& spec : settings_->schema().all())
        if (!spec.title.empty()) user_values_.push_back(settings_->user_value(spec.key));
}

bool SettingsDialog::search_focused() const {
    return host() && host()->focus() == search_;
}

void SettingsDialog::focus_search() {
    (void)cancel_choices();
    if (!apply_draft()) {
        focus_value();
        return;
    }
    search_focus_ = true;
    if (host()) host()->set_focus(search_);
    search_->controller().set_selections(
        SelectionSet(Selection::range(0, search_doc_->text().size())));
    ++revision_;
}

void SettingsDialog::toggle_modified() {
    (void)cancel_choices();
    if (!apply_draft()) {
        focus_value();
        return;
    }
    modified_only_ = !modified_only_;
    category_ = modified_only_ || !query_.empty() ? 0 : browsing_category_;
    scroll_ = 0;
    rebuild_items();
}

void SettingsDialog::apply_filter() {
    const bool search_focus = search_focused();
    if (!apply_draft()) {
        suppress_search_ = true;
        (void)search_doc_->replace(0, search_doc_->text().size(), query_);
        suppress_search_ = false;
        focus_value();
        return;
    }
    const auto snapshot = search_doc_->text();
    auto query = search_text(snapshot.substr(0, std::min<std::size_t>(snapshot.size(), 513)));
    if (query_.empty() && !query.empty()) category_ = 0;
    if (query.empty() && category_ == 0 && !modified_only_) category_ = browsing_category_;
    const bool changed_query = query != query_;
    const std::string key = selected() && !changed_query ? selected()->key : std::string{};
    query_ = std::move(query);
    if (changed_query) selected_ = 0;
    scroll_ = 0;
    rebuild_items(key);
    if (search_focus && host()) {
        search_focus_ = true;
        host()->set_focus(search_);
    }
}

bool SettingsDialog::cancel() {
    if (cancel_choices()) return true;
    if (details_expanded_) {
        toggle_details();
        return true;
    }
    if (!search_focused()) return false;
    if (search_doc_->text().empty()) {
        focus_value();
        return true;
    }
    (void)search_doc_->replace(0, search_doc_->text().size(), "");
    return true;
}

void SettingsDialog::select(std::size_t index) {
    custom_input_ = false;
    details_expanded_ = false;
    details_scroll_ = 0;
    selected_ = index;
    message_.clear();
    error_ = false;
    load_input();
    ensure_visible();
    layout();
    focus_value();
    ++revision_;
}

void SettingsDialog::load_input() {
    const auto* spec = selected();
    const bool editable =
        spec && !spec->default_value.as_bool() && (choices_for(*spec).empty() || custom_input_);
    original_input_ = spec ? input_text(settings_->user_value(spec->key)) : std::string{};
    // У каждого значения своя история: Undo не переносит текст соседней настройки.
    remove_child(*input_);
    input_doc_ = std::make_shared<Document>(original_input_);
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, *measurer_, *clipboard_, *glyphs_,
        EditorOptions{
            .auto_indent = false,
            .scroll_margin_lines = 0,
            .scroll_beyond_last_line = false,
        },
        EditorWidgetOptions{
            .view = {.gutter = false, .highlight_current_line = false},
            .caret_blink = false,
        }));
    input_->set_visible(editable);
    input_->controller().set_selections(
        SelectionSet(Selection::range(0, input_doc_->text().size())));
    layout();
}

void SettingsDialog::focus_value() {
    search_focus_ = false;
    if (choices_popup_->is_open()) {
        if (host()) host()->set_focus(&choices_popup_->input());
        return;
    }
    if (host()) host()->set_focus(input_->visible() ? static_cast<Widget*>(input_) : this);
}

bool SettingsDialog::has_draft() const {
    return input_->visible() && input_doc_->text().text() != original_input_;
}

bool SettingsDialog::save(const json::Value& value) {
    const auto* spec = selected();
    if (!spec || !on_save) return false;
    const auto result = on_save(spec->key, value);
    error_ = !result;
    message_ = result ? "Saved" : result.error().message;
    if (result) {
        custom_input_ = false;
        rebuild_items(spec->key);
        focus_value();
    }
    ++revision_;
    return result.has_value();
}

bool SettingsDialog::apply_draft() {
    const auto* spec = selected();
    if (!spec || !has_draft()) return true;
    const auto value = parse_setting_input(*spec, input_doc_->text().text());
    if (value) return save(*value);
    message_ = value.error().message;
    error_ = true;
    ++revision_;
    return false;
}

void SettingsDialog::move_selection(int direction) {
    if (choices_popup_->is_open()) {
        choices_popup_->move_selection(direction);
        return;
    }
    if (search_focused()) {
        if (!items_.empty()) select(direction > 0 ? 0 : items_.size() - 1);
        return;
    }
    move_setting(direction);
}

void SettingsDialog::move_setting(int direction) {
    (void)cancel_choices();
    const std::string key = selected() ? selected()->key : std::string{};
    if (items_.empty() || !apply_draft() || items_.empty()) return;
    if (selected() && selected()->key != key) {
        focus_value();
        return;
    }
    if (search_focused()) {
        select(direction > 0 ? 0 : items_.size() - 1);
        return;
    }
    select(adjacent(selected_, items_.size(), direction));
}

void SettingsDialog::move_page(int direction) {
    if (choices_popup_->is_open()) {
        choices_popup_->move_page(direction);
    } else if (details_expanded_ && geometry().compact && !search_focused()) {
        scroll_details(direction * 3);
    } else if (!items_.empty() && apply_draft() && !items_.empty()) {
        const auto count = std::max(1, static_cast<int>(list_rect().h / row_height()) - 1);
        const auto next =
            static_cast<long long>(selected_) + (static_cast<long long>(direction) * count);
        select(static_cast<std::size_t>(
            std::clamp(next, 0LL, static_cast<long long>(items_.size()) - 1)));
    }
}

void SettingsDialog::move_category(int direction) {
    (void)cancel_choices();
    if (!apply_draft()) return;
    select_category(adjacent(category_, kCategories.size(), direction));
}

void SettingsDialog::accept() {
    if (choices_popup_->is_open()) {
        (void)choices_popup_->accept();
        return;
    }
    if (search_focused()) {
        focus_value();
        return;
    }
    const auto* spec = selected();
    if (!spec) return;
    const auto& value = settings_->user_value(spec->key);
    if (const auto boolean = value.as_bool()) {
        (void)save(!*boolean);
    } else if (!choices_for(*spec).empty() && !custom_input_) {
        open_choices();
    } else {
        (void)apply_draft();
    }
}

void SettingsDialog::use_default() {
    (void)cancel_choices();
    if (const auto* spec = selected()) (void)save(spec->default_value);
}

void SettingsDialog::open_project_source() {
    const auto* spec = selected();
    if (spec && !choices_popup_->is_open() && on_open_project_source &&
        settings_->origin(spec->key, language_).layer == config::Layer::kProject && apply_draft())
        on_open_project_source();
}

std::string SettingsDialog::color_theme_preview() const {
    const auto* spec = selected();
    if (!visible() || !spec || spec->key != "color_theme" || !choices_popup_->is_open() ||
        choices_popup_->item_count() == 0)
        return {};
    const auto& id = choices_popup_->item(choices_popup_->selected()).id;
    const auto value = json::parse(id);
    return value && value->as_string() ? *value->as_string() : std::string{};
}

void SettingsDialog::toggle_details() {
    if (!selected() || !geometry().compact || choices_popup_->is_open()) return;
    details_expanded_ = !details_expanded_;
    details_scroll_ = 0;
    ensure_visible();
    layout();
    ++revision_;
}

void SettingsDialog::refresh() {
    if (!visible()) return;
    if (choices_popup_->is_open() && search_focused()) {
        (void)cancel_choices();
        search_focus_ = true;
        if (host()) host()->set_focus(search_);
    }
    if (search_focused())
        search_focus_ = true;
    else if (host() && host()->focus() != this && host()->focus() &&
             host()->focus()->is_within(*this))
        search_focus_ = false;
    if (choices_popup_->is_open()) {
        focus_value();
        return;
    }
    if (host() &&
        (!host()->focus() || !host()->focus()->is_within(*this) || host()->focus() == this)) {
        if (search_focus_)
            host()->set_focus(search_);
        else
            focus_value();
    }
    const bool has_overrides = std::ranges::any_of(items_, [&](const auto* spec) {
        return uses_override(settings_->origin(spec->key, language_));
    });
    if (has_overrides_ != has_overrides) {
        has_overrides_ = has_overrides;
        ensure_visible();
        layout();
        ++revision_;
    }
    std::size_t index = 0;
    bool changed = false;
    for (const auto& spec : settings_->schema().all()) {
        if (spec.title.empty()) continue;
        if (index >= user_values_.size() || user_values_[index] != settings_->user_value(spec.key))
            changed = true;
        ++index;
    }
    if (changed && !has_draft()) {
        const std::string key = selected() ? selected()->key : std::string{};
        rebuild_items(key);
        return;
    }
    const auto* spec = selected();
    if (!visible() || !spec || has_draft() ||
        input_text(settings_->user_value(spec->key)) == original_input_)
        return;
    load_input();
    focus_value();
    ++revision_;
}

const std::vector<QuickItem>& SettingsDialog::choices_for(const config::SettingSpec& spec) const {
    static const std::vector<QuickItem> empty;
    const auto found = choice_cache_.find(spec.key);
    return found == choice_cache_.end() ? empty : found->second;
}

void SettingsDialog::refresh_choices() {
    std::string highlighted;
    if (choices_popup_->is_open() && choices_popup_->item_count() > 0)
        highlighted = choices_popup_->item(choices_popup_->selected()).id;
    choice_cache_.clear();
    for (const auto* spec : items_) {
        auto values = setting_choices(*spec);
        if (on_choices && custom_choice(*spec)) values = on_choices(spec->key);
        if (custom_choice(*spec)) {
            const auto& current = settings_->user_value(spec->key);
            const auto id = json::write(current, {.indent = 0});
            if (std::ranges::find(values, id, &QuickItem::id) == values.end())
                values.push_back(setting_choice(current, input_text(current)));
            values.push_back({
                .id = {},
                .label = "Custom...",
                .detail = spec->key == "font_face" || spec->key == "ui_font_face"
                              ? "Enter a family or file path" : "Enter a theme file path",
            });
        }
        choice_cache_.emplace(spec->key, std::move(values));
    }
    if (choices_popup_->is_open()) {
        choices_popup_->refresh();
        choices_popup_->select_item(highlighted);
        place_choices();
    }
    ++revision_;
}

void SettingsDialog::open_choices() {
    const auto* spec = selected();
    if (!spec || choices_for(*spec).empty() || !apply_draft()) return;
    spec = selected();
    if (!spec || choices_for(*spec).empty()) return;
    const std::string key = spec->key;
    const auto current = json::write(settings_->user_value(key), {.indent = 0});
    QuickPanelSpec popup;
    popup.name = "setting_choices";
    popup.placeholder = key == "color_theme" ? "Filter themes (↑/↓ preview)" : "Filter values...";
    popup.items = [this, key](std::string_view query) {
        const auto found = choice_cache_.find(key);
        if (found == choice_cache_.end()) return std::vector<QuickItem>{};
        auto values = found->second;
        std::optional<QuickItem> custom;
        if (!values.empty() && values.back().id.empty()) {
            custom = values.back();
            values.pop_back();
        }
        const auto current_id = json::write(settings_->user_value(key), {.indent = 0});
        for (auto& item : values)
            if (item.id == current_id) item.hint = "current";
        bounded_fuzzy_filter(values, query);
        if (custom) values.push_back(std::move(*custom));
        return values;
    };
    popup.on_accept = [this](const QuickItem* item, std::string_view query) {
        if (item) choose_value(*item, query);
        return QuickAccept::kKeepOpen;
    };
    choices_popup_->open(std::move(popup));
    input_->set_visible(false);
    place_choices();
    choices_popup_->select_item(current);
    focus_value();
    ++revision_;
}

bool SettingsDialog::cancel_choices() {
    if (!choices_popup_->is_open()) return false;
    choices_popup_->close();
    pending_ = nullptr;
    input_->set_visible(custom_input_);
    focus_value();
    ++revision_;
    return true;
}

void SettingsDialog::choose_value(const QuickItem& item, std::string_view query) {
    const auto* spec = selected();
    if (!spec) return;
    const auto id = item.id;
    const std::string text(query);
    (void)cancel_choices();
    if (id.empty() && custom_choice(*spec)) {
        custom_input_ = true;
        load_input();
        if (!text.empty()) {
            (void)input_doc_->replace(0, input_doc_->text().size(), text);
            input_->controller().set_selections(SelectionSet(Selection::caret(text.size())));
        }
        focus_value();
        return;
    }
    const auto value = json::parse(id);
    if (!value) return;
    const auto error = config::SettingsSchema::validate(*spec, *value);
    if (!error.empty()) {
        message_ = error;
        error_ = true;
        ++revision_;
        return;
    }
    (void)save(*value);
}

void SettingsDialog::place_choices() {
    choices_popup_->place_dropdown(value_rect(selected_), bounds());
}

SettingsDialogLayout SettingsDialog::geometry() const {
    return settings_dialog_layout(bounds(), measurer_->cell_width(), measurer_->line_height());
}

float SettingsDialog::row_height() const {
    const auto g = geometry();
    const float line = measurer_->line_height();
    if (!g.stacked) return std::round(line * 2.5F);
    return std::round(line * (has_overrides_ ? 4.65F : 3.8F));
}

render::Rect SettingsDialog::list_rect() const {
    return geometry().list;
}

float SettingsDialog::inline_details_height() const {
    if (!geometry().compact || !selected()) return 0;
    const auto line = measurer_->line_height();
    const float label = line * 1.35F;
    const float available = std::max(0.0F, list_rect().h - row_height() - label);
    return label + (details_expanded_ ? std::min(line * 5, available) : 0);
}

render::Rect SettingsDialog::details_toggle_rect() const {
    if (!geometry().compact || !selected()) return {};
    const auto row = row_rect(selected_);
    return {row.x + measurer_->cell_width(), row.bottom(),
            std::max(0.0F, std::min(row.w - measurer_->cell_width() * 2,
                                   measurer_->cell_width() * 15)),
            measurer_->line_height() * 1.35F};
}

render::Rect SettingsDialog::inline_details_rect() const {
    if (!details_expanded_ || !geometry().compact || !selected()) return {};
    const auto row = row_rect(selected_);
    const auto pad = measurer_->cell_width();
    const auto label = details_toggle_rect();
    return {row.x + pad, label.bottom(), std::max(0.0F, row.w - pad * 2),
            std::max(0.0F, inline_details_height() - label.h)};
}

std::string SettingsDialog::inline_details_text() const {
    const auto* spec = selected();
    if (!spec) return {};
    auto text = spec->description + "  Default: " + display_value(spec->default_value);
    const auto origin = settings_->origin(spec->key, language_);
    if (!uses_override(origin)) text += "  Source: " + origin_label(origin, language_);
    return text;
}

void SettingsDialog::scroll_details(int amount) {
    const auto rect = inline_details_rect();
    if (rect.empty()) return;
    const auto value = search_text(inline_details_text());
    const auto wrapped = wrap_line(value, measurer_->layout(value), rect.w);
    const auto visible = std::max<std::size_t>(1, static_cast<std::size_t>(rect.h / measurer_->line_height()));
    const auto maximum = wrapped.rows() > visible ? wrapped.rows() - visible : 0;
    details_scroll_ = static_cast<std::size_t>(
        std::clamp(static_cast<long long>(details_scroll_) + amount, 0LL, static_cast<long long>(maximum)));
    ++revision_;
}

render::Rect SettingsDialog::effective_rect(std::size_t index) const {
    const auto row = row_rect(index);
    const auto pad = measurer_->cell_width();
    const auto line = measurer_->line_height();
    const auto value = value_rect(index);
    if (geometry().stacked)
        return {row.x + pad, value.bottom(), std::max(0.0F, row.w - pad * 2), line};
    return {row.x + pad, row.y + line * 1.28F, std::max(0.0F, value.x - row.x - pad * 2), line};
}

render::Rect SettingsDialog::row_rect(std::size_t index) const {
    const auto list = list_rect();
    return {
        list.x,
        list.y + (row_height() * (static_cast<float>(index) - static_cast<float>(scroll_))) +
            (selected_ >= scroll_ && index > selected_ ? inline_details_height() : 0),
        list.w,
        row_height(),
    };
}

render::Rect SettingsDialog::value_rect(std::size_t index) const {
    const auto row = row_rect(index);
    const auto pad = measurer_->cell_width();
    const auto line = measurer_->line_height();
    if (geometry().stacked)
        return {row.x + pad, row.y + (line * 1.65F), std::max(0.0F, row.w - pad * 2), line * 1.65F};
    return {
        row.x + (row.w * 0.56F),
        row.y + ((row.h - (line * 1.65F)) / 2),
        std::max(0.0F, row.w * 0.44F - pad),
        line * 1.65F,
    };
}

render::Rect SettingsDialog::category_rect(std::size_t index) const {
    const auto side = geometry().sidebar;
    const auto height =
        std::min(measurer_->line_height() * 1.9F, side.h / static_cast<float>(kCategories.size()));
    return {side.x, side.y + (height * static_cast<float>(index)), side.w, height};
}

render::Rect SettingsDialog::button_rect(int index) const {
    const auto g = geometry();
    const auto pad = measurer_->cell_width();
    const auto height = std::min(measurer_->line_height() * 1.6F, g.footer.h * 0.75F);
    const auto width = std::min(pad * 14, g.list.w / 3);
    return {
        g.list.right() - (width * static_cast<float>(3 - index)),
        g.footer.y + ((g.footer.h - height) / 2),
        std::max(0.0F, width - pad),
        height,
    };
}

void SettingsDialog::ensure_visible() {
    const auto count =
        std::max<std::size_t>(1, static_cast<std::size_t>(
            std::max(0.0F, list_rect().h - inline_details_height()) / row_height()));
    scroll_ = std::min(selected_, scroll_);
    if (selected_ >= scroll_ + count) scroll_ = selected_ - count + 1;
}

void SettingsDialog::place(const render::Rect& window) {
    const auto pad = measurer_->cell_width();
    const auto width = std::min(std::max(0.0F, window.w - (pad * 2)), pad * 120);
    const auto height =
        std::min(std::max(0.0F, window.h - (pad * 2)), measurer_->line_height() * 38);
    set_bounds(
        {window.x + ((window.w - width) / 2), window.y + ((window.h - height) / 2), width, height});
    if (!geometry().compact) {
        details_expanded_ = false;
        details_scroll_ = 0;
    }
    ensure_visible();
    if (details_expanded_) scroll_details(0);
    layout();
}

void SettingsDialog::layout() {
    if (search_) {
        auto rect = geometry().search;
        const auto pad = std::min(measurer_->cell_width(), rect.w / 4);
        rect.x += pad;
        rect.w = std::max(0.0F, rect.w - (pad * 2));
        rect.y += (rect.h - measurer_->line_height()) / 2;
        rect.h = measurer_->line_height();
        search_->set_bounds(rect);
    }
    if (choices_popup_ && choices_popup_->is_open()) place_choices();
    if (!input_->visible()) return;
    auto rect = value_rect(selected_);
    const auto pad = std::min(measurer_->cell_width(), rect.w / 4);
    rect.x += pad;
    rect.w = std::max(0.0F, rect.w - (pad * 2));
    rect.y += (rect.h - measurer_->line_height()) / 2;
    rect.h = measurer_->line_height();
    input_->set_bounds(rect);
}

void SettingsDialog::draw_text(PaintContext& context, std::string_view text,
                               const render::Rect& rect, render::Color color) const {
    if (rect.empty()) return;
    measurer_->draw_text(
        context.glyphs, fit_text(*measurer_, std::string(text), rect.w), rect.x,
        rect.y + ((rect.h - measurer_->line_height()) / 2) + measurer_->font().metrics().ascent,
        color);
}

void SettingsDialog::draw_wrapped(PaintContext& context, std::string_view text,
                                  const render::Rect& rect, render::Color color, std::size_t first_row) const {
    if (rect.empty()) return;
    const auto value = search_text(std::string(text));
    const auto wrapped = wrap_line(value, measurer_->layout(value), rect.w);
    const auto line = measurer_->line_height();
    for (std::size_t i = first_row; i < wrapped.rows(); ++i) {
        const auto y = rect.y + (line * static_cast<float>(i - first_row));
        if (y + line > rect.bottom()) break;
        const auto begin = wrapped.starts[i];
        const auto end = i + 1 < wrapped.rows() ? wrapped.starts[i + 1] : value.size();
        draw_text(context, std::string_view(value).substr(begin, end - begin),
                  {rect.x, y, rect.w, line}, color);
    }
}

void SettingsDialog::paint_checkbox(PaintContext& context, const render::Rect& rect, bool checked,
                                    std::string_view label) const {
    const auto size = std::min(measurer_->line_height() * 0.8F, rect.h);
    const auto pad = measurer_->cell_width();
    const render::Rect box{rect.x + pad, rect.y + ((rect.h - size) / 2), size, size};
    context.renderer.fill_rect(box,
                               checked ? context.theme.tab_accent : context.theme.panel_border);
    context.renderer.fill_rect(
        {box.x + 1, box.y + 1, std::max(0.0F, size - 2), std::max(0.0F, size - 2)},
        checked ? context.theme.tab_accent : context.theme.panel_input_background);
    if (checked)
        draw_text(context, "✓", {box.x + 1, box.y, box.w, box.h}, context.theme.tab_active_text);
    draw_text(context, label,
              {box.right() + pad, rect.y, std::max(0.0F, rect.right() - box.right() - pad), rect.h},
              checked ? context.theme.text : context.theme.status_text);
}

void SettingsDialog::paint_boolean(PaintContext& context, const render::Rect& rect, bool value,
                                   bool has_focus) const {
    const auto& theme = context.theme;
    context.renderer.fill_rect(rect, has_focus ? theme.tab_accent : theme.panel_border);
    const float inset = has_focus ? 2.0F : 1.0F;
    const float half = std::floor(rect.w / 2);
    for (const bool option : {false, true}) {
        const bool current = option == value;
        const render::Rect segment{
            rect.x + (option ? half : inset), rect.y + inset,
            std::max(0.0F, (option ? rect.w - half : half) - inset),
            std::max(0.0F, rect.h - inset * 2),
        };
        context.renderer.fill_rect(segment, current ? theme.list_selected : theme.panel_input_background);
        if (current)
            context.renderer.fill_rect({segment.x, segment.bottom() - 3, segment.w, 3}, theme.tab_accent);
        const std::string label = std::string(current ? "✓ " : "  ") + (option ? "On" : "Off");
        const float width = measurer_->layout(label).width;
        const float pad = std::max(0.0F, (segment.w - width) / 2);
        draw_text(context, label, {segment.x + pad, segment.y, std::max(0.0F, segment.w - pad), segment.h},
                  current ? theme.tab_active_text : theme.text);
    }
}

void SettingsDialog::paint_rows(PaintContext& context) {
    const auto list = list_rect();
    const auto pad = measurer_->cell_width();
    context.renderer.push_clip(list);
    if (items_.empty()) {
        draw_text(context, "No settings found",
                  {list.x + pad, list.y + (pad * 2), list.w - (pad * 2), measurer_->line_height()},
                  context.theme.tab_active_text);
        draw_wrapped(context,
                     query_.size() > 512 ? "Search is too long. Try a few keywords."
                                         : "Try another search or turn off Modified.",
                     {
                         list.x + pad,
                         list.y + (pad * 2) + (measurer_->line_height() * 1.5F),
                         list.w - (pad * 2),
                         measurer_->line_height() * 3,
                     },
                     context.theme.status_text);
    }
    for (std::size_t i = scroll_; i < items_.size(); ++i) {
        const auto row = row_rect(i);
        if (row.bottom() > list.bottom()) break;
        const auto field = value_rect(i);
        if (i == selected_) context.renderer.fill_rect(row, context.theme.current_line);
        auto title = row;
        title.x += pad;
        title.w = std::max(0.0F, field.x - title.x - pad);
        if (geometry().stacked) {
            title.w = row.w - (pad * 2);
            title.h = measurer_->line_height() * 1.65F;
        }
        const auto origin = settings_->origin(items_[i]->key, language_);
        if (uses_override(origin)) {
            if (!geometry().stacked) title.h = measurer_->line_height() * 1.35F;
            const auto summary = effective_rect(i);
            const auto& effective = settings_->get(items_[i]->key, language_);
            const auto source = origin_label(origin, language_);
            const bool project_link = origin.layer == config::Layer::kProject;
            const std::string label = project_link ? source + " ↗" : source;
            const float source_width = std::min(summary.w * 0.6F, measurer_->layout(label).width + pad);
            const auto value_label = "Effective: " + display_value(effective) + "  ·";
            auto text = summary;
            text.w = std::clamp(measurer_->layout(value_label).width + pad * 0.6F,
                                0.0F, summary.w - source_width);
            draw_text(context, value_label, text, context.theme.status_text);
            draw_text(context, label, {text.right(), summary.y, source_width, summary.h},
                      project_link ? context.theme.list_match : context.theme.status_text);
        }
        draw_text(context, items_[i]->title, title,
                  i == selected_ ? context.theme.tab_active_text : context.theme.text);
        const auto& value = settings_->user_value(items_[i]->key);
        if (modified_setting(*settings_, *items_[i]))
            context.renderer.fill_rect({row.x, row.y + (row.h * 0.4F), 2, row.h * 0.2F},
                                       context.theme.tab_accent);
        if (const auto checked = value.as_bool()) {
            paint_boolean(context, field, *checked, i == selected_ && focused());
            continue;
        }
        const bool active_input = i == selected_ && input_->visible();
        context.renderer.fill_rect(field, active_input && input_->focused()
                                              ? context.theme.tab_accent
                                              : context.theme.panel_border);
        context.renderer.fill_rect(
            {field.x + 1, field.y + 1, std::max(0.0F, field.w - 2), std::max(0.0F, field.h - 2)},
            context.theme.panel_input_background);
        if (active_input) continue;
        std::string text = input_text(value);
        const auto& options = choices_for(*items_[i]);
        if (!options.empty()) {
            const auto found =
                std::ranges::find(options, json::write(value, {.indent = 0}), &QuickItem::id);
            if (found != options.end()) text = found->label;
            draw_text(context, "▾", {field.right() - (pad * 2), field.y, pad * 2, field.h},
                      context.theme.status_text);
        }
        draw_text(context, text,
                  {field.x + pad, field.y, std::max(0.0F, field.w - pad * 4), field.h},
                  context.theme.text);
    }
    if (geometry().compact && selected()) {
        auto toggle = details_toggle_rect();
        context.renderer.fill_rect(toggle, context.theme.panel_input_background);
        toggle.x += pad * 0.5F;
        toggle.w = std::max(0.0F, toggle.w - pad);
        draw_text(context, details_expanded_ ? "Details ▴" : "Details ▾", toggle,
                  context.theme.status_text);
        const auto description = inline_details_rect();
        if (!description.empty())
            draw_wrapped(context, inline_details_text(), description, context.theme.status_text,
                         details_scroll_);
    }
    if (input_->visible()) {
        auto theme = context.theme;
        theme.background = theme.panel_input_background;
        input_->view().set_theme(theme);
        input_->paint(context);
    }
    const auto rows = std::max<std::size_t>(1, static_cast<std::size_t>(list.h / row_height()));
    if (items_.size() > rows) {
        const auto height = list.h * static_cast<float>(rows) / static_cast<float>(items_.size());
        const auto offset =
            list.h * static_cast<float>(scroll_) / static_cast<float>(items_.size());
        context.renderer.fill_rect({list.right() - 2, list.y + offset, 2, height},
                                   context.theme.dim_text);
    }
    context.renderer.pop_clip();
}

void SettingsDialog::paint_details(PaintContext& context) {
    const auto g = geometry();
    const auto pad = measurer_->cell_width();
    const auto line = measurer_->line_height();
    if (const auto* spec = selected(); spec && !g.compact) {
        context.renderer.fill_rect({g.details.x, g.details.y, g.details.w, 1},
                                   context.theme.panel_border);
        const auto origin = settings_->origin(spec->key, language_);
        const auto effective = display_value(settings_->get(spec->key, language_));
        const auto source = origin_label(origin, language_);
        const auto prefix =
            spec->per_language && !language_.empty() ? "For " + language_ + ": " : "Current: ";
        draw_text(
            context, "Default: " + display_value(spec->default_value),
            {g.details.x + pad, g.details.bottom() - (line * 2.4F), g.details.w - (pad * 2), line},
            context.theme.status_text);
        if (!uses_override(origin))
            draw_text(
                context, prefix + effective + "  ·  " + source,
                {g.details.x + pad, g.details.bottom() - (line * 1.2F), g.details.w - (pad * 2), line},
                context.theme.status_text);
        const render::Rect description{
            g.details.x + pad,
            g.details.y + (line * 0.6F),
            g.details.w - (pad * 2),
            g.details.h - (line * 3.4F),
        };
        draw_wrapped(context, spec->description, description, context.theme.status_text);
    }
    const std::string_view labels[] = {"Apply", "Reset value", "Done"};
    for (int i = 0; i < 3; ++i) {
        if (i == 0 && !input_->visible()) continue;
        if (i == 1 && !selected()) continue;
        auto rect = button_rect(i);
        const bool reset_enabled =
            selected() && (has_draft() || modified_setting(*settings_, *selected()));
        context.renderer.fill_rect(
            rect, i == 2 ? context.theme.list_selected : context.theme.panel_input_background);
        rect.x += pad;
        rect.w = std::max(0.0F, rect.w - (pad * 2));
        draw_text(context, labels[i], rect,
                  i == 1 && !reset_enabled ? context.theme.dim_text : context.theme.text);
    }
    const auto side = geometry().sidebar;
    std::string hint = "Ctrl+F  Search";
    if (const auto* spec = selected(); spec && !search_focused()) {
        if (const auto boolean = settings_->user_value(spec->key).as_bool())
            hint = std::string("Enter / Space: turn ") + (*boolean ? "off" : "on");
    }
    if (error_) hint = message_;
    draw_text(
        context, hint,
        {side.x + pad, g.footer.y, std::max(0.0F, button_rect(0).x - side.x - pad * 2), g.footer.h},
        error_ ? context.theme.status_error : context.theme.dim_text);
}

void SettingsDialog::paint(PaintContext& context) {
    const auto& b = bounds();
    const auto g = geometry();
    const auto pad = measurer_->cell_width();
    const auto line = measurer_->line_height();
    context.renderer.push_clip(b);
    context.renderer.fill_rect(b, context.theme.panel_border);
    context.renderer.fill_rect({b.x + 1, b.y + 1, std::max(0.0F, b.w - 2), std::max(0.0F, b.h - 2)},
                               context.theme.panel_background);
    draw_text(context, "Settings", {b.x + (pad * 2), g.search.y - (line * 0.3F), g.sidebar.w, line},
              context.theme.tab_active_text);
    draw_text(context, "User settings", {b.x + (pad * 2), g.search.y + line, g.sidebar.w, line},
              context.theme.status_text);
    context.renderer.fill_rect({g.sidebar.right() + (pad * 0.5F), g.sidebar.y, 1, g.sidebar.h},
                               context.theme.panel_border);
    for (std::size_t i = 0; i < kCategories.size(); ++i) {
        auto rect = category_rect(i);
        if (i == category_) {
            context.renderer.fill_rect(rect, context.theme.current_line);
            context.renderer.fill_rect({rect.x, rect.y + 4, 2, std::max(0.0F, rect.h - 8)},
                                       context.theme.tab_accent);
        }
        rect.x += pad;
        rect.w = std::max(0.0F, rect.w - (pad * 2));
        if (!query_.empty() || modified_only_) {
            const auto count =
                std::to_string(i < category_counts_.size() ? category_counts_[i] : 0);
            const auto width = measurer_->cell_width() * static_cast<float>(count.size() + 1);
            draw_text(context, count, {rect.right() - width, rect.y, width, rect.h},
                      context.theme.dim_text);
            rect.w = std::max(0.0F, rect.w - width - pad);
        }
        draw_text(context, kCategories[i].title, rect,
                  i == category_ ? context.theme.tab_active_text : context.theme.status_text);
    }
    context.renderer.fill_rect(
        g.search, search_focused() ? context.theme.tab_accent : context.theme.panel_border);
    context.renderer.fill_rect(
        {
            g.search.x + 1,
            g.search.y + 1,
            std::max(0.0F, g.search.w - 2),
            std::max(0.0F, g.search.h - 2),
        },
        context.theme.panel_input_background);
    auto theme = context.theme;
    theme.background = theme.panel_input_background;
    search_->view().set_theme(theme);
    search_->paint(context);
    if (search_doc_->text().empty() && !search_focused()) {
        const auto rect = search_->bounds();
        draw_text(context, "Search settings...", rect, context.theme.dim_text);
    }
    paint_checkbox(context, g.modified, modified_only_, "Modified");
    draw_text(context, kCategories[category_].title,
              {g.heading.x + pad, g.heading.y, g.heading.w - (pad * 2), line * 1.1F},
              context.theme.tab_active_text);
    if (g.heading.h >= line * 2.1F)
        draw_text(context, kCategories[category_].description,
                  {g.heading.x + pad, g.heading.y + (line * 1.1F), g.heading.w - (pad * 2), line},
                  context.theme.status_text);
    paint_rows(context);
    paint_details(context);
    if (choices_popup_->is_open()) choices_popup_->paint(context);
    context.renderer.pop_clip();
}

bool SettingsDialog::on_mouse_down(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left) return true;
    (void)cancel_choices();
    const auto inside = [&](const render::Rect& r) {
        return event.x >= r.x && event.x < r.right() && event.y >= r.y && event.y < r.bottom();
    };
    if (inside(geometry().modified)) {
        pending_ = [this] { toggle_modified(); };
        return true;
    }
    for (std::size_t i = 0; i < kCategories.size(); ++i)
        if (inside(category_rect(i))) {
            pending_ = [this, i] {
                if (apply_draft()) select_category(i);
            };
            return true;
        }
    for (int i = 0; i < 3; ++i)
        if (inside(button_rect(i))) {
            pending_ = [this, i] {
                if (i == 0 && input_->visible()) accept();
                if (i == 1 && selected() &&
                    (has_draft() || modified_setting(*settings_, *selected())))
                    use_default();
                if (i == 2 && on_close) on_close();
            };
            return true;
        }
    if (inside(list_rect())) {
        if (inside(details_toggle_rect())) {
            pending_ = [this] { toggle_details(); };
            return true;
        }
        if (inside(inline_details_rect())) return true;
        for (std::size_t index = scroll_; index < items_.size(); ++index) {
            const auto row = row_rect(index);
            if (row.y >= list_rect().bottom()) break;
            if (!inside(row)) continue;
            const auto* spec = items_[index];
            const bool project_link = inside(effective_rect(index)) &&
                                      settings_->origin(spec->key, language_).layer == config::Layer::kProject;
            const bool boolean = settings_->user_value(spec->key).as_bool().has_value();
            const auto field = value_rect(index);
            const std::optional<bool> choice = boolean && inside(field)
                ? std::optional(event.x >= field.x + std::floor(field.w / 2)) : std::nullopt;
            pending_ = [this, key = spec->key, project_link, boolean, choice] {
                if (!apply_draft()) return;
                const auto found = std::ranges::find_if(
                    items_, [&](const auto* item) { return item->key == key; });
                if (found == items_.end()) return;
                select(static_cast<std::size_t>(found - items_.begin()));
                if (project_link) open_project_source();
                else if (boolean) {
                    if (choice && settings_->user_value(key).as_bool() != choice) (void)save(*choice);
                }
                else if (!input_->visible()) accept();
            };
            break;
        }
    }
    return true;
}

bool SettingsDialog::on_wheel(const platform::WheelEvent& event) {
    if (event.dy != 0) {
        const auto details = inline_details_rect();
        const int direction = event.dy > 0 ? -1 : 1;
        const bool inside_details = event.x >= details.x && event.x < details.right() &&
                                    event.y >= details.y && event.y < details.bottom();
        pending_ = [this, direction, inside_details] {
            if (inside_details) scroll_details(direction);
            else move_selection(direction);
        };
    }
    return true;
}

bool SettingsDialog::on_text(std::string_view text) {
    if (text == " ") {
        accept();
    } else if (const auto* spec = selected(); spec && !choices_for(*spec).empty()) {
        open_choices();
        if (choices_popup_->is_open()) choices_popup_->set_query(text);
    } else {
        focus_search();
        if (search_focused()) search_->on_text(text);
    }
    return true;
}

}  // namespace b3ed::ui
