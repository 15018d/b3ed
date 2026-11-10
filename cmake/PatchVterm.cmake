# SPDX-License-Identifier: GPL-3.0-or-later
# libvterm 0.3.3: ограничение CSI/OSC. Обоснование — docs/THIRD_PARTY.md.
# Не меняем распакованный архив: собираем исправленную копию parser.c.
file(READ "${vterm_SOURCE_DIR}/src/parser.c" parser)
set(old [=[        if(vt->parser.v.csi.args[vt->parser.v.csi.argi] == CSI_ARG_MISSING)
          vt->parser.v.csi.args[vt->parser.v.csi.argi] = 0;
        vt->parser.v.csi.args[vt->parser.v.csi.argi] *= 10;
        vt->parser.v.csi.args[vt->parser.v.csi.argi] += c - '0';]=])
set(new [=[        long *arg = &vt->parser.v.csi.args[vt->parser.v.csi.argi];
        if(*arg == CSI_ARG_MISSING)
          *arg = 0;
        long value = CSI_ARG(*arg);
        long flags = *arg & CSI_ARG_FLAG_MORE;
        int digit = c - '0';
        /* b3ed caps geometry at 500x1000; this also avoids downstream int overflow. */
        value = value > (65535L - digit) / 10 ? 65535L : value * 10 + digit;
        *arg = flags | value;]=])
string(FIND "${parser}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "libvterm parser changed: review bounds patch 1")
endif()
string(REPLACE "${old}" "${new}" parser "${parser}")
set(old [=[      if(c == ';') {
        vt->parser.v.csi.argi++;]=])
set(new [=[      if(c == ';') {
        if(vt->parser.v.csi.argi >= CSI_ARGS_MAX - 1)
          break;
        vt->parser.v.csi.argi++;]=])
string(FIND "${parser}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "libvterm parser changed: review bounds patch 2")
endif()
string(REPLACE "${old}" "${new}" parser "${parser}")
set(old [=[        if(vt->parser.v.osc.command == -1)
          vt->parser.v.osc.command = 0;
        else
          vt->parser.v.osc.command *= 10;
        vt->parser.v.osc.command += c - '0';]=])
set(new [=[        if(vt->parser.v.osc.command == -1)
          vt->parser.v.osc.command = 0;
        int digit = c - '0';
        vt->parser.v.osc.command = vt->parser.v.osc.command > (65535 - digit) / 10
          ? 65535 : vt->parser.v.osc.command * 10 + digit;]=])
string(FIND "${parser}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "libvterm parser changed: review bounds patch 3")
endif()
string(REPLACE "${old}" "${new}" parser "${parser}")
set(B3ED_VTERM_PARSER "${CMAKE_CURRENT_BINARY_DIR}/vterm-patched/parser.c")
file(WRITE "${B3ED_VTERM_PARSER}" "${parser}")
