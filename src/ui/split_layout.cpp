// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/split_layout.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/assert.hpp"

namespace b3ed::ui {
namespace {

constexpr float kMinCells = 12;  // группа не уже/не ниже стольких ячеек при перетаскивании
constexpr float kEdgeZone = 0.25F;  // доля группы у кромки: бросить вкладку туда — новый сплит

bool is_row(SplitDirection d) noexcept { return d == SplitDirection::kLeft || d == SplitDirection::kRight; }
bool is_after(SplitDirection d) noexcept { return d == SplitDirection::kRight || d == SplitDirection::kDown; }

}  // namespace

SplitLayout::SplitLayout(FontMeasurer& measurer) : measurer_(&measurer), root_(std::make_unique<Node>()) {
    root_->group = add_child(std::make_unique<EditorGroup>(measurer));
}

float SplitLayout::gap() const { return std::max(2.0F, std::round(measurer_->cell_width() * 0.35F)); }

EditorGroup& SplitLayout::create_group() {
    EditorGroup* g = add_child(std::make_unique<EditorGroup>(*measurer_));
    if (on_group_created) on_group_created(*g);
    return *g;
}

void SplitLayout::collect(const Node& n, std::vector<EditorGroup*>& out) const {
    if (n.group) {
        out.push_back(n.group);
        return;
    }
    for (const auto& c : n.children) collect(*c, out);
}

std::vector<EditorGroup*> SplitLayout::groups() const {
    std::vector<EditorGroup*> out;
    collect(*root_, out);
    return out;
}

SplitLayout::Node* SplitLayout::find(const Node& n, const EditorGroup& g) const {
    if (n.group == &g) return const_cast<Node*>(&n);  // NOLINT(cppcoreguidelines-pro-type-const-cast): узлы принадлежат this
    for (const auto& c : n.children)
        if (auto* hit = find(*c, g)) return hit;
    return nullptr;
}

EditorGroup& SplitLayout::split(EditorGroup& at, SplitDirection direction) {
    Node* leaf = find(*root_, at);
    if (!leaf) leaf = find(*root_, *groups().front());
    const bool row = is_row(direction);
    auto fresh = std::make_unique<Node>();
    EditorGroup& created = create_group();
    fresh->group = &created;

    if (Node* parent = leaf->parent; parent && parent->row == row) {
        // Та же ориентация — сосед в том же ряду, делим место группы пополам.
        const auto it = std::ranges::find_if(parent->children, [&](const auto& c) { return c.get() == leaf; });
        const auto i = static_cast<std::size_t>(it - parent->children.begin());
        const float half = parent->weights[i] / 2;
        parent->weights[i] = half;
        const std::size_t at_index = is_after(direction) ? i + 1 : i;
        fresh->parent = parent;
        parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(at_index), std::move(fresh));
        parent->weights.insert(parent->weights.begin() + static_cast<std::ptrdiff_t>(at_index), half);
    } else {
        // Поперёк — лист становится узлом из двух.
        auto old = std::make_unique<Node>();
        old->group = leaf->group;
        old->parent = leaf;
        fresh->parent = leaf;
        leaf->group = nullptr;
        leaf->row = row;
        leaf->children.clear();
        if (is_after(direction)) {
            leaf->children.push_back(std::move(old));
            leaf->children.push_back(std::move(fresh));
        } else {
            leaf->children.push_back(std::move(fresh));
            leaf->children.push_back(std::move(old));
        }
        leaf->weights = {0.5F, 0.5F};
    }
    rebuild_splitters();
    layout();
    return created;
}

void SplitLayout::remove(EditorGroup& group) {
    Node* leaf = find(*root_, group);
    if (!leaf || !leaf->parent) return;  // последнюю группу не убираем
    Node* parent = leaf->parent;
    const auto it = std::ranges::find_if(parent->children, [&](const auto& c) { return c.get() == leaf; });
    const auto i = static_cast<std::size_t>(it - parent->children.begin());
    parent->children.erase(it);
    parent->weights.erase(parent->weights.begin() + static_cast<std::ptrdiff_t>(i));
    float sum = 0;
    for (const float w : parent->weights) sum += w;
    for (float& w : parent->weights) w /= sum;  // место убранной — соседям пропорционально
    (void)remove_child(group);

    if (parent->children.size() == 1) {
        // Узел с одним ребёнком схлопывается в него.
        std::unique_ptr<Node> only = std::move(parent->children.front());
        parent->children.clear();
        parent->group = only->group;
        parent->row = only->row;
        parent->weights = std::move(only->weights);
        parent->children = std::move(only->children);
        for (auto& c : parent->children) c->parent = parent;
    }
    rebuild_splitters();
    layout();
}

