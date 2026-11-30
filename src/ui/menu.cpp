// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/menu.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "core/fuzzy.hpp"
#include "ui/status_bar.hpp"

namespace b3ed::embedded {
extern const std::string_view default_menu;
}  // namespace b3ed::embedded

namespace b3ed::ui {
namespace {

constexpr std::string_view kCheck = "✓";

struct Parser {
    std::string_view source;
    const commands::CommandRegistry* registry;
    const ContextProvider* contexts;
    std::vector<std::string> known_keys;
    std::vector<std::string>* diags;

    void warn(std::string message) const { diags->push_back(std::format("{}: {}", source, std::move(message))); }

    // Пункт выпадающего меню. false — пропустить (причина — в diags).
    bool item(const json::Value& v, const std::string& where, MenuItem& out) const {
        const json::Object* o = v.as_object();
        if (!o) {
            warn(std::format("{}: expected an object", where));
            return false;
        }
        if (const json::Value* c = o->find("caption")) {
            if (!c->as_string()) {
                warn(std::format(R"({}: "caption" must be a string)", where));
                return false;
            }
            out.caption = *c->as_string();
        }
        if (out.caption == "-") {
            out.separator = true;
            return true;
        }
        const json::Value* cmd = o->find("command");
        if (!cmd || !cmd->as_string() || cmd->as_string()->empty()) {
            warn(std::format(R"({}: "command" (string) is required)", where));
            return false;
        }
        out.command = *cmd->as_string();
        if (registry && !registry->find(out.command) && !commands::dynamic_command(out.command)) {
            std::vector<std::string> names;
            for (const commands::CommandInfo* info : registry->all()) names.push_back(info->name);
            const std::string hint = closest_match(out.command, names);
            warn(hint.empty() ? std::format(R"({}: unknown command "{}")", where, out.command)
                              : std::format(R"({}: unknown command "{}" (did you mean "{}"?))", where, out.command, hint));
            return false;
        }
        if (const json::Value* a = o->find("args")) {
            if (!a->as_object()) {
                warn(std::format(R"({}: "args" must be an object)", where));
                return false;
            }
            out.args = *a->as_object();
        }
        if (const json::Value* cb = o->find("checkbox")) {
            std::vector<std::string> d;
            if (!parse_context(*cb, std::format("{}: {} \"checkbox\"", source, where), known_keys, contexts != nullptr,
                               out.checkbox, d)) {
                for (auto& m : d) diags->push_back(std::move(m));
                return false;
            }
            for (auto& m : d) diags->push_back(std::move(m));
            out.is_checkbox = true;
        }
        for (const auto& [k, val] : *o)
            if (k != "caption" && k != "command" && k != "args" && k != "checkbox")
                warn(std::format(R"({}: unknown field "{}")", where, k));
        return true;
    }
};

}  // namespace

Status load_menu_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                      const ContextProvider* contexts, std::vector<MenuItem>& menus, std::vector<std::string>& diagnostics) {
    auto parsed = json::parse(text);
    if (!parsed) return Error{0, std::format("{}:{}", source, parsed.error().message)};
    const json::Array* top = parsed->as_array();
    if (!top) return Error{0, std::format("{}: expected an array of menus", source)};
    const Parser p{source, registry, contexts, contexts ? contexts->keys() : std::vector<std::string>{}, &diagnostics};

    for (std::size_t i = 0; i < top->size(); ++i) {
        const json::Object* o = (*top)[i].as_object();
        const json::Value* id = o ? o->find("id") : nullptr;
        if (!id || !id->as_string() || id->as_string()->empty()) {
            p.warn(std::format(R"(menu #{}: "id" (string) is required)", i + 1));
            continue;
        }
        const json::Value* children = o->find("children");
        if (!children || !children->as_array()) {
            p.warn(std::format(R"(menu "{}": "children" (array) is required)", *id->as_string()));
            continue;
        }
        // Тот же id — дописываем пункты в существующее меню (так пользователь расширяет File и т. п.).
        auto it = std::ranges::find(menus, *id->as_string(), &MenuItem::id);
        if (it == menus.end()) {
            MenuItem menu{.id = *id->as_string()};
            const json::Value* caption = o->find("caption");
            menu.caption = caption && caption->as_string() ? *caption->as_string() : menu.id;
            menus.push_back(std::move(menu));
            it = std::prev(menus.end());
        } else if (const json::Value* caption = o->find("caption"); caption && caption->as_string()) {
            it->caption = *caption->as_string();
        }
        const json::Array& list = *children->as_array();
        for (std::size_t j = 0; j < list.size(); ++j) {
            MenuItem item;
            if (p.item(list[j], std::format(R"(menu "{}" item #{})", it->id, j + 1), item))
                it->children.push_back(std::move(item));
        }
    }
    return {};
}

