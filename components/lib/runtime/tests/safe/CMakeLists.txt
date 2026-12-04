# Safe-stop tests (ADR-0037 point 6): stop lines and CutAll (stage 1), the safe worker (stage 2:
# M4, M5) and the B1 order of a composed owner step; test_safe_threads.cpp runs a requester, an
# owner context and the safety context on std::thread.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
kb_runtime_add_unit_test(kb_runtime_safe_tests SOURCES test_safe_worker.cpp)
kb_runtime_add_threads_test(kb_runtime_safe_threads SOURCES test_safe_threads.cpp)
