// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Подавления LeakSanitizer для системных библиотек (подключается к каждому
// исполняемому файлу в сборке с B3ED_SANITIZE).
// Это не наши утечки: глобальные кеши, которые живут до конца процесса.
//  * fontconfig — конфигурация, разобранная FcInit (освобождается только FcFini);
//  * libX11 — известная утечка в Xutf8TextListToTextProperty (заголовок окна);
//  * Mesa/драйверы GL — внутренние кеши драйвера.
// Всё, что выделено нашим кодом или SDL/FreeType/HarfBuzz, по-прежнему проверяется.

extern "C" const char* __lsan_default_suppressions();  // NOLINT(bugprone-reserved-identifier)
extern "C" const char* __lsan_default_options();       // NOLINT(bugprone-reserved-identifier)

// Не печатать статистику подавлений при каждом выходе.
extern "C" const char* __lsan_default_options() {  // NOLINT(bugprone-reserved-identifier)
    return "print_suppressions=0";
}

extern "C" const char* __lsan_default_suppressions() {  // NOLINT(bugprone-reserved-identifier)
    return "leak:libfontconfig.so\n"
           "leak:libX11.so\n"
           "leak:libxcb\n"
           "leak:libGLX_mesa.so\n"
           "leak:libgallium\n"
           "leak:libEGL_mesa.so\n"
           "leak:libdbus-1.so\n";
}
