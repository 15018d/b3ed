; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The b3ed Authors
; Имена и диапазоны объявлений для перехода к символам.
(function_declarator declarator: (identifier) @name) @symbol.function
(struct_specifier name: (type_identifier) @name body: (_)) @symbol.struct
(union_specifier name: (type_identifier) @name body: (_)) @symbol.struct
(enum_specifier name: (type_identifier) @name body: (_)) @symbol.enum
(type_definition declarator: (type_identifier) @name) @symbol.type
