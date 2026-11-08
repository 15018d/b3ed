// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// 2D-рендерер поверх OpenGL 3.3: пакетная отрисовка прямоугольников и глифов.
//
// Всё рисуется одним шейдером из одной текстуры-маски (R8): атлас глифов, в углу
// которого зарезервирован белый тексель — сплошные прямоугольники рисуются как
// «глиф с покрытием 1». Поэтому фон, выделение, курсор и текст идут одним draw call,
// пока не сменится клип.
//
// Координаты — физические пиксели, начало — левый верхний угол окна.
// Цвета — sRGB, смешивание с предумноженной альфой.

#include <cstdint>
#include <span>
#include <vector>

#include "core/result.hpp"
#include "render/gl.hpp"

namespace b3ed::render {

struct Color {
    float r = 0, g = 0, b = 0, a = 1;

    // Из 0xRRGGBB и отдельной альфы.
    static constexpr Color rgb(std::uint32_t hex, float alpha = 1.0F) noexcept {
        return {static_cast<float>((hex >> 16) & 0xFF) / 255.0F,
                static_cast<float>((hex >> 8) & 0xFF) / 255.0F,
                static_cast<float>(hex & 0xFF) / 255.0F, alpha};
    }
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;

    constexpr float right() const noexcept { return x + w; }
    constexpr float bottom() const noexcept { return y + h; }
    constexpr bool empty() const noexcept { return w <= 0 || h <= 0; }
    Rect intersect(const Rect& o) const noexcept;
};

// Прямоугольник в атласе (в текселях).
struct AtlasRect {
    int x = 0, y = 0, w = 0, h = 0;
};

class Renderer {
public:
    static constexpr int kAtlasSize = 2048;

    static Result<Renderer> create(const gl::Api& api);

    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    void begin_frame(int width, int height, Color clear);
    void end_frame();  // отправить остаток пакета
    // Отправить накопленный пакет немедленно (например, перед переиспользованием атласа).
    void flush();

    void fill_rect(const Rect& r, Color c);
    // Глиф из атласа: dst — куда (пиксели), src — откуда (тексели атласа).
    void draw_mask(const Rect& dst, const AtlasRect& src, Color c);

    // Клип-область (вложенные пересекаются). Возврат — к предыдущей.
    void push_clip(const Rect& r);
    void pop_clip();

    // Загрузка покрытия глифа в атлас (data — w*h байт, построчно).
    void upload_mask(const AtlasRect& where, std::span<const std::uint8_t> data);
    // Первая свободная строка атласа (выше — зарезервированный белый тексель).
    static constexpr int kAtlasReservedRows = 2;

    // Пиксели последнего кадра (RGBA, сверху вниз) — для скриншотов и тестов.
    std::vector<std::uint8_t> read_pixels() const;

    std::size_t draw_calls_last_frame() const noexcept { return draw_calls_; }

    // Усиление контраста светлого текста (0 — линейное покрытие, ~0.3–0.5 — как в
    // Sublime/Zed на тёмных темах). Применяется со следующего кадра.
    void set_text_contrast(float k) noexcept { text_contrast_ = k; }
    float text_contrast() const noexcept { return text_contrast_; }

private:
    struct Vertex {
        float x, y, u, v;
        float r, g, b, a;  // предумноженный цвет
    };

    Renderer() = default;
    void apply_clip();
    void release() noexcept;

    gl::Api gl_{};
    gl::GLuint program_ = 0;
    gl::GLuint vao_ = 0;
    gl::GLuint vbo_ = 0;
    gl::GLuint atlas_ = 0;
    gl::GLint u_viewport_ = -1;
    gl::GLint u_text_contrast_ = -1;
    float text_contrast_ = 0.35F;
    std::size_t vbo_capacity_ = 0;  // в вершинах

    int width_ = 0;
    int height_ = 0;
    std::vector<Vertex> batch_;
    std::vector<Rect> clips_;
    std::size_t draw_calls_ = 0;
};

}  // namespace b3ed::render
