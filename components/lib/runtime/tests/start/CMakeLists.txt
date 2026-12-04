# Start tests (ADR-0037 point 4): the part table and its rules, the start runner (B3) and the
# presence hub (roots, silence, Missing, M3 combination, M10 second table).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_runtime_add_unit_test(kb_runtime_start_tests SOURCES test_start_runner.cpp test_presence_hub.cpp
                         test_part_table.cpp)
