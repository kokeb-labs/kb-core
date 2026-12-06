# kb::runtime: the machinery a product HAL runs between its managers and kb::handlers (ADR-0037): plain-data
# channel cells, request rings with owner-kept completions, the SafeLine stop path, authority, the part table
# checks, the start runner, the presence hub, the safe worker, the owner step and the liveness gate
# (components/lib/runtime/README.md). Header-only, no boundary file. Only the HAL links kb::runtime; the vocabulary
# applications see (Reading, Outcome, Presence) is in kb::utils.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_add_part(runtime DEPENDS handlers interfaces rtos utils)

# The headers without a selected RTOS backend and without drivers: what the tests, header checks and the cross build
# compile against.
add_library(kb_runtime_api INTERFACE)
target_compile_features(kb_runtime_api INTERFACE ${KB_CXX_FLOOR_FEATURE})
target_include_directories(kb_runtime_api INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/inc>")
target_link_libraries(kb_runtime_api INTERFACE kb_handlers_api)

set(KB_RUNTIME_HEADERS
  kb/runtime/runtime.hpp kb/runtime/authority.hpp kb/runtime/command_cell.hpp kb/runtime/part_table.hpp kb/runtime/presence_hub.hpp kb/runtime/reading_cell.hpp kb/runtime/region.hpp kb/runtime/request_ring.hpp
  kb/runtime/safe_line.hpp kb/runtime/safe_worker.hpp kb/runtime/snapshot_cell.hpp kb/runtime/start_runner.hpp kb/runtime/stop_line.hpp)
kb_header_checks(runtime _kb_runtime_checks HEADERS ${KB_RUNTIME_HEADERS})

# Channel words are 32-bit loads and stores, one instruction on every core; Authority's read-modify-write goes
# through kb::utils (ADR-0039), so the runtime builds and is probed on every core, Armv6-M included.
set_property(GLOBAL APPEND PROPERTY KB_CROSS_SOURCES ${_kb_runtime_checks})
set_property(GLOBAL APPEND PROPERTY KB_CROSS_LIBS kb_runtime_api)

if(KB_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
  add_subdirectory(tests)
endif()
