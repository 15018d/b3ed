// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Явные переходы и история окна: состояние вида, фоновое открытие закрытых файлов
// и фиксация только успешных переходов. Позднее чтение не меняет фокус после ввода,
// смены вида, нового перехода или Esc. Недоступные адреса истории пропускаются.

#include "app/editor_app.hpp"

namespace b3ed::app {

std::optional<NavigationPoint> EditorApp::navigation_point() const {
    auto* view = group_->active();
    const Buffer* buffer = buffer_of(view);
    if (!buffer) return std::nullopt;
    NavigationPoint point;
    point.buffer = buffer->id();
    point.path = buffer->path();
    const auto token = navigation_views_.find(view);
    if (token != navigation_views_.end()) point.view = token->second;
    const auto& controller = view->controller();
    point.selections = controller.selections();
    point.scroll_row = controller.scroll_y() / measurer_.line_height();
    point.scroll_column = controller.scroll_x() / measurer_.cell_width();
    point.remember_positions(buffer->document().text());
    return point;
}

void EditorApp::cancel_navigation() {
    cancel_reads();
    saving_actions_.erase("navigation_save");
    navigation_request_.reset();
    if (navigation_loader_) navigation_loader_->cancel();
}

bool EditorApp::navigation_current(const NavigationRequest& request) const {
    if (overlay_open() || (group_->active() && host_->focus() != group_->active())) return false;
    const auto current = navigation_point();
    if (!request.guard) return !current;
    const Buffer* buffer = workspace_.find(request.guard->buffer);
    return current && buffer && buffer->document().version() == request.source_version &&
           same_navigation_place(*current, *request.guard) &&
           current->scroll_row == request.guard->scroll_row &&
           current->scroll_column == request.guard->scroll_column;
}

void EditorApp::navigate_history(bool forward) {
    cancel_navigation();
    close_popups();
    if (overlay_open()) close_overlay();
    for (;;) {
        const auto index = navigation_history_.neighbor(forward);
        if (!index) {
            set_status(
                forward ? "No later navigation locations" : "No earlier navigation locations",
                false);
            return;
        }
        const auto origin = navigation_point();
        NavigationRequest request;
        request.target = navigation_history_.at(*index);
        request.origin = origin;
        request.history_index = index;
        request.forward = forward;
        // Закрытый безымянный документ восстановить нельзя. Одинаковые места
        // могут появиться после удаления текста — не заставляем нажимать ещё раз.
        if ((!workspace_.find(request.target.buffer) && !request.target.path) ||
            (origin && same_navigation_place(*origin, request.target))) {
            navigation_history_.discard(*index);
            continue;
        }
        start_navigation(std::move(request));
        return;
    }
}

void EditorApp::start_navigation(NavigationRequest request) {
    cancel_navigation();
    host_->set_focus(group_->active());
    request.guard = navigation_point();
    if (request.guard)
        if (const Buffer* source = workspace_.find(request.guard->buffer))
            request.source_version = source->document().version();
    Buffer* buffer = workspace_.find(request.target.buffer);
    if (!buffer && request.target.path) buffer = workspace_.find(*request.target.path);
    if (buffer) {
        finish_navigation(std::move(request), *buffer);
        return;
    }
    if (wait_for_saved_navigation(request)) return;
    if (!request.target.path) {
        navigation_failed(request, "Navigation document is no longer open");
        return;
    }
    if (!navigation_loader_)
        navigation_loader_ = std::make_unique<FileLoader>([p = platform_] { p->wake(); },
                                                          FileLoader::WarningPolicy::kAllow);
    request.sequence = navigation_loader_->submit({*request.target.path});
    navigation_request_ = std::move(request);
    set_status("Opening navigation location...", false);
}

bool EditorApp::wait_for_saved_navigation(const NavigationRequest& request) {
    if (!request.target.path) return false;
    std::vector<Buffer*> pending;
    for (const auto& [id, saving] : saving_)
        if (same_file(saving.intent.destination, *request.target.path) ||
            (saving.next && same_file(saving.next->intent.destination, *request.target.path)))
            if (auto* buffer = workspace_.find(id)) pending.push_back(buffer);
    return defer_saves(pending, "navigation_save", [this, request] {
        if (navigation_current(request)) start_navigation(request);
    });
}

void EditorApp::navigation_failed(const NavigationRequest& request, const std::string& message) {
    if (request.history_index) {
        navigation_history_.discard(*request.history_index);
        navigate_history(request.forward);
    } else {
        report_problem(message);
    }
}

void EditorApp::navigation_poll() {
    if (!navigation_request_) return;
    if (!navigation_current(*navigation_request_)) {
        cancel_navigation();
        return;
    }
    auto ready = navigation_loader_->take();
    if (!ready || ready->sequence != navigation_request_->sequence) return;
    auto request = std::move(*navigation_request_);
    navigation_request_.reset();
    if (!ready->result) {
        navigation_failed(request, ready->result.error().message);
        return;
    }
    if (ready->result->size() != 1 || !request.target.path) {
        navigation_failed(request, "Navigation file is no longer available");
        return;
    }
    Buffer* buffer = workspace_.find(*request.target.path);
    if (!buffer && wait_for_saved_navigation(request)) return;
    if (!buffer) buffer = &workspace_.add(std::move(ready->result->front()));
    const std::string warning = buffer->load_warning();
    finish_navigation(std::move(request), *buffer);
    if (!warning.empty()) report_problem(warning);
}

void EditorApp::finish_navigation(NavigationRequest request, Buffer& buffer) {
    auto& point = request.target;
#if B3ED_WITH_TOOLS
    if (request.location) {
        const auto range =
            lsp::location_range(buffer.document().text(), *request.location, request.encoding);
        point.selections = SelectionSet(request.select ? Selection::range(range.start, range.end)
                                                       : Selection::caret(range.start));
    } else if (point.buffer != buffer.id()) {
        navigation_history_.rebind(point.buffer, buffer.id(), buffer.document().text());
        point.restore_positions(buffer.document().text());
    }
#else
    if (point.buffer != buffer.id()) {
        navigation_history_.rebind(point.buffer, buffer.id(), buffer.document().text());
        point.restore_positions(buffer.document().text());
    }
#endif
    ui::EditorWidget* view = nullptr;
    for (const auto& [candidate, token] : navigation_views_)
        if (token == point.view && buffer_of(candidate) == &buffer) view = candidate;
    if (view) {
        activate_view(*view);
    } else {
        if (!activate_existing_view(buffer)) open_view(buffer);
        view = group_->active();
    }
    if (!view) return;
    view->controller().set_selections(point.selections);
#if B3ED_WITH_TOOLS
    if (!request.location)
#endif
        view->controller().scroll_to(point.scroll_column * measurer_.cell_width(),
                                     point.scroll_row * measurer_.line_height());
    view->controller().reveal_primary();
    host_->set_focus(view);
    const auto arrival = navigation_point();
    if (!arrival) return;
    if (request.history_index)
        navigation_history_.commit(*request.history_index, std::move(request.origin), *arrival);
    else if (request.origin)
        navigation_history_.record(std::move(*request.origin), *arrival);
    set_status({}, false);
}

}  // namespace b3ed::app
