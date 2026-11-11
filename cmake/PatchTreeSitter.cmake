# SPDX-License-Identifier: GPL-3.0-or-later
# tree-sitter 0.25.10: согласованный доступ к счётчикам общих поддеревьев.
# Копии TSTree используются разными потоками по контракту API. Однако memcpy в
# clone читает volatile ref_count, а проверки читают его неатомарно, одновременно
# с atomic_inc/dec другого потока. Новый TS-тест с быстрым undo выявляет это в TSan.
# Копируем всё, кроме счётчика, и читаем счётчики атомарно. UI не блокируется на разборе.
# Исходный архив не меняем; при изменении ожидаемого кода сборка требует пересмотра.
set(patched "${CMAKE_CURRENT_BINARY_DIR}/tree-sitter-patched")
file(COPY "${tree_sitter_SOURCE_DIR}/lib/src/" DESTINATION "${patched}")
file(READ "${tree_sitter_SOURCE_DIR}/lib/src/atomic.h" atomic)

set(old "#endif  // TREE_SITTER_ATOMIC_H_")
set(new [=[
// ref_count разделяется копиями дерева; volatile не заменяет атомарную загрузку.
static inline uint32_t atomic_load_u32(const volatile uint32_t *p) {
#if defined(__TINYC__)
  return *p;
#elif defined(_WIN32)
  return (uint32_t)InterlockedCompareExchange((long volatile *)p, 0, 0);
#elif defined(__ATOMIC_RELAXED)
  return __atomic_load_n(p, __ATOMIC_RELAXED);
#else
  return __sync_fetch_and_add((volatile uint32_t *)p, 0);
#endif
}

#endif  // TREE_SITTER_ATOMIC_H_]=])
string(FIND "${atomic}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "tree-sitter changed: review atomic helper patch")
endif()
string(REPLACE "${old}" "${new}" atomic "${atomic}")
file(CONFIGURE OUTPUT "${patched}/atomic.h" CONTENT "${atomic}" @ONLY)

file(READ "${tree_sitter_SOURCE_DIR}/lib/src/subtree.c" subtree)
set(old "  memcpy(new_children, old_children, alloc_size);")
set(new [=[  // Счётчик не копируется: он меняется другим потоком и ниже устанавливается в 1.
  size_t ref_offset = self.ptr->child_count * sizeof(Subtree) + offsetof(SubtreeHeapData, ref_count);
  size_t after_ref = ref_offset + sizeof(self.ptr->ref_count);
  memcpy(new_children, old_children, ref_offset);
  memcpy((char *)new_children + after_ref, (const char *)old_children + after_ref, alloc_size - after_ref);]=])
string(FIND "${subtree}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "tree-sitter changed: review subtree clone patch")
endif()
string(REPLACE "${old}" "${new}" subtree "${subtree}")

set(read "([a-z_]+)\\.ptr->ref_count (==|!=|>)")
string(REGEX MATCHALL "${read}" reads "${subtree}")
list(LENGTH reads count)
if(NOT count EQUAL 8)
  message(FATAL_ERROR "tree-sitter changed: review subtree ref_count reads")
endif()
string(REGEX REPLACE "${read}" "atomic_load_u32(&\\1.ptr->ref_count) \\2" subtree "${subtree}")
file(CONFIGURE OUTPUT "${patched}/subtree.c" CONTENT "${subtree}" @ONLY)

# Балансировка парсера также проверяет, принадлежит ли узел только одному дереву.
file(READ "${tree_sitter_SOURCE_DIR}/lib/src/parser.c" parser)
string(REGEX MATCHALL "${read}" reads "${parser}")
list(LENGTH reads count)
if(NOT count EQUAL 2)
  message(FATAL_ERROR "tree-sitter changed: review parser ref_count reads")
endif()
string(REGEX REPLACE "${read}" "atomic_load_u32(&\\1.ptr->ref_count) \\2" parser "${parser}")
file(CONFIGURE OUTPUT "${patched}/parser.c" CONTENT "${parser}" @ONLY)
set(B3ED_TREE_SITTER_SOURCE "${patched}/lib.c")
