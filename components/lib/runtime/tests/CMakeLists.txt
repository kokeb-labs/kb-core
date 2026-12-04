# Host tests of kb::runtime (components/lib/runtime/tests/README.md), one folder per area: channels/ (snapshot
# cells and readers, region header), rings/ (request rings, SafeLine, authority), start/ (part table, start runner,
# presence hub) and safe/ (stop lines, safe worker). Each folder has its single-context unit tests and, where the piece is shared between threads, a stress test
# with std::thread. compile_fail/ proves the compile-time rules.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
find_package(Threads)

# kb_runtime_add_threads_test(<name> SOURCES ...): a std::thread stress test (only when Threads is found).
function(kb_runtime_add_threads_test name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES")
  if(Threads_FOUND)
    kb_add_unit_test(${name} SOURCES ${ARG_SOURCES} LIBS kb_runtime_api kb_interfaces_host kb_rtos_backend_none
                     Threads::Threads)
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_include_directories(${name}_o2 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
    # Coverage builds: the threads share the instrumented code, so its counters must be updated atomically.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND "${CMAKE_CXX_FLAGS}" MATCHES "--coverage|-fprofile-arcs")
      target_compile_options(${name} PRIVATE -fprofile-update=atomic)
    endif()
  endif()
endfunction()

# kb_runtime_add_unit_test(<name> SOURCES ...): a single-context unit test; tests/ is on its include path.
function(kb_runtime_add_unit_test name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES")
  kb_add_unit_test(${name} SOURCES ${ARG_SOURCES} LIBS kb_runtime_api kb_interfaces_host kb_rtos_backend_none)
  target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
  target_include_directories(${name}_o2 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
endfunction()

foreach(_dir IN ITEMS channels rings start safe)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/CMakeLists.txt")
    add_subdirectory(${_dir})
  endif()
endforeach()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/compile_fail/CMakeLists.txt")
  add_subdirectory(compile_fail)
endif()

add_library(kb_runtime_header_checks OBJECT ${_kb_runtime_checks})
kb_strict_target(kb_runtime_header_checks)
target_link_libraries(kb_runtime_header_checks PRIVATE kb_runtime_api)