std::string_view default_menu_text() noexcept { return embedded::default_menu; }

std::vector<std::size_t> menu_bar_indices(const std::vector<MenuItem>& menus, const config::Settings& settings) {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < menus.size(); ++i) {
        if (menus[i].id.starts_with("context.")) continue;
        const auto key = "menu_" + menus[i].id;
        const auto* spec = settings.schema().find(key);
        if (!spec || settings.get(key).as_bool().value_or(true)) indices.push_back(i);
    }
    return indices;
}

// ------------------------------------------------------------------- MenuBar

float MenuBar::preferred_height() const { return std::round(measurer_->line_height() * 1.5F); }

void MenuBar::set_captions(std::vector<std::string> captions) {
    if (captions == captions_) return;
    captions_ = std::move(captions);
    layout();
    request_redraw();
}

void MenuBar::set_open(std::optional<std::size_t> index) {
    if (index == open_) return;
    open_ = index;
    request_redraw();
}

void MenuBar::layout() {
    const float pad = measurer_->cell_width();
    x_.clear();
    float x = std::round(pad * 0.5F);
    for (const std::string& c : captions_) {
        x_.push_back(x);
        x += std::round(measurer_->layout(c).width + (pad * 2));
    }
    x_.push_back(x);  // правый край последнего
}

render::Rect MenuBar::caption_rect(std::size_t index) const {
    const render::Rect& b = bounds();
    if (index + 1 >= x_.size()) return {b.x, b.y, 0, b.h};
    return {b.x + x_[index], b.y, x_[index + 1] - x_[index], b.h};
}

std::optional<std::size_t> MenuBar::caption_at(float x, float y) const {
    if (!contains(x, y)) return std::nullopt;
    for (std::size_t i = 0; i < captions_.size(); ++i) {
        const render::Rect r = caption_rect(i);
        if (x >= r.x && x < r.right()) return i;
    }
    return std::nullopt;
}

bool MenuBar::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (e.button != platform::MouseButton::Left) return true;
    if (const auto i = caption_at(e.x, e.y); i && on_click) on_click(*i);
    return true;
}

void MenuBar::on_hover(const platform::MouseMoveEvent& e) {
    const auto i = caption_at(e.x, e.y);
    if (i != hover_) {
        hover_ = i;
        request_redraw();
    }
    if (i && on_caption_hover) on_caption_hover(*i);
}

void MenuBar::on_hover_leave() {
    if (!hover_) return;
    hover_.reset();
    request_redraw();
}

void MenuBar::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float baseline = b.y + std::round(((b.h - (m.ascent + m.descent)) / 2) + m.ascent);
    ctx.renderer.fill_rect(b, th.tab_bar_background);
    for (std::size_t i = 0; i < captions_.size(); ++i) {
        const render::Rect r = caption_rect(i);
        if (open_ == i) {
            ctx.renderer.fill_rect(r, th.list_selected);
        } else if (hover_ == i) {
            ctx.renderer.fill_rect(r, th.tab_hover_background);
        }
        measurer_->draw_text(ctx.glyphs, captions_[i], r.x + m.cell_width, baseline,
                             open_ == i ? th.tab_active_text : th.status_text);
    }
}

// ----------------------------------------------------------------- MenuPopup

float MenuPopup::row_height(const MenuRow& r) const {
    return r.separator ? std::round(measurer_->line_height() * 0.6F) : std::round(measurer_->line_height() * 1.5F);
}

void MenuPopup::set_rows(std::vector<MenuRow> rows) {
    if (rows != rows_) {
        rows_ = std::move(rows);
        selected_.reset();
    }
    ++revision_;
}

