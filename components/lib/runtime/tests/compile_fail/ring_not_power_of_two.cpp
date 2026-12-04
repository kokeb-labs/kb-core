// A request ring's slot count is a power of two, so ids map to slots across the 2^32 wrap.
//
// EXPECT: power of two
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/runtime/request_ring.hpp"

struct Cmd {
  uint32_t op;
};

kb::runtime::RingCell<Cmd, Cmd, 3U> g_ring{};
