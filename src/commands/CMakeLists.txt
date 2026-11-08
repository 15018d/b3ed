# SPDX-License-Identifier: GPL-3.0-or-later
# Реестр команд: имена, заголовки, обработчики с JSON-аргументами.
add_library(b3ed_commands STATIC command_registry.cpp)
target_link_libraries(b3ed_commands PUBLIC b3ed_core)
b3ed_set_warnings(b3ed_commands)