void MenuPopup::place(const render::Rect& anchor, const render::Rect& window) {
    const float cell = measurer_->cell_width();
    float caption_w = 0;
    float shortcut_w = 0;
    float h = std::round(cell * 0.5F) * 2;
    for (const MenuRow& r : rows_) {
        h += row_height(r);
        if (r.separator) continue;
        caption_w = std::max(caption_w, measurer_->layout(r.caption).width);
        if (!r.shortcut.empty()) shortcut_w = std::max(shortcut_w, measurer_->layout(r.shortcut).width);
    }
    // Слева место под галочку, между заголовком и сочетанием — зазор.
    // Те же поля, что в paint(): слева 3 ячейки, справа 3 (2 — после сочетания).
    float w = std::round((cell * 3) + caption_w + (shortcut_w > 0 ? (cell * 4) + shortcut_w : 0) + (cell * 3));
    w = std::min(std::max(w, cell * 18), window.w);
    float x = anchor.x;
    if (x + w > window.right()) x = std::max(window.x, window.right() - w);
    set_bounds({x, anchor.bottom(), w, std::min(h, window.bottom() - anchor.bottom())});
}

void MenuPopup::move_selection(int delta) {
    if (rows_.empty()) return;
    const auto n = static_cast<long long>(rows_.size());
    long long i = delta > 0 ? -1 : n;  // ничего не выбрано — с края
    if (selected_) i = static_cast<long long>(*selected_);
    for (long long step = 0; step < n; ++step) {
        i = (((i + delta) % n) + n) % n;
        if (!rows_[static_cast<std::size_t>(i)].separator) {
            selected_ = static_cast<std::size_t>(i);
            ++revision_;
            return;
        }
    }
}

void MenuPopup::select_first() {
    selected_.reset();
    move_selection(1);
}

std::optional<std::size_t> MenuPopup::row_at(float y) const {
    float top = bounds().y + std::round(measurer_->cell_width() * 0.5F);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const float h = row_height(rows_[i]);
        if (y >= top && y < top + h) return rows_[i].separator ? std::nullopt : std::optional(i);
        top += h;
    }
    return std::nullopt;
}

bool MenuPopup::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (e.button != platform::MouseButton::Left) return true;
    if (const auto i = row_at(e.y)) {
        selected_ = i;
        ++revision_;
        if (on_activate) on_activate(*i);
    }
    return true;
}

void MenuPopup::on_hover(const platform::MouseMoveEvent& e) {
    const auto i = row_at(e.y);
    if (i && i != selected_) {
        selected_ = i;
        ++revision_;
    }
}

void MenuPopup::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float border = std::max(1.0F, std::round(m.cell_width * 0.1F));
    ctx.renderer.push_clip(b);
    ctx.renderer.fill_rect(b, th.panel_border);
    ctx.renderer.fill_rect({b.x + border, b.y + border, b.w - (border * 2), b.h - (border * 2)}, th.panel_background);
    float top = b.y + std::round(m.cell_width * 0.5F);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const MenuRow& r = rows_[i];
        const float h = row_height(r);
        if (r.separator) {
            ctx.renderer.fill_rect({b.x + m.cell_width, top + std::round(h / 2), b.w - (m.cell_width * 2), border},
                                   th.panel_border);
            top += h;
            continue;
        }
        if (selected_ == i) ctx.renderer.fill_rect({b.x + border, top, b.w - (border * 2), h}, th.list_selected);
        const float baseline = top + std::round(((h - (m.ascent + m.descent)) / 2) + m.ascent);
        if (r.checkbox && r.checked) measurer_->draw_text(ctx.glyphs, std::string(kCheck), b.x + m.cell_width, baseline, th.text);
        const float shortcut_w = r.shortcut.empty() ? 0 : measurer_->layout(r.shortcut).width;
        const float caption_x = b.x + (m.cell_width * 3);
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, r.caption, b.right() - caption_x - shortcut_w - (m.cell_width * 3)),
                             caption_x, baseline, th.text);
        if (!r.shortcut.empty())
            measurer_->draw_text(ctx.glyphs, r.shortcut, b.right() - shortcut_w - (m.cell_width * 2), baseline, th.dim_text);
        top += h;
    }
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
