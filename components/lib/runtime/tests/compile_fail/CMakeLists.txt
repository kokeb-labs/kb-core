# Compile-time rules of kb::runtime that must not compile (ADR-0037).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_add_compile_fail_tests(runtime "${CMAKE_CURRENT_SOURCE_DIR}"
  SOURCES cut_all_bus_line.cpp ring_not_power_of_two.cpp safe_trip_out_of_range.cpp
          table_dep_not_earlier.cpp table_dep_other_domain.cpp table_fatal_on_non_fatal.cpp
          table_out_of_order.cpp table_safety_owns_bus_part.cpp runner_no_period.cpp
          safe_state_no_target.cpp cell_value_padded.cpp operator_release_restart_only.cpp
          safe_worker_too_many_targets.cpp hub_too_many_contexts.cpp
          table_fatal_feature.cpp table_plant_on_feature.cpp
          reading_cell_padded.cpp reading_cell_odd_size.cpp
  LIBS kb_runtime_api kb_interfaces_host)
