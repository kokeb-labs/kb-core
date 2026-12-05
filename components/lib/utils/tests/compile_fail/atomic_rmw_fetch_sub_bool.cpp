// FetchSub refuses bool (no arithmetic on a flag).
// EXPECT: (constraints not satisfied|constraint|no matching)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
// The masked body: std::atomic<bool> has no fetch_add, so only the constraint refuses it.
#define KB_UTILS_ATOMIC_RMW_MASKED 1
#include <atomic>
#include <cstdint>

#include "kb/utils/atomic_rmw.hpp"

bool Use(std::atomic<bool>& a) {
  return kb::utils::FetchSub(a, true, std::memory_order_relaxed);
}
