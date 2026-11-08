// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Минимальный загрузчик OpenGL 3.3 core: только используемые функции и константы.
// Значения констант — из спецификации OpenGL (glcorearb.h, Khronos).
//
// Без генераторов (glad/GLEW): нам нужно ~45 функций, а не тысячи.

#include <cstddef>
#include <cstdint>

#include "core/result.hpp"

#if defined(_WIN32) && !defined(_WIN64)
#define B3ED_GLAPI __stdcall
#else
#define B3ED_GLAPI
#endif

namespace b3ed::gl {

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLfloat = float;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;
using GLchar = char;
using GLubyte = unsigned char;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;

inline constexpr GLenum kNoError = 0;
inline constexpr GLboolean kFalse = 0;
inline constexpr GLbitfield kColorBufferBit = 0x00004000;
inline constexpr GLenum kTriangles = 0x0004;
inline constexpr GLenum kBlend = 0x0BE2;
inline constexpr GLenum kScissorTest = 0x0C11;
inline constexpr GLenum kOne = 1;
inline constexpr GLenum kOneMinusSrcAlpha = 0x0303;
inline constexpr GLenum kArrayBuffer = 0x8892;
inline constexpr GLenum kStreamDraw = 0x88E0;
inline constexpr GLenum kFloat = 0x1406;
inline constexpr GLenum kUnsignedByte = 0x1401;
inline constexpr GLenum kVertexShader = 0x8B31;
inline constexpr GLenum kFragmentShader = 0x8B30;
inline constexpr GLenum kCompileStatus = 0x8B81;
inline constexpr GLenum kLinkStatus = 0x8B82;
inline constexpr GLenum kInfoLogLength = 0x8B84;
inline constexpr GLenum kTexture2D = 0x0DE1;
inline constexpr GLenum kTexture0 = 0x84C0;
inline constexpr GLenum kTextureMinFilter = 0x2801;
inline constexpr GLenum kTextureMagFilter = 0x2800;
inline constexpr GLenum kTextureWrapS = 0x2802;
inline constexpr GLenum kTextureWrapT = 0x2803;
inline constexpr GLint kNearest = 0x2600;
inline constexpr GLint kClampToEdge = 0x812F;
inline constexpr GLint kR8 = 0x8229;
inline constexpr GLenum kRed = 0x1903;
inline constexpr GLenum kRgba = 0x1908;
inline constexpr GLenum kUnpackAlignment = 0x0CF5;
inline constexpr GLenum kPackAlignment = 0x0D05;
inline constexpr GLenum kVendor = 0x1F00;
inline constexpr GLenum kRenderer = 0x1F01;
inline constexpr GLenum kVersion = 0x1F02;

// X-macro: (имя, возвращаемый тип, параметры).
#define B3ED_GL_FUNCTIONS(X)                                                                       \
    X(Viewport, void, (GLint, GLint, GLsizei, GLsizei))                                            \
    X(ClearColor, void, (GLfloat, GLfloat, GLfloat, GLfloat))                                      \
    X(Clear, void, (GLbitfield))                                                                   \
    X(Enable, void, (GLenum))                                                                      \
    X(Disable, void, (GLenum))                                                                     \
    X(BlendFunc, void, (GLenum, GLenum))                                                           \
    X(Scissor, void, (GLint, GLint, GLsizei, GLsizei))                                             \
    X(GenBuffers, void, (GLsizei, GLuint*))                                                        \
    X(DeleteBuffers, void, (GLsizei, const GLuint*))                                               \
    X(BindBuffer, void, (GLenum, GLuint))                                                          \
    X(BufferData, void, (GLenum, GLsizeiptr, const void*, GLenum))                                 \
    X(BufferSubData, void, (GLenum, GLintptr, GLsizeiptr, const void*))                            \
    X(GenVertexArrays, void, (GLsizei, GLuint*))                                                   \
    X(DeleteVertexArrays, void, (GLsizei, const GLuint*))                                          \
    X(BindVertexArray, void, (GLuint))                                                             \
    X(VertexAttribPointer, void, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))         \
    X(EnableVertexAttribArray, void, (GLuint))                                                     \
    X(CreateShader, GLuint, (GLenum))                                                              \
    X(ShaderSource, void, (GLuint, GLsizei, const GLchar* const*, const GLint*))                   \
    X(CompileShader, void, (GLuint))                                                               \
    X(GetShaderiv, void, (GLuint, GLenum, GLint*))                                                 \
    X(GetShaderInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                                \
    X(DeleteShader, void, (GLuint))                                                                \
    X(CreateProgram, GLuint, ())                                                                   \
    X(AttachShader, void, (GLuint, GLuint))                                                        \
    X(LinkProgram, void, (GLuint))                                                                 \
    X(GetProgramiv, void, (GLuint, GLenum, GLint*))                                                \
    X(GetProgramInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                               \
    X(UseProgram, void, (GLuint))                                                                  \
    X(DeleteProgram, void, (GLuint))                                                               \
    X(GetUniformLocation, GLint, (GLuint, const GLchar*))                                          \
    X(Uniform1i, void, (GLint, GLint))                                                             \
    X(Uniform1f, void, (GLint, GLfloat))                                                           \
    X(Uniform2f, void, (GLint, GLfloat, GLfloat))                                                  \
    X(GenTextures, void, (GLsizei, GLuint*))                                                       \
    X(DeleteTextures, void, (GLsizei, const GLuint*))                                              \
    X(BindTexture, void, (GLenum, GLuint))                                                         \
    X(ActiveTexture, void, (GLenum))                                                               \
    X(TexImage2D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(TexSubImage2D, void,                                                                         \
      (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))                \
    X(TexParameteri, void, (GLenum, GLenum, GLint))                                                \
    X(PixelStorei, void, (GLenum, GLint))                                                          \
    X(DrawArrays, void, (GLenum, GLint, GLsizei))                                                  \
    X(ReadPixels, void, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                   \
    X(GetError, GLenum, ())                                                                        \
    X(GetString, const GLubyte*, (GLenum))                                                         \
    X(Finish, void, ())

// Таблица функций текущего контекста.
// NOLINTBEGIN(bugprone-macro-parentheses): X-macro раскрывается в объявления — скобки невозможны
struct Api {
#define B3ED_GL_DECLARE(name, ret, args) ret(B3ED_GLAPI* name) args = nullptr;
    B3ED_GL_FUNCTIONS(B3ED_GL_DECLARE)
#undef B3ED_GL_DECLARE
};
// NOLINTEND(bugprone-macro-parentheses)

using ProcLoader = void* (*)(const char* name);

// Загрузить все функции; ошибка перечисляет отсутствующие.
Result<Api> load(ProcLoader loader);

}  // namespace b3ed::gl
