# SPDX-License-Identifier: GPL-3.0-or-later
# Языковые серверы (LSP): протокол, клиент, описания серверов. Без UI.
add_library(b3ed_lsp STATIC client.cpp code_actions.cpp completion.cpp locations.cpp protocol.cpp servers.cpp workspace_edit.cpp)
target_link_libraries(b3ed_lsp PUBLIC b3ed_core b3ed_platform b3ed_packages)
b3ed_set_warnings(b3ed_lsp)
