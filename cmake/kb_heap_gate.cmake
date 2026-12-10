# The heap gate for the CANopenNode stack (ADR-0038 point 2: static allocation only), run after kb_canopen_stack:
#   cmake -DNM=<nm> -DARCHIVE=<libkb_canopen_stack.a> -P kb_heap_gate.cmake
# Lists the undefined symbols of every object of the archive and fails when one is malloc, calloc, realloc or free
# (the stack builds its objects as globals: CO_USE_GLOBALS). A host test counts allocations at run time as well; this
# gate also covers a path the test does not take.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
cmake_minimum_required(VERSION 3.25)

if(NOT NM OR NOT EXISTS "${ARCHIVE}")
  message(FATAL_ERROR "kb_heap_gate: needs -DNM=<nm> and -DARCHIVE=<static library>")
endif()

execute_process(COMMAND "${NM}" -u "${ARCHIVE}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "kb_heap_gate: ${NM} -u ${ARCHIVE} failed: ${err}")
endif()
# One symbol per line after the U column; Mach-O adds one leading underscore to C names.
string(REPLACE "\n" ";" lines "${out}")
set(calls "")
foreach(line IN LISTS lines)
  if(line MATCHES "(^|[ \t])_?(malloc|calloc|realloc|free|aligned_alloc|posix_memalign|_Znwm|_Znam|_ZdlPv|_ZdaPv)$")
    list(APPEND calls "${CMAKE_MATCH_2}")
  endif()
endforeach()
if(calls)
  list(REMOVE_DUPLICATES calls)
  list(JOIN calls ", " names)
  message(FATAL_ERROR "kb_heap_gate: ${ARCHIVE} references heap functions: ${names} (ADR-0038: static allocation only)")
endif()
message(STATUS "kb_heap_gate: no heap function referenced by ${ARCHIVE}")
