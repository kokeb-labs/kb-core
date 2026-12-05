// FetchAnd refuses a signed type (bit operations are unsigned only).
// EXPECT: (constraints not satisfied|constraint|no matching)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <atomic>
#include <cstdint>

#include "kb/utils/atomic_rmw.hpp"

int32_t Use(std::atomic<int32_t>& a) {
  return kb::utils::FetchAnd(a, 1, std::memory_order_relaxed);
}
