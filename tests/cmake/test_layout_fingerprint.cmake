# Tests of cmake/kb_layout_fingerprint.cmake (ADR-0041 point 1). Each vector builds a throwaway tree under WORK and
# runs the module in a child cmake -P (so a configure error is an exit code, not the end of this test):
#   1. the same tree twice, and a copy at another path, give the same value
#   2. an edit two includes deep changes it
#   3. an unresolved quoted include fails, naming the include; an angle-bracket include is not followed
#   4. an include cycle terminates
#   5. includes resolve against include directories (the HAL's and kb-core's), the nearest directory first
#   6. kb_layout_fingerprint(TARGET ...) generates the header, adds it to the target and is stable across configures
# Run: cmake -DKB_ROOT=<kb-core> -DCMAKE_EXE=<cmake> -DWORK=<scratch dir> -P test_layout_fingerprint.cmake
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
cmake_minimum_required(VERSION 3.25)

set(CLI "${KB_ROOT}/tests/cmake/fingerprint_cli.cmake")
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# A macro, so the condition sees the caller's variables.
macro(check condition message)
  cmake_language(EVAL CODE "if(NOT (${condition}))\n  message(FATAL_ERROR [==[FAIL: ${message}]==])\nendif()")
endmacro()

function(put path text)
  get_filename_component(dir "${path}" DIRECTORY)
  file(MAKE_DIRECTORY "${dir}")
  file(WRITE "${path}" "${text}")
endfunction()

# fingerprint(<root> <dirs> <out value> <out rc> <out text>)
function(fingerprint root dirs out_value out_rc out_text)
  execute_process(COMMAND "${CMAKE_EXE}" "-DKB_ROOT=${KB_ROOT}" "-DROOT=${root}" "-DDIRS=${dirs}" -P "${CLI}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  set(text "${out}${err}")
  set(value "")
  if(text MATCHES "FINGERPRINT (0x[0-9A-F]+U)")
    set(value "${CMAKE_MATCH_1}")
  endif()
  set(${out_value} "${value}" PARENT_SCOPE)
  set(${out_rc} "${rc}" PARENT_SCOPE)
  set(${out_text} "${text}" PARENT_SCOPE)
endfunction()

function(make_tree dir)
  put("${dir}/inc/region.hpp" "#ifndef R\n#define R\n#include \"a.hpp\"\n#include <cstdint>\nstruct Region { int x; };\n#endif\n")
  put("${dir}/inc/a.hpp" "#pragma once\n#include \"sub/b.hpp\"\n")
  put("${dir}/inc/sub/b.hpp" "#pragma once\n#include \"c.hpp\"\n")
  put("${dir}/inc/sub/c.hpp" "#pragma once\nstruct C { int v; };\n")
endfunction()

# 1. Determinism, and independence of the tree's path.
make_tree("${WORK}/t1")
make_tree("${WORK}/t1_copy")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v1 rc text)
check("rc EQUAL 0" "vector 1: run failed: ${text}")
string(LENGTH "${v1}" v1_length)
check("v1 MATCHES \"^0x[0-9A-F]+U$\" AND v1_length EQUAL 11" "vector 1: value '${v1}' is not a 32-bit hex literal")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v1b rc text)
check("v1 STREQUAL v1b" "vector 1: same tree twice gave ${v1} and ${v1b}")
fingerprint("${WORK}/t1_copy/inc/region.hpp" "${WORK}/t1_copy/inc" v1c rc text)
check("v1 STREQUAL v1c" "vector 1: a copy at another path gave ${v1c}, not ${v1}")
check("text MATCHES \"c\\\\.hpp\"" "vector 1: the closure lacks the header two includes deep")
check("NOT text MATCHES \"cstdint\"" "vector 3: an angle-bracket include was followed")

# 2. An edit two includes deep changes the value; undoing it restores the value.
put("${WORK}/t1/inc/sub/c.hpp" "#pragma once\nstruct C { int v; int w; };\n")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v2 rc text)
check("NOT v2 STREQUAL v1" "vector 2: an edit two includes deep left the value at ${v1}")
put("${WORK}/t1/inc/sub/c.hpp" "#pragma once\nstruct C { int v; };\n")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v2b rc text)
check("v2b STREQUAL v1" "vector 2: undoing the edit gave ${v2b}, not ${v1}")
# A file outside the closure does not matter.
put("${WORK}/t1/inc/unrelated.hpp" "#pragma once\nint unrelated;\n")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v2c rc text)
check("v2c STREQUAL v1" "vector 2: a file outside the closure changed the value")

# 3. An unresolved quoted include is a configure error naming the include.
put("${WORK}/t1/inc/sub/c.hpp" "#pragma once\n#include \"missing.hpp\"\n#include <also_missing>\n")
fingerprint("${WORK}/t1/inc/region.hpp" "${WORK}/t1/inc" v3 rc text)
check("NOT rc EQUAL 0" "vector 3: an unresolved include did not fail")
check("text MATCHES \"unresolved include .missing.hpp\"" "vector 3: the error does not name the include: ${text}")
check("v3 STREQUAL \"\"" "vector 3: a value was printed despite the error")
check("NOT text MATCHES \"also_missing\"" "vector 3: an angle-bracket include was reported")