void SplitLayout::equalize() {
    const auto visit = [](auto& self, Node& n) -> void {
        if (n.group) return;
        std::ranges::fill(n.weights, 1.0F / static_cast<float>(n.children.size()));
        for (auto& c : n.children) self(self, *c);
    };
    visit(visit, *root_);
    layout();
}

SplitShape SplitLayout::shape() const {
    const auto visit = [](auto& self, const Node& n) -> SplitShape {
        SplitShape out;
        out.row = n.row;
        if (n.group) return out;
        out.weights = n.weights;
        for (const auto& c : n.children) out.children.push_back(self(self, *c));
        return out;
    };
    return visit(visit, *root_);
}

std::vector<EditorGroup*> SplitLayout::set_shape(const SplitShape& shape) {
    std::vector<EditorGroup*> existing = groups();
    std::size_t next = 0;
    const auto build = [&](auto& self, const SplitShape& s, Node* parent) -> std::unique_ptr<Node> {
        // Узел с одним ребёнком — это сам ребёнок.
        const SplitShape* cur = &s;
        while (cur->children.size() == 1) cur = &cur->children.front();
        auto n = std::make_unique<Node>();
        n->parent = parent;
        n->row = cur->row;
        if (cur->children.empty()) {
            n->group = next < existing.size() ? existing[next] : &create_group();
            ++next;
            return n;
        }
        for (const SplitShape& c : cur->children) n->children.push_back(self(self, c, n.get()));
        const bool valid = cur->weights.size() == cur->children.size() &&
                           std::ranges::all_of(cur->weights, [](float w) { return std::isfinite(w) && w > 0; });
        n->weights = valid ? cur->weights : std::vector<float>(cur->children.size(), 1.0F);
        float sum = 0;
        for (const float w : n->weights) sum += w;
        for (float& w : n->weights) w /= sum;
        return n;
    };
    root_ = build(build, shape, nullptr);
    for (std::size_t i = next; i < existing.size(); ++i) {
        B3ED_ASSERT(existing[i]->empty());
        (void)remove_child(*existing[i]);
    }
    rebuild_splitters();
    layout();
    return groups();
}

std::optional<TabDropTarget> SplitLayout::drop_target(float x, float y) const {
    for (EditorGroup* g : groups()) {
        if (!g->contains(x, y)) continue;
        const TabBar& tabs = g->tab_bar();
        if (tabs.visible() && tabs.contains(x, y)) return TabDropTarget{.group = g, .index = tabs.insertion_index(x)};
        const render::Rect& b = g->bounds();
        // Ближайшая кромка (в долях размера группы): у неё — сплит, иначе — в группу.
        const float left = (x - b.x) / b.w;
        const float right = (b.right() - x) / b.w;
        const float top = (y - b.y) / b.h;
        const float bottom = (b.bottom() - y) / b.h;
        const float nearest = std::min({left, right, top, bottom});
        if (nearest >= kEdgeZone) return TabDropTarget{.group = g};
        SplitDirection dir = SplitDirection::kDown;
        if (nearest == left) {
            dir = SplitDirection::kLeft;
        } else if (nearest == right) {
            dir = SplitDirection::kRight;
        } else if (nearest == top) {
            dir = SplitDirection::kUp;
        }
        return TabDropTarget{.group = g, .split = dir};
    }
    return std::nullopt;
}

std::optional<render::Rect> SplitLayout::highlight_rect(const TabDropTarget& t) const {
    const auto all = groups();
    if (!t.group || std::ranges::find(all, t.group) == all.end()) return std::nullopt;
    if (t.index) return t.group->tab_bar().insertion_marker(*t.index);
    render::Rect r = t.group->bounds();
    if (!t.split) return r;
    switch (*t.split) {
        case SplitDirection::kLeft: r.w = std::round(r.w / 2); break;
        case SplitDirection::kRight: r.x += std::round(r.w / 2); r.w -= std::round(r.w / 2); break;
        case SplitDirection::kUp: r.h = std::round(r.h / 2); break;
        case SplitDirection::kDown: r.y += std::round(r.h / 2); r.h -= std::round(r.h / 2); break;
    }
    return r;
}

void SplitLayout::set_drop_highlight(const std::optional<TabDropTarget>& target) {
    if (target == highlight_) return;
    highlight_ = target;
    request_redraw();
}

