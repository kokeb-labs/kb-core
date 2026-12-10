# kb::canopen: the CANopen device part (ADR-0038). The CiA 402 tables (inc/kb/canopen/cia402.hpp) are header-only; the
# device node (inc/kb/canopen/device_node.hpp, od_binding.hpp) runs CANopenNode, which is SOUP: the pinned submodule
# third_party/canopennode (docs/assurance/soup.md), built here as the static library kb_canopen_stack from
#   - the stack's C sources, with their own flags (never edited, never scanned, warnings do not fail the build),
#   - boundary/generated/OD.c, the object dictionary (generated code; a stand-in until the generator, K11),
#   - boundary/co_driver_kb.cpp and boundary/device_node.cpp, the only kb files that include CANopenNode headers,
#     with kb-core's strict flags.
# The stack is built only for a build that selects this part, and only when the submodule is checked out; without it
# the device node is not built (the tables are) and the configure step says so. Only the HAL links kb::canopen.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_add_part(canopen DEPENDS interfaces rtos utils)

# The headers without a selected RTOS backend: what the tests, header checks and the cross build compile against.
add_library(kb_canopen_api INTERFACE)
target_compile_features(kb_canopen_api INTERFACE ${KB_CXX_FLOOR_FEATURE})
target_include_directories(kb_canopen_api INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/inc>")
target_link_libraries(kb_canopen_api INTERFACE kb_interfaces_contracts)

kb_header_checks(canopen _kb_canopen_checks HEADERS
  kb/canopen/cia402.hpp kb/canopen/device_node.hpp kb/canopen/od_binding.hpp)

# The tables and the node's public headers are plain C++ over kb::interfaces contracts: they build on every core,
# Armv6-M included.
set_property(GLOBAL APPEND PROPERTY KB_CROSS_SOURCES ${_kb_canopen_checks})
set_property(GLOBAL APPEND PROPERTY KB_CROSS_LIBS kb_canopen_api)

set(KB_CANOPENNODE_DIR "${KB_ROOT}/third_party/canopennode" CACHE PATH "The CANopenNode checkout (the pinned submodule)")
set(KB_CANOPEN_STACK OFF)
if(EXISTS "${KB_CANOPENNODE_DIR}/CANopen.c")
  set(KB_CANOPEN_STACK ON)
else()
  message(STATUS "[kb] canopen: ${KB_CANOPENNODE_DIR} is not checked out: the device node is not built "
                 "(git submodule update --init third_party/canopennode)")
endif()

if(KB_CANOPEN_STACK)
  set(_kb_co ${KB_CANOPENNODE_DIR})
  set(_kb_co_boundary "${CMAKE_CURRENT_SOURCE_DIR}/boundary")
  set(_kb_co_glue "${_kb_co_boundary}/co_driver_kb.cpp" "${_kb_co_boundary}/device_node.cpp")
  # Built objects of ADR-0038 point 2: NMT slave and heartbeat producer, heartbeat consumer, SDO server, EMCY
  # producer, SYNC consumer, RPDO and TPDO. Not built: SDO client, NMT master, gateway, TIME, LEDs, LSS, storage.
  add_library(kb_canopen_stack STATIC
    "${_kb_co}/CANopen.c" "${_kb_co}/301/CO_Emergency.c" "${_kb_co}/301/CO_HBconsumer.c"
    "${_kb_co}/301/CO_NMT_Heartbeat.c" "${_kb_co}/301/CO_ODinterface.c" "${_kb_co}/301/CO_PDO.c"
    "${_kb_co}/301/CO_SDOserver.c" "${_kb_co}/301/CO_SYNC.c" "${_kb_co}/301/CO_fifo.c"
    "${_kb_co_boundary}/generated/OD.c" ${_kb_co_glue})
  add_library(kb::canopen_stack ALIAS kb_canopen_stack)
  set_target_properties(kb_canopen_stack PROPERTIES C_STANDARD 11 C_EXTENSIONS ON CXX_EXTENSIONS OFF)
  target_compile_features(kb_canopen_stack PRIVATE ${KB_CXX_BUILD_FEATURE})
  # The stack's headers are system headers: its warnings never fail kb-core's build.
  target_include_directories(kb_canopen_stack SYSTEM PRIVATE "${_kb_co}")
  target_include_directories(kb_canopen_stack PRIVATE "${_kb_co_boundary}" "${_kb_co_boundary}/generated")
  target_link_libraries(kb_canopen_stack PUBLIC kb_canopen_api)
  # kb-core's own two files get the strict flags; the stack's C sources get none of them.
  set_source_files_properties(${_kb_co_glue} PROPERTIES COMPILE_OPTIONS "${KB_STRICT_FLAGS}")
  # The part's INTERFACE target brings the stack to a HAL that builds kb-core in its tree.
  target_link_libraries(kb_canopen INTERFACE $<BUILD_INTERFACE:kb_canopen_stack>)

  # The glue and the node on every core: the Cortex-M cross build compiles them like the headers.
  set_property(GLOBAL APPEND PROPERTY KB_CROSS_SOURCES ${_kb_co_glue})
  set_property(GLOBAL APPEND PROPERTY KB_CROSS_INCLUDES "${_kb_co_boundary}" "${_kb_co_boundary}/generated")
  set_property(GLOBAL APPEND PROPERTY KB_CROSS_SYSTEM_INCLUDES "${_kb_co}")

  # Gate: the stack's objects reference no heap function (ADR-0038 point 2); the tests also count at run time.
  add_custom_target(kb_canopen_heap_gate ALL
    COMMAND "${CMAKE_COMMAND}" -DNM=${CMAKE_NM} -DARCHIVE=$<TARGET_FILE:kb_canopen_stack>
            -P "${KB_ROOT}/cmake/kb_heap_gate.cmake"
    DEPENDS kb_canopen_stack
    COMMENT "Heap gate: no malloc, calloc, realloc or free in the CANopenNode objects"
    VERBATIM)
endif()

if(KB_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
  add_subdirectory(tests)
endif()
