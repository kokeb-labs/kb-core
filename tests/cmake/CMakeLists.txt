# Script tests of the CMake modules in cmake/ (run with cmake -P; no compiler needed).
#   kb_layout_fingerprint   the four vectors of ADR-0041 point 1 and the kb_layout_fingerprint() target function
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
if(NOT KB_BUILD_TESTS)
  return()
endif()

add_test(NAME kb_layout_fingerprint
  COMMAND "${CMAKE_COMMAND}" "-DKB_ROOT=${KB_ROOT}" "-DCMAKE_EXE=${CMAKE_COMMAND}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kb_layout_fingerprint_work"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/test_layout_fingerprint.cmake")
set_tests_properties(kb_layout_fingerprint PROPERTIES LABELS tools)