# 4. A cycle terminates.
put("${WORK}/cyc/inc/x.hpp" "#pragma once\n#include \"y.hpp\"\n")
put("${WORK}/cyc/inc/y.hpp" "#pragma once\n#include \"z.hpp\"\n")
put("${WORK}/cyc/inc/z.hpp" "#pragma once\n#include \"x.hpp\"\n#include \"x.hpp\"\n")
execute_process(COMMAND "${CMAKE_EXE}" "-DKB_ROOT=${KB_ROOT}" "-DROOT=${WORK}/cyc/inc/x.hpp" "-DDIRS=${WORK}/cyc/inc"
  -P "${CLI}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
check("rc EQUAL 0" "vector 4: a cycle did not finish cleanly (rc ${rc}): ${out}${err}")
check("\"${out}${err}\" MATCHES \"FINGERPRINT 0x[0-9A-F]+U\"" "vector 4: no value for a cycle")

# 5. Include directories: the HAL's and kb-core's; the including file's own directory wins.
put("${WORK}/hal/inc/hal_region.hpp" "#pragma once\n#include \"kb/runtime/thing.hpp\"\n#include \"hal_part.hpp\"\n")
put("${WORK}/hal/inc/hal_part.hpp" "#pragma once\n")
put("${WORK}/core/inc/kb/runtime/thing.hpp" "#pragma once\n#include \"kb/runtime/other.hpp\"\n")
put("${WORK}/core/inc/kb/runtime/other.hpp" "#pragma once\n")
fingerprint("${WORK}/hal/inc/hal_region.hpp" "${WORK}/hal/inc;${WORK}/core/inc" v5 rc text)
check("rc EQUAL 0" "vector 5: resolving against two include directories failed: ${text}")
fingerprint("${WORK}/hal/inc/hal_region.hpp" "${WORK}/hal/inc" v5x rc text)
check("NOT rc EQUAL 0" "vector 5: kb-core's directory missing did not fail")
put("${WORK}/core/inc/kb/runtime/other.hpp" "#pragma once\nstruct Other {};\n")
fingerprint("${WORK}/hal/inc/hal_region.hpp" "${WORK}/hal/inc;${WORK}/core/inc" v5b rc text)
check("NOT v5 STREQUAL v5b" "vector 5: an edit in kb-core's closure did not change the value")
# ROOT given relative to an include directory.
fingerprint("hal_region.hpp" "${WORK}/hal/inc;${WORK}/core/inc" v5c rc text)
check("v5c STREQUAL v5b" "vector 5: ROOT found through an include directory gave ${v5c}, not ${v5b}")

# 6. The target function, in a real configure.
put("${WORK}/proj/CMakeLists.txt" "cmake_minimum_required(VERSION 3.25)\nproject(fp LANGUAGES NONE)\ninclude(\"${KB_ROOT}/cmake/kb_layout_fingerprint.cmake\")\nadd_library(hal INTERFACE)\ntarget_include_directories(hal INTERFACE \"${WORK}/hal/inc\")\nadd_library(core INTERFACE)\ntarget_include_directories(core INTERFACE \"$<BUILD_INTERFACE:${WORK}/core/inc>\" \"$<INSTALL_INTERFACE:include>\")\ntarget_link_libraries(hal INTERFACE core)\nkb_layout_fingerprint(TARGET hal ROOT hal_region.hpp)\nget_target_property(value hal KB_LAYOUT_FINGERPRINT)\nmessage(STATUS \"value=\${value}\")\n")
foreach(run IN ITEMS 1 2)
  execute_process(COMMAND "${CMAKE_EXE}" -S "${WORK}/proj" -B "${WORK}/proj_build" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  check("rc EQUAL 0" "vector 6: configure ${run} failed: ${out}${err}")
  check("out MATCHES \"value=${v5b}\"" "vector 6: the target function gave a different value than the script: ${out}")
endforeach()
file(READ "${WORK}/proj_build/kb_layout_fingerprint_hal/kb_layout_fingerprint.hpp" header)
check("header MATCHES \"kLayoutFingerprint = ${v5b};\"" "vector 6: the generated header lacks the constant: ${header}")
check("header MATCHES \"namespace kb::generated\"" "vector 6: the generated header lacks its namespace")
# An edit in the closure changes the generated constant at the next configure.
put("${WORK}/hal/inc/hal_part.hpp" "#pragma once\nstruct Part {};\n")
execute_process(COMMAND "${CMAKE_EXE}" -S "${WORK}/proj" -B "${WORK}/proj_build" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
check("rc EQUAL 0" "vector 6: reconfigure failed: ${out}${err}")
check("NOT out MATCHES \"value=${v5b}\"" "vector 6: an edit did not change the constant: ${out}")

message(STATUS "kb_layout_fingerprint: all vectors passed")
