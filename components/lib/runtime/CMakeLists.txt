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
  kb/runtime/runtime.hpp kb/runtime/authority.hpp kb/runtime/part_table.hpp kb/runtime/presence_hub.hpp kb/runtime/region.hpp kb/runtime/request_ring.hpp
  kb/runtime/safe_line.hpp kb/runtime/safe_worker.hpp kb/runtime/snapshot_cell.hpp kb/runtime/start_runner.hpp kb/runtime/stop_line.hpp)
kb_header_checks(runtime _kb_runtime_checks HEADERS ${KB_RUNTIME_HEADERS})

# The runtime needs lock-free 32-bit atomics: channel words and Authority::Revoke run across cores and in interrupt
# handlers, so a hidden lock is not allowed (the headers static_assert it). Armv6-M (Cortex-M0, M0+) has no
# exclusive load/store, so the compiler cannot promise lock-freedom there: the cross build leaves the runtime out on
# such a core instead of failing, and a product that includes it gets the static_assert's message. Every target of
# the planned HALs (Cortex-M4F, M7F, ESP32 Xtensa and RISC-V with the A extension) has them.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-std=c++20")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
check_cxx_source_compiles([=[
#include <atomic>
#include <cstdint>
static_assert(std::atomic_ref<uint32_t>::is_always_lock_free && std::atomic<uint32_t>::is_always_lock_free);
int kb_runtime_lock_free_probe() { return 0; }
]=] KB_RUNTIME_LOCK_FREE_32)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
if(KB_RUNTIME_LOCK_FREE_32)
  set_property(GLOBAL APPEND PROPERTY KB_CROSS_SOURCES ${_kb_runtime_checks})
  set_property(GLOBAL APPEND PROPERTY KB_CROSS_LIBS kb_runtime_api)
else()
  message(STATUS "[kb] runtime: no lock-free 32-bit atomics on this target (Armv6-M?); left out of kb_parts_cross")
endif()

if(KB_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
  add_subdirectory(tests)
endif()
