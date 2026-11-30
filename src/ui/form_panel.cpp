// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/form_panel.hpp"
#include "ui/status_bar.hpp"
#include <algorithm>
#include <cmath>
namespace b3ed::ui {
class FormPanel::Button final : public Widget {
public:
    Button(FormPanel& form, std::size_t index) : form_(&form), index_(index) {}
    bool focusable() const override { return !form_->busy_ && !form_->spec_.actions[index_].disabled; }
    void on_focus_changed(bool focused) override { (void)focused; request_redraw(); }
    bool on_mouse_down(const platform::MouseButtonEvent& event) override {
        if (event.button == platform::MouseButton::Left && focusable() && form_->on_action) form_->on_action(index_);
        return false;
    }
    void paint(PaintContext& context) override {
        const auto& b = bounds();
        context.renderer.fill_rect(b, focused() ? context.theme.list_selected : context.theme.panel_input_background);
        const auto& metrics = form_->measurer_->font().metrics();
        const float pad = form_->measurer_->cell_width();
        const auto text = fit_text(*form_->measurer_, form_->spec_.actions[index_].label, std::max(0.0F, b.w - (pad * 2)));
        form_->measurer_->draw_text(context.glyphs, text, b.x + pad,
            b.y + ((b.h - form_->measurer_->line_height()) / 2) + metrics.ascent,
            focusable() ? context.theme.text : context.theme.dim_text);
    }
private:
    FormPanel* form_;
    std::size_t index_;
};
FormPanel::FormPanel(const plugins::FormSpec& spec, FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard)
    : spec_(spec), measurer_(&measurer), message_(spec.message) {
    for (const auto& field : spec.fields) {
        const auto document = std::make_shared<Document>(field.text);
        documents_.push_back(document);
        fields_.push_back(add_child(std::make_unique<EditorWidget>(document, measurer, clipboard, glyphs,
            EditorOptions{.auto_indent = false, .scroll_margin_lines = 0, .scroll_beyond_last_line = false},
            EditorWidgetOptions{.view = {.gutter = false, .highlight_current_line = false}, .caret_blink = false})));
    }
    for (std::size_t i = 0; i < spec.actions.size(); ++i) buttons_.push_back(add_child(std::make_unique<Button>(*this, i)));
}
std::vector<std::string> FormPanel::values() const {
    std::vector<std::string> result;
    result.reserve(fields_.size());
    for (const auto* field : fields_) result.push_back(field->controller().document().text().text());
    return result;
}
void FormPanel::set_state(bool busy, std::string message, bool error) {
    if (busy_ == busy && message_ == message && error_ == error) return;
    busy_ = busy; message_ = std::move(message); error_ = error; ++revision_;
    for (const auto& document : documents_) document->set_read_only(busy);
    request_redraw();
}
Widget* FormPanel::first_focus() const { return fields_.empty() ? nullptr : fields_.front(); }
void FormPanel::move_focus(int direction) {
    if (!host()) return;
    std::vector<Widget*> order;
    order.reserve(fields_.size() + buttons_.size());
    for (auto* field : fields_) order.push_back(field);
    for (auto* button : buttons_) if (button->focusable()) order.push_back(button);
    if (order.empty()) return;
    const auto found = std::ranges::find(order, host()->focus());
    if (found == order.end()) { host()->set_focus(direction < 0 ? order.back() : order.front()); return; }
    std::size_t index = static_cast<std::size_t>(found - order.begin());
    if (direction < 0) index = index == 0 ? order.size() - 1 : index - 1;
    else index = (index + 1) % order.size();
    host()->set_focus(order[index]);
}
void FormPanel::accept() {
    if (busy_ || !host() || !on_action) return;
    for (std::size_t i = 0; i < buttons_.size(); ++i)
        if (buttons_[i]->focused() && buttons_[i]->focusable()) { on_action(i); return; }
    for (std::size_t i = 0; i < buttons_.size(); ++i)
        if (buttons_[i]->focusable()) { on_action(i); return; }
}
float FormPanel::row_height() const { return std::round(measurer_->line_height() * 1.8F); }
float FormPanel::preferred_height() const { return row_height() * static_cast<float>(fields_.size() + 2); }
void FormPanel::layout() {
    const auto& b = bounds(); const float row = row_height(); const float pad = measurer_->cell_width();
    const float label = std::min(pad * 12, b.w * 0.35F);
    for (std::size_t i = 0; i < fields_.size(); ++i)
        fields_[i]->set_bounds({b.x + label, b.y + (row * static_cast<float>(i)) + ((row - measurer_->line_height()) / 2),
            std::max(0.0F, b.w - label - pad), measurer_->line_height(),});
    const float width = std::max(0.0F, (b.w - (pad * static_cast<float>(buttons_.size() + 1))) / static_cast<float>(buttons_.size()));
    for (std::size_t i = 0; i < buttons_.size(); ++i)
        buttons_[i]->set_bounds({b.x + pad + ((width + pad) * static_cast<float>(i)),
            b.y + (row * static_cast<float>(fields_.size())), width, row - (pad / 2),});
}
void FormPanel::paint(PaintContext& context) {
    const auto& b = bounds(); const float row = row_height(); const float pad = measurer_->cell_width();
    const auto& font = measurer_->font();
    context.renderer.push_clip(b); context.renderer.fill_rect(b, context.theme.panel_background);
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        const auto& input = fields_[i]->bounds();
        measurer_->draw_text(context.glyphs, fit_text(*measurer_, spec_.fields[i].label, std::max(0.0F, input.x - b.x - pad)),
            b.x + pad, input.y + font.metrics().ascent, context.theme.text);
        context.renderer.fill_rect({input.x, b.y + (row * static_cast<float>(i)), input.w, row - (pad / 2)}, context.theme.panel_input_background);
        auto theme = context.theme; theme.background = theme.panel_input_background; fields_[i]->view().set_theme(theme);
    }
    paint_children(context);
    measurer_->draw_text(context.glyphs, fit_text(*measurer_, message_, std::max(0.0F, b.w - (pad * 2))),
        b.x + pad, b.y + (row * static_cast<float>(fields_.size() + 1)) + font.metrics().ascent,
        error_ ? context.theme.status_error : context.theme.dim_text);
    context.renderer.pop_clip();
}
}  // namespace b3ed::ui
