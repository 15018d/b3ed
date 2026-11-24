; SPDX-License-Identifier: GPL-3.0-or-later
; Вложенные выделения и ссылки, включая экранирование и многострочный inline-код.
(emphasis) @string
(strong_emphasis) @constant
(strikethrough) @comment
(code_span) @embedded
[(link_destination) (uri_autolink) (link_label) (link_text) (image_description)] @function
[(emphasis_delimiter) (code_span_delimiter)] @punctuation
[(backslash_escape) (hard_line_break)] @string.escape
(html_tag) @tag
