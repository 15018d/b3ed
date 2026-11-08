// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace b3ed::render {
namespace {

constexpr const char* kVertexShader = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
uniform vec2 u_viewport;
out vec2 v_uv;
out vec4 v_color;
void main() {
    gl_Position = vec4(a_pos.x / u_viewport.x * 2.0 - 1.0, 1.0 - a_pos.y / u_viewport.y * 2.0, 0.0, 1.0);
    v_uv = a_uv;
    v_color = a_color;
}
)";

// Коррекция покрытия глифов: светлый текст на тёмном фоне при линейном покрытии
// выглядит тоньше тёмного на светлом (нелинейность восприятия яркости). Покрытие
// возводится в степень 1 - k*L, где L — яркость цвета текста: светлый текст «толще»,
// тёмный не меняется. Сплошные прямоугольники берут белый тексель (покрытие 1) —
// на них коррекция не действует.
constexpr const char* kFragmentShader = R"(#version 330 core
uniform sampler2D u_mask;
uniform float u_text_contrast;
in vec2 v_uv;
in vec4 v_color;
out vec4 o_color;
void main() {
    float coverage = texture(u_mask, v_uv).r;
    vec3 rgb = v_color.a > 0.0 ? v_color.rgb / v_color.a : vec3(0.0);
    float luminance = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    coverage = pow(coverage, 1.0 - u_text_contrast * luminance);
    o_color = v_color * coverage;  // цвет уже предумножен
}
)";

Result<gl::GLuint> compile(const gl::Api& gl, gl::GLenum type, const char* src) {
    const gl::GLuint s = gl.CreateShader(type);
    gl.ShaderSource(s, 1, &src, nullptr);
    gl.CompileShader(s);
    gl::GLint ok = 0;
    gl.GetShaderiv(s, gl::kCompileStatus, &ok);
    if (ok == 0) {
        gl::GLint len = 0;
        gl.GetShaderiv(s, gl::kInfoLogLength, &len);
        std::string log(static_cast<std::size_t>(std::max(len, 1)), '\0');
        gl.GetShaderInfoLog(s, len, nullptr, log.data());
        gl.DeleteShader(s);
        return Error{0, "shader compilation failed: " + log};
    }
    return s;
}

}  // namespace

Rect Rect::intersect(const Rect& o) const noexcept {
    const float l = std::max(x, o.x);
    const float t = std::max(y, o.y);
    const float r = std::min(right(), o.right());
    const float b = std::min(bottom(), o.bottom());
    return {l, t, std::max(0.0F, r - l), std::max(0.0F, b - t)};
}

Result<Renderer> Renderer::create(const gl::Api& api) {
    Renderer r;
    r.gl_ = api;
    const gl::Api& gl = r.gl_;

    auto vs = compile(gl, gl::kVertexShader, kVertexShader);
    if (!vs) return vs.error();
    auto fs = compile(gl, gl::kFragmentShader, kFragmentShader);
    if (!fs) {
        gl.DeleteShader(*vs);
        return fs.error();
    }
    r.program_ = gl.CreateProgram();
    gl.AttachShader(r.program_, *vs);
    gl.AttachShader(r.program_, *fs);
    gl.LinkProgram(r.program_);
    gl.DeleteShader(*vs);
    gl.DeleteShader(*fs);
    gl::GLint linked = 0;
    gl.GetProgramiv(r.program_, gl::kLinkStatus, &linked);
    if (linked == 0) {
        gl::GLint len = 0;
        gl.GetProgramiv(r.program_, gl::kInfoLogLength, &len);
        std::string log(static_cast<std::size_t>(std::max(len, 1)), '\0');
        gl.GetProgramInfoLog(r.program_, len, nullptr, log.data());
        return Error{0, "shader link failed: " + log};
    }
    r.u_viewport_ = gl.GetUniformLocation(r.program_, "u_viewport");
    r.u_text_contrast_ = gl.GetUniformLocation(r.program_, "u_text_contrast");
    gl.UseProgram(r.program_);
    gl.Uniform1i(gl.GetUniformLocation(r.program_, "u_mask"), 0);

    gl.GenVertexArrays(1, &r.vao_);
    gl.BindVertexArray(r.vao_);
    gl.GenBuffers(1, &r.vbo_);
    gl.BindBuffer(gl::kArrayBuffer, r.vbo_);
    constexpr auto stride = static_cast<gl::GLsizei>(sizeof(Vertex));
    // Смещение атрибута передаётся как «указатель» — так устроен API OpenGL.
    // NOLINTBEGIN(performance-no-int-to-ptr)
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 2, gl::kFloat, gl::kFalse, stride,
                           reinterpret_cast<const void*>(offsetof(Vertex, x)));
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, 2, gl::kFloat, gl::kFalse, stride,
                           reinterpret_cast<const void*>(offsetof(Vertex, u)));
    gl.EnableVertexAttribArray(2);
    gl.VertexAttribPointer(2, 4, gl::kFloat, gl::kFalse, stride,
                           reinterpret_cast<const void*>(offsetof(Vertex, r)));
    // NOLINTEND(performance-no-int-to-ptr)

    // Атлас-маска; тексели (0..1, 0..1) — белые: ими рисуются сплошные прямоугольники.
    gl.GenTextures(1, &r.atlas_);
    gl.ActiveTexture(gl::kTexture0);
    gl.BindTexture(gl::kTexture2D, r.atlas_);
    gl.PixelStorei(gl::kUnpackAlignment, 1);
    gl.TexImage2D(gl::kTexture2D, 0, gl::kR8, kAtlasSize, kAtlasSize, 0, gl::kRed, gl::kUnsignedByte, nullptr);
    gl.TexParameteri(gl::kTexture2D, gl::kTextureMinFilter, gl::kNearest);
    gl.TexParameteri(gl::kTexture2D, gl::kTextureMagFilter, gl::kNearest);
    gl.TexParameteri(gl::kTexture2D, gl::kTextureWrapS, gl::kClampToEdge);
    gl.TexParameteri(gl::kTexture2D, gl::kTextureWrapT, gl::kClampToEdge);
    const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
    r.upload_mask({0, 0, 2, 2}, white);

    gl.Enable(gl::kBlend);
    gl.BlendFunc(gl::kOne, gl::kOneMinusSrcAlpha);

    if (const gl::GLenum err = gl.GetError(); err != gl::kNoError)
        return Error{static_cast<int>(err), "OpenGL error during renderer setup"};
    r.batch_.reserve(std::size_t{6} * 4096);
    return r;
}

