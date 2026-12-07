# Host tests of kb::canopen (components/lib/canopen/README.md): the CiA 402 tables.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_add_unit_test(kb_canopen_cia402_tests SOURCES test_cia402.cpp LIBS kb_canopen)

add_library(kb_canopen_header_checks OBJECT ${_kb_canopen_checks})
kb_strict_target(kb_canopen_header_checks)
target_link_libraries(kb_canopen_header_checks PRIVATE kb_canopen)
