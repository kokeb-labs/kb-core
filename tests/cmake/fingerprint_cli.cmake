# Runs kb_layout_fingerprint_compute for the test driver: cmake -DKB_ROOT=<kb-core> -DROOT=<header> -DDIRS=<a;b> -P this
# Prints "FINGERPRINT <value>" and the closure files; an unresolved include is the module's configure error.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
cmake_minimum_required(VERSION 3.25)
include("${KB_ROOT}/cmake/kb_layout_fingerprint.cmake")
kb_layout_fingerprint_compute(ROOT "${ROOT}" INCLUDE_DIRS ${DIRS} OUT_VALUE value OUT_FILES files)
message("FINGERPRINT ${value}")
foreach(f IN LISTS files)
  message("FILE ${f}")
endforeach()