Renderer::Renderer(Renderer&& o) noexcept
    : gl_(o.gl_),
      program_(std::exchange(o.program_, 0)),
      vao_(std::exchange(o.vao_, 0)),
      vbo_(std::exchange(o.vbo_, 0)),
      atlas_(std::exchange(o.atlas_, 0)),
      u_viewport_(o.u_viewport_),
      u_text_contrast_(o.u_text_contrast_),
      text_contrast_(o.text_contrast_),
      vbo_capacity_(std::exchange(o.vbo_capacity_, 0)),
      width_(o.width_),
      height_(o.height_),
      batch_(std::move(o.batch_)),
      clips_(std::move(o.clips_)),
      draw_calls_(o.draw_calls_) {}

Renderer& Renderer::operator=(Renderer&& o) noexcept {
    if (this != &o) {
        release();
        gl_ = o.gl_;
        program_ = std::exchange(o.program_, 0);
        vao_ = std::exchange(o.vao_, 0);
        vbo_ = std::exchange(o.vbo_, 0);
        atlas_ = std::exchange(o.atlas_, 0);
        u_viewport_ = o.u_viewport_;
        u_text_contrast_ = o.u_text_contrast_;
        text_contrast_ = o.text_contrast_;
        vbo_capacity_ = std::exchange(o.vbo_capacity_, 0);
        width_ = o.width_;
        height_ = o.height_;
        batch_ = std::move(o.batch_);
        clips_ = std::move(o.clips_);
        draw_calls_ = o.draw_calls_;
    }
    return *this;
}

Renderer::~Renderer() { release(); }

void Renderer::release() noexcept {
    // Объекты GL удаляются, только пока жив контекст: Renderer должен умирать раньше окна.
    if (atlas_) gl_.DeleteTextures(1, &atlas_);
    if (vbo_) gl_.DeleteBuffers(1, &vbo_);
    if (vao_) gl_.DeleteVertexArrays(1, &vao_);
    if (program_) gl_.DeleteProgram(program_);
    atlas_ = vbo_ = vao_ = program_ = 0;
}

void Renderer::begin_frame(int width, int height, Color clear) {
    width_ = std::max(width, 1);
    height_ = std::max(height, 1);
    draw_calls_ = 0;
    clips_.clear();
    batch_.clear();
    gl_.Viewport(0, 0, width_, height_);
    gl_.Disable(gl::kScissorTest);
    gl_.ClearColor(clear.r, clear.g, clear.b, clear.a);
    gl_.Clear(gl::kColorBufferBit);
    gl_.UseProgram(program_);
    gl_.Uniform2f(u_viewport_, static_cast<float>(width_), static_cast<float>(height_));
    gl_.Uniform1f(u_text_contrast_, text_contrast_);
    gl_.BindVertexArray(vao_);
    gl_.ActiveTexture(gl::kTexture0);
    gl_.BindTexture(gl::kTexture2D, atlas_);
}

void Renderer::end_frame() { flush(); }