void SplitLayout::paint(PaintContext& ctx) {
    paint_children(ctx);
    if (!highlight_) return;
    if (const auto r = highlight_rect(*highlight_)) {
        render::Color c = ctx.theme.tab_accent;
        if (!highlight_->index) c.a = 0.22F;  // область группы — полупрозрачно, маркер в полосе — сплошной
        ctx.renderer.fill_rect(*r, c);
    }
}

void SplitLayout::rebuild_splitters() {
    for (const Border& b : borders_) (void)remove_child(*b.widget);
    borders_.clear();
    const auto visit = [this](auto& self, Node& n) -> void {
        if (n.group) return;
        for (std::size_t i = 0; i + 1 < n.children.size(); ++i) {
            Splitter* s = add_child(std::make_unique<Splitter>(n.row ? Splitter::Direction::Columns
                                                                     : Splitter::Direction::Rows));
            Node* node = &n;
            s->on_drag = [this, node, i](float x, float y) {
                // Граница i между детьми i и i+1: новая доля по положению мыши в узле.
                const bool row = node->row;
                const float origin = row ? node->rect.x : node->rect.y;
                const float size = row ? node->rect.w : node->rect.h;
                if (size <= 0) return;
                float start = 0;
                for (std::size_t k = 0; k < i; ++k) start += node->weights[k];
                const float pair = node->weights[i] + node->weights[i + 1];
                const float min = std::min(pair / 2, (measurer_->cell_width() * kMinCells) / size);
                const float f = std::clamp(((row ? x : y) - origin) / size, start + min, start + pair - min);
                node->weights[i] = f - start;
                node->weights[i + 1] = pair - node->weights[i];
                layout();
            };
            borders_.push_back({&n, i, s});
        }
        for (auto& c : n.children) self(self, *c);
    };
    visit(visit, *root_);
}

void SplitLayout::layout_node(Node& n, const render::Rect& r) {
    n.rect = r;
    if (n.group) {
        n.group->set_bounds(r);
        return;
    }
    const float g = gap();
    const std::size_t k = n.children.size();
    const float total = std::max(0.0F, (n.row ? r.w : r.h) - (g * static_cast<float>(k - 1)));
    float pos = n.row ? r.x : r.y;
    const float end = n.row ? r.right() : r.bottom();
    for (std::size_t i = 0; i < k; ++i) {
        // Последний ребёнок берёт остаток: без щелей от округления.
        const float len = i + 1 == k ? std::max(0.0F, end - pos) : std::round(total * n.weights[i]);
        const render::Rect cr = n.row ? render::Rect{pos, r.y, len, r.h} : render::Rect{r.x, pos, r.w, len};
        layout_node(*n.children[i], cr);
        pos += len;
        if (i + 1 < k) {
            for (const Border& b : borders_)
                if (b.node == &n && b.index == i)
                    b.widget->set_bounds(n.row ? render::Rect{pos, r.y, g, r.h} : render::Rect{r.x, pos, r.w, g});
            pos += g;
        }
    }
}

void SplitLayout::layout() { layout_node(*root_, bounds()); }

EditorGroup* SplitLayout::neighbor(const EditorGroup& from, SplitDirection direction) const {
    const render::Rect a = from.bounds();
    constexpr float kEps = 1;
    const auto all = groups();
    std::optional<std::size_t> best;
    float best_distance = 0;
    float best_overlap = 0;
    for (std::size_t gi = 0; gi < all.size(); ++gi) {
        const EditorGroup* g = all[gi];
        if (g == &from) continue;
        const render::Rect b = g->bounds();
        float distance = 0;
        float overlap = 0;
        switch (direction) {
            case SplitDirection::kRight: distance = b.x - a.right(); break;
            case SplitDirection::kLeft: distance = a.x - b.right(); break;
            case SplitDirection::kDown: distance = b.y - a.bottom(); break;
            case SplitDirection::kUp: distance = a.y - b.bottom(); break;
        }
        if (distance < -kEps) continue;  // не в той стороне
        if (is_row(direction)) {
            overlap = std::min(a.bottom(), b.bottom()) - std::max(a.y, b.y);
        } else {
            overlap = std::min(a.right(), b.right()) - std::max(a.x, b.x);
        }
        if (overlap <= 0) continue;
        if (!best || distance < best_distance - kEps || (std::abs(distance - best_distance) <= kEps && overlap > best_overlap)) {
            best = gi;
            best_distance = distance;
            best_overlap = overlap;
        }
    }
    return best ? all[*best] : nullptr;
}

}  // namespace b3ed::ui
