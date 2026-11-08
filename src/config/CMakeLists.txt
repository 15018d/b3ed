# SPDX-License-Identifier: GPL-3.0-or-later
# Конфигурация: схема настроек, слои, загрузка файлов.
add_library(b3ed_config STATIC
  builtin_settings.cpp
  settings.cpp
  settings_file.cpp
)
target_link_libraries(b3ed_config PUBLIC b3ed_core b3ed_platform)
b3ed_set_warnings(b3ed_config)