void Renderer::draw_mask(const Rect& dst, const AtlasRect& src, Color c) {
    if (dst.empty()) return;
    constexpr float inv = 1.0F / static_cast<float>(kAtlasSize);
    const float u0 = static_cast<float>(src.x) * inv;
    const float v0 = static_cast<float>(src.y) * inv;
    const float u1 = static_cast<float>(src.x + src.w) * inv;
    const float v1 = static_cast<float>(src.y + src.h) * inv;
    const float r = c.r * c.a;
    const float g = c.g * c.a;
    const float b = c.b * c.a;
    const float a = c.a;
    const Vertex tl{dst.x, dst.y, u0, v0, r, g, b, a};
    const Vertex tr{dst.right(), dst.y, u1, v0, r, g, b, a};
    const Vertex bl{dst.x, dst.bottom(), u0, v1, r, g, b, a};
    const Vertex br{dst.right(), dst.bottom(), u1, v1, r, g, b, a};
    batch_.insert(batch_.end(), {tl, tr, bl, tr, br, bl});
}

void Renderer::fill_rect(const Rect& r, Color c) {
    // Центр белого 2x2-блока: при NEAREST выборке всегда даёт 255.
    draw_mask(r, AtlasRect{0, 0, 1, 1}, c);
}

void Renderer::push_clip(const Rect& r) {
    flush();
    clips_.push_back(clips_.empty() ? r : clips_.back().intersect(r));
    apply_clip();
}

void Renderer::pop_clip() {
    flush();
    if (!clips_.empty()) clips_.pop_back();
    apply_clip();
}

void Renderer::apply_clip() {
    if (clips_.empty()) {
        gl_.Disable(gl::kScissorTest);
        return;
    }
    const Rect& c = clips_.back();
    gl_.Enable(gl::kScissorTest);
    // У OpenGL начало координат — внизу слева.
    const auto x = static_cast<gl::GLint>(std::floor(c.x));
    const auto y = static_cast<gl::GLint>(std::floor(static_cast<float>(height_) - c.bottom()));
    const auto w = static_cast<gl::GLsizei>(std::ceil(c.w));
    const auto h = static_cast<gl::GLsizei>(std::ceil(c.h));
    gl_.Scissor(x, y, std::max(w, 0), std::max(h, 0));
}

void Renderer::flush() {
    if (batch_.empty()) return;
    gl_.BindBuffer(gl::kArrayBuffer, vbo_);
    const std::size_t bytes = batch_.size() * sizeof(Vertex);
    if (batch_.size() > vbo_capacity_) {
        vbo_capacity_ = std::max(batch_.size(), vbo_capacity_ * 2);
        gl_.BufferData(gl::kArrayBuffer, static_cast<gl::GLsizeiptr>(vbo_capacity_ * sizeof(Vertex)),
                       nullptr, gl::kStreamDraw);
    }
    gl_.BufferSubData(gl::kArrayBuffer, 0, static_cast<gl::GLsizeiptr>(bytes), batch_.data());
    gl_.DrawArrays(gl::kTriangles, 0, static_cast<gl::GLsizei>(batch_.size()));
    ++draw_calls_;
    batch_.clear();
}

// Не const: меняет состояние GPU (содержимое атласа), хоть и не поля объекта.
// NOLINTNEXTLINE(readability-make-member-function-const)
void Renderer::upload_mask(const AtlasRect& where, std::span<const std::uint8_t> data) {
    if (where.w <= 0 || where.h <= 0) return;
    gl_.BindTexture(gl::kTexture2D, atlas_);
    gl_.PixelStorei(gl::kUnpackAlignment, 1);
    gl_.TexSubImage2D(gl::kTexture2D, 0, where.x, where.y, where.w, where.h, gl::kRed,
                      gl::kUnsignedByte, data.data());
}

std::vector<std::uint8_t> Renderer::read_pixels() const {
    const auto w = static_cast<std::size_t>(width_);
    const auto h = static_cast<std::size_t>(height_);
    std::vector<std::uint8_t> px(w * h * 4);
    gl_.PixelStorei(gl::kPackAlignment, 1);
    gl_.ReadPixels(0, 0, width_, height_, gl::kRgba, gl::kUnsignedByte, px.data());
    // OpenGL отдаёт снизу вверх — переворачиваем.
    std::vector<std::uint8_t> row(w * 4);
    for (std::size_t y = 0; y < h / 2; ++y) {
        auto* top = px.data() + (y * w * 4);
        auto* bottom = px.data() + ((h - 1 - y) * w * 4);
        std::copy_n(top, w * 4, row.data());
        std::copy_n(bottom, w * 4, top);
        std::copy_n(row.data(), w * 4, bottom);
    }
    return px;
}

}  // namespace b3ed::render
