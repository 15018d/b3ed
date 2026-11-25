; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The b3ed Authors
; Имена и диапазоны объявлений для перехода к символам.
(class_declaration name: (identifier) @name) @symbol.class
(record_declaration name: (identifier) @name) @symbol.class
(interface_declaration name: (identifier) @name) @symbol.interface
(enum_declaration name: (identifier) @name) @symbol.enum
(annotation_type_declaration name: (identifier) @name) @symbol.interface
(method_declaration name: (identifier) @name) @symbol.method
(constructor_declaration name: (identifier) @name) @symbol.constructor
(compact_constructor_declaration name: (identifier) @name) @symbol.constructor
(module_declaration name: (_) @name) @symbol.module
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @symbol.field
