; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The b3ed Authors
; Имена и диапазоны объявлений для перехода к символам.
(function_declaration name: (identifier) @name) @symbol.function
(method_declaration name: (field_identifier) @name) @symbol.method
(type_spec name: (type_identifier) @name) @symbol.type
