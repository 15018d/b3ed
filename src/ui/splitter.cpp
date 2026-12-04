// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/splitter.hpp"

namespace b3ed::ui {

void Splitter::on_hover(const platform::MouseMoveEvent& /*e*/) {
    if (hover_) return;
    hover_ = true;
    request_redraw();
}

void Splitter::on_hover_leave() {
    hover_ = false;
    request_redraw();
}

void Splitter::paint(PaintContext& ctx) {
    ctx.renderer.fill_rect(bounds(), hover_ ? ctx.theme.tab_accent : ctx.theme.tab_separator);
}

}  // namespace b3ed::ui
