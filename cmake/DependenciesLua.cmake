# SPDX-License-Identifier: GPL-3.0-or-later
# Lua компилируется как C++: lua_error разворачивает стек C++ вместо longjmp через RAII.
# Только VM и библиотеки без доступа к ОС; require реализует хост пакета.
include(FetchContent)
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.4.9.tar.gz
  URL_HASH SHA256=2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME lua-5.4.9.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR _no_cmake)
FetchContent_MakeAvailable(lua)
set(lua_files lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes
  lparser lstate lstring ltable ltm lundump lvm lzio lauxlib lbaselib ltablib lstrlib
  lmathlib lutf8lib)
set(lua_sources "")
foreach(file IN LISTS lua_files)
  list(APPEND lua_sources "${lua_SOURCE_DIR}/src/${file}.c")
endforeach()
set_source_files_properties(${lua_sources} PROPERTIES LANGUAGE CXX)
add_library(b3ed_lua STATIC ${lua_sources})
target_include_directories(b3ed_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}/src")
target_compile_options(b3ed_lua PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)
b3ed_apply_sanitizers(b3ed_lua)
