// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Адаптер поставляемых ресурсов. Метаданные языков находятся в JSON-пакетах.
#include "syntax/language.hpp"

namespace b3ed::syntax {
LanguageResources builtin_language_resources();
}  // namespace b3ed::syntax
