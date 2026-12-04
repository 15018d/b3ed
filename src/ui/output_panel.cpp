// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/output_panel.hpp"
#include "ui/status_bar.hpp"
#include <algorithm>
#include <cmath>
namespace b3ed::ui {
OutputPanel::OutputPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard)
    : measurer_(&measurer), glyphs_(&glyphs), clipboard_(&clipboard) { set_visible(false); }
float OutputPanel::header_height() const { return std::round(measurer_->line_height() * 1.5F); }
void OutputPanel::set_content(std::string title, std::string text, bool reset_selection) {
    if (document_view_) { remove_child(*document_view_); document_view_ = nullptr; }
    if (form_) { remove_child(*form_); form_ = nullptr; }
    title_ = std::move(title); ++revision_;
    if (editor_ && text == text_ && !reset_selection) return;
    const bool focused = editor_ && editor_->focused();
    std::optional<SelectionSet> selections;
    float scroll_x = 0;
    float scroll_y = 0;
    if (editor_ && !reset_selection && text.starts_with(text_)) selections = editor_->controller().selections();
    if (selections) { scroll_x = editor_->controller().scroll_x(); scroll_y = editor_->controller().scroll_y(); }
    // Новый Document освобождает append-only Storage и историю старого вывода.
    // Одного очистителя Undo недостаточно для часто обновляемых отчётов.
    if (editor_) { remove_child(*editor_); editor_ = nullptr; }
    text_ = std::move(text);
    const auto document = std::make_shared<Document>(text_); document->set_read_only(true);
    editor_ = add_child(std::make_unique<EditorWidget>(document, *measurer_, *clipboard_, *glyphs_,
        EditorOptions{.auto_indent = false, .scroll_margin_lines = 0, .scroll_beyond_last_line = false},
        EditorWidgetOptions{.view = {.gutter = false, .highlight_current_line = false}, .caret_blink = false}));
    if (selections) editor_->controller().set_selections(std::move(*selections));
    layout();
    if (selections) editor_->controller().scroll_to(scroll_x, scroll_y);
    if (focused && host()) host()->set_focus(editor_);
}
void OutputPanel::set_form(std::string title, const plugins::FormSpec& spec, bool reset) {
    title_ = std::move(title); ++revision_;
    if (document_view_) { remove_child(*document_view_); document_view_ = nullptr; }
    if (editor_) { remove_child(*editor_); editor_ = nullptr; }
    if (form_ && !reset) return;
    const bool focused = form_ && host() && host()->focus() && host()->focus()->is_within(*form_);
    if (form_) remove_child(*form_);
    form_ = add_child(std::make_unique<FormPanel>(spec, *measurer_, *glyphs_, *clipboard_));
    layout();
    if (focused && host()) host()->set_focus(form_->first_focus());
}
void OutputPanel::set_document_view(std::string title, const plugins::DocumentViewSpec& spec, bool reset) {
    title_ = std::move(title); text_.clear(); ++revision_;
    if (form_) { remove_child(*form_); form_ = nullptr; }
    if (editor_) { remove_child(*editor_); editor_ = nullptr; }
    if (!document_view_) document_view_ = add_child(std::make_unique<DocumentView>(spec, *measurer_, clipboard_));
    else document_view_->set_document(spec, reset);
    layout();
}
Widget* OutputPanel::focus_target() const {
    if (document_view_) return document_view_;
    return form_ ? form_->first_focus() : editor_;
}
float OutputPanel::preferred_height() const { return form_ ? header_height() + form_->preferred_height() : header_height() * 5; }
void OutputPanel::clear() {
    if (document_view_) { remove_child(*document_view_); document_view_ = nullptr; }
    if (form_) { remove_child(*form_); form_ = nullptr; }
    if (editor_) { remove_child(*editor_); editor_ = nullptr; }
    title_.clear(); text_.clear(); ++revision_;
}
void OutputPanel::layout() {
    if (document_view_) { const auto& b = bounds(); const float h = std::min(b.h, header_height()); document_view_->set_bounds({b.x, b.y + h, b.w, std::max(0.0F, b.h - h)}); }
    if (editor_) { const auto& b = bounds(); const float h = std::min(b.h, header_height()); editor_->set_bounds({b.x, b.y + h, b.w, std::max(0.0F, b.h - h)}); }
    if (form_) { const auto& b = bounds(); const float h = std::min(b.h, header_height()); form_->set_bounds({b.x, b.y + h, b.w, std::max(0.0F, b.h - h)}); }
}
void OutputPanel::paint(PaintContext& context) {
    const auto& b = bounds(); const float h = header_height();
    context.renderer.fill_rect({b.x, b.y, b.w, h}, context.theme.panel_background);
    const float pad = measurer_->cell_width();
    const float baseline = b.y + ((h - measurer_->line_height()) / 2) + measurer_->font().metrics().ascent;
    const bool outline = document_view_ && document_view_->has_navigation();
    measurer_->draw_text(
        context.glyphs,
        fit_text(*measurer_, title_, std::max(0.0F, b.w - (pad * (outline ? 15.0F : 7.0F)))),
        b.x + pad, baseline, context.theme.text);
    if (outline)
        measurer_->draw_text(context.glyphs, "Outline", b.right() - (pad * 12), baseline,
                             document_view_->navigation_visible() ? context.theme.tab_accent
                                                                  : context.theme.dim_text);
    measurer_->draw_text(context.glyphs, "x", b.right() - (pad * 2), baseline, context.theme.dim_text);
    if (editor_) editor_->view().set_theme(context.theme);
    paint_children(context);
}
bool OutputPanel::on_mouse_down(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left || event.y >= bounds().y + header_height()) return false;
    if (event.x >= bounds().right() - (measurer_->cell_width() * 4)) {
        if (on_hide) on_hide();
    } else if (document_view_ && document_view_->has_navigation() &&
               event.x >= bounds().right() - (measurer_->cell_width() * 12)) {
        document_view_->toggle_navigation();
    } else if (on_select) {
        on_select();
    }
    return true;
}
}  // namespace b3ed::ui
