# Channel tests (ADR-0037 point 5): snapshot cells, the snapshot reader and the region header;
# test_channel_threads.cpp races a writer against readers with std::thread.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_runtime_add_unit_test(kb_runtime_channels_tests SOURCES test_snapshot_cell.cpp test_command_cell.cpp test_reading_cell.cpp)
kb_runtime_add_threads_test(kb_runtime_channels_threads SOURCES test_channel_threads.cpp)
