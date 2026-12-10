# Host tests of kb::canopen (components/lib/canopen/README.md): the CiA 402 tables, and the device node over CANopenNode
# (only when the stack is built, see ../CMakeLists.txt). The device node tests run CANopenNode: they run in the build
# container (tools/preflight.sh --container), never on a development host. compile_fail/ proves the compile-time rules.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
# The node tests run in the build container and on the CI runners; a development host builds them and does not run
# them (ADR-0038: CANopenNode runs in the container only).
# The marker is KOKEB_CI_CONTAINER=1 in the build container image and the CI runners' environment; GITHUB_ACTIONS is
# set on a hosted runner. Anywhere else (a Linux development machine included) the node tests are built, not run:
# turn them on with -DKB_RUN_CANOPEN_NODE_TESTS=ON.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ("$ENV{KOKEB_CI_CONTAINER}" STREQUAL "1" OR "$ENV{GITHUB_ACTIONS}" STREQUAL "true"))
  set(_kb_run_node_tests ON)
else()
  set(_kb_run_node_tests OFF)
endif()
option(KB_RUN_CANOPEN_NODE_TESTS "Run the device node tests (they run CANopenNode)" ${_kb_run_node_tests})
kb_add_unit_test(kb_canopen_cia402_tests SOURCES test_cia402.cpp LIBS kb_canopen)
kb_add_unit_test(kb_canopen_types_tests SOURCES test_types.cpp LIBS kb_canopen)

add_library(kb_canopen_header_checks OBJECT ${_kb_canopen_checks})
kb_strict_target(kb_canopen_header_checks)
target_link_libraries(kb_canopen_header_checks PRIVATE kb_canopen_api)

if(KB_CANOPEN_STACK)
  # test_device_node.cpp (the public node) and test_glue.cpp (the driver layer, which includes CANopenNode headers: a
  # listed boundary file).
  foreach(_kb_t IN ITEMS device_node glue)
    kb_add_unit_test(kb_canopen_${_kb_t}_tests SOURCES test_${_kb_t}.cpp
                     LIBS kb_canopen_stack kb_interfaces_host kb_rtos_backend_none)
    foreach(_kb_target IN ITEMS kb_canopen_${_kb_t}_tests kb_canopen_${_kb_t}_tests_o2)
      target_include_directories(${_kb_target} PRIVATE "${KB_ROOT}/components/lib/canopen/boundary")
      target_include_directories(${_kb_target} SYSTEM PRIVATE "${KB_CANOPENNODE_DIR}")
    endforeach()
    # CANopenNode runs only on Linux (the container and the CI runners); elsewhere the test is built, not run.
    if(NOT KB_RUN_CANOPEN_NODE_TESTS)
      set_tests_properties(kb_canopen_${_kb_t}_tests PROPERTIES DISABLED TRUE)
    endif()
  endforeach()
endif()

kb_add_compile_fail_tests(canopen "${CMAKE_CURRENT_SOURCE_DIR}/compile_fail"
  SOURCES binding_without_write.cpp ring_without_pop.cpp node_copy.cpp
  LIBS kb_canopen_api kb_interfaces_host)
