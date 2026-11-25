; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The b3ed Authors
; Имена и диапазоны объявлений для перехода к символам.
(function_declarator declarator: [(identifier) (field_identifier) (qualified_identifier) (destructor_name) (operator_name)] @name) @symbol.function
(class_specifier name: (_) @name body: (_)) @symbol.class
(struct_specifier name: (_) @name body: (_)) @symbol.struct
(union_specifier name: (_) @name body: (_)) @symbol.struct
(enum_specifier name: (_) @name body: (_)) @symbol.enum
(namespace_definition name: (_) @name) @symbol.module
(alias_declaration name: (type_identifier) @name) @symbol.type
(type_definition declarator: (type_identifier) @name) @symbol.type
