// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/gl.hpp"

#include <string>

namespace b3ed::gl {

Result<Api> load(ProcLoader loader) {
    Api api;
    std::string missing;
    // Приведение void* → указатель на функцию: условно поддерживается стандартом и
    // гарантировано POSIX/Win32 — это и есть способ, которым работают все загрузчики GL.
// NOLINTBEGIN(bugprone-macro-parentheses): X-macro раскрывается в тип указателя на функцию
#define B3ED_GL_LOAD(name, ret, args)                                                  \
    api.name = reinterpret_cast<ret(B3ED_GLAPI*) args>(loader("gl" #name));            \
    if (!api.name) missing += (missing.empty() ? "gl" : ", gl") + std::string(#name);
    B3ED_GL_FUNCTIONS(B3ED_GL_LOAD)
#undef B3ED_GL_LOAD
    // NOLINTEND(bugprone-macro-parentheses)
    if (!missing.empty()) return Error{0, "OpenGL 3.3 functions are missing: " + missing};
    return api;
}

}  // namespace b3ed::gl
