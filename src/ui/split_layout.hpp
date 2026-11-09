// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Сплиты: произвольная сетка групп вкладок.
//
// Раскладка — дерево: лист — группа (EditorGroup), узел — ряд (дети слева направо) или
// колонка (сверху вниз) с долями. Разделить группу «вправо» внутри ряда — вставить
// соседа; поперёк — заменить лист узлом из двух. Виджеты групп при этом не
// переподвешиваются (все — прямые дети SplitLayout): меняются только прямоугольники,
// фокус и состояние редакторов не теряются. Каждую границу можно тянуть мышью.

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "ui/editor_group.hpp"
#include "ui/tree_view.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

enum class SplitDirection : std::uint8_t { kLeft, kRight, kUp, kDown };

// Форма раскладки (для сессии): дерево, листья — группы в порядке groups().
struct SplitShape {
    bool row = true;
    std::vector<float> weights = {};          // NOLINT(readability-redundant-member-init): GCC, designated init
    std::vector<SplitShape> children = {};  // NOLINT(readability-redundant-member-init): пусто — лист
};

// Куда бросить перетаскиваемую вкладку.
struct TabDropTarget {
    EditorGroup* group = nullptr;
    // Край группы — новый сплит в эту сторону; nullopt — в саму группу.
    std::optional<SplitDirection> split = std::nullopt;  // NOLINT(readability-redundant-member-init)
    // Место в полосе вкладок (бросили на полосу); nullopt — в конец.
    std::optional<std::size_t> index = std::nullopt;  // NOLINT(readability-redundant-member-init)
    friend bool operator==(const TabDropTarget&, const TabDropTarget&) = default;
};

class SplitLayout final : public Widget {
public:
    explicit SplitLayout(FontMeasurer& measurer);

    // Группы в порядке обхода (слева направо, сверху вниз); всегда хотя бы одна.
    std::vector<EditorGroup*> groups() const;
    // Новая пустая группа рядом с at (половина её места).
    EditorGroup& split(EditorGroup& at, SplitDirection direction);
    // Убрать группу (не последнюю): её место делят соседи. Редакторы — забрать заранее.
    void remove(EditorGroup& group);
    // Соседняя группа в направлении (по геометрии: ближайшая с наибольшим перекрытием).
    EditorGroup* neighbor(const EditorGroup& from, SplitDirection direction) const;
    // Сделать доли всех узлов равными.
    void equalize();

    // ---- сессия
    SplitShape shape() const;
    // Восстановить раскладку: существующие группы занимают листья по порядку, недостающие
    // создаются (on_group_created), лишние — убираются (они должны быть пусты). Доли,
    // не совпадающие с числом детей, выравниваются. Возвращает groups().
    std::vector<EditorGroup*> set_shape(const SplitShape& shape);

    // ---- перетаскивание вкладок
    // Цель в точке окна: полоса вкладок — место вставки; край группы (четверть со
    // стороны ближайшей кромки) — сплит; середина — в группу. nullopt — мимо групп.
    std::optional<TabDropTarget> drop_target(float x, float y) const;
    // Подсветить цель (nullopt — убрать подсветку).
    void set_drop_highlight(const std::optional<TabDropTarget>& target);

    // Новая группа создана — владелец настраивает её колбэки (заголовки, закрытие).
    std::function<void(EditorGroup&)> on_group_created;

    void layout() override;
    void paint(PaintContext& ctx) override;

private:
    struct Node {
        EditorGroup* group = nullptr;  // лист
        bool row = true;               // узел: true — дети слева направо, false — сверху вниз
        std::vector<std::unique_ptr<Node>> children;
        std::vector<float> weights;  // доли детей (сумма — 1)
        Node* parent = nullptr;
        render::Rect rect;  // последний расчёт раскладки
    };

    EditorGroup& create_group();
    Node* find(const Node& n, const EditorGroup& g) const;
    void layout_node(Node& n, const render::Rect& r);
    void rebuild_splitters();
    void collect(const Node& n, std::vector<EditorGroup*>& out) const;
    float gap() const;
    std::optional<render::Rect> highlight_rect(const TabDropTarget& t) const;

    FontMeasurer* measurer_;
    std::unique_ptr<Node> root_;
    // Граница между детьми index и index+1 узла node.
    struct Border {
        Node* node;
        std::size_t index;
        Splitter* widget;
    };
    std::vector<Border> borders_;
    std::optional<TabDropTarget> highlight_;
};

}  // namespace b3ed::ui
