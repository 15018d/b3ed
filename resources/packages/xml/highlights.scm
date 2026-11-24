; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 The b3ed Authors
; Адаптация markup-захватов upstream к стилям редактора; содержимое XML не исполняется.
(SystemLiteral (URI) @string)
(CDSect (CDStart) @punctuation (CData) @embedded "]]>" @punctuation)
