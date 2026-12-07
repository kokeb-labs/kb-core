# kb::canopen: the CANopen device part (ADR-0038). So far the CiA 402 tables (inc/kb/canopen/cia402.hpp); the
# CANopenNode glue, the device node and the object-dictionary binding join it in the following work packages.
# Header-only, no boundary file. Only the HAL links kb::canopen.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_add_part(canopen DEPENDS utils)

kb_header_checks(canopen _kb_canopen_checks HEADERS kb/canopen/cia402.hpp)

# The tables are plain constexpr data and functions: they build on every core, Armv6-M included.
set_property(GLOBAL APPEND PROPERTY KB_CROSS_SOURCES ${_kb_canopen_checks})
set_property(GLOBAL APPEND PROPERTY KB_CROSS_LIBS kb::canopen)

if(KB_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
  add_subdirectory(tests)
endif()
