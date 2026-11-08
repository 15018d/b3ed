// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Запись PNG без внешних библиотек: deflate-блоки без сжатия (stored) — файл
// крупнее, но валиден по спецификации. Для скриншотов и эталонных изображений тестов.

#include <cstdint>
#include <span>
#include <string>

namespace b3ed::render {

// rgba — width*height*4 байт, строки сверху вниз.
std::string encode_png(int width, int height, std::span<const std::uint8_t> rgba);

}  // namespace b3ed::render
