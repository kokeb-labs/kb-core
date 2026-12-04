# Ring tests (ADR-0037 points 5 and 6): request rings, SafeLine and Authority; test_ring_threads.cpp runs the
# producer, the owner and the requesters on std::thread.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_runtime_add_unit_test(kb_runtime_rings_tests SOURCES test_request_ring.cpp test_safe_line.cpp)
kb_runtime_add_threads_test(kb_runtime_rings_threads SOURCES test_ring_threads.cpp)
