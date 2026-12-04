// A driver function that is not noexcept is not a DriverFn: WithDriver refuses it (ADR-0037 H1).
// Kept here, not as a static_assert in test_hold.cpp: a front end that treats every function as
// noexcept under -fno-exceptions (the MISRA scan's) would accept it.
// EXPECT: (static assertion failed|static_assert)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/handlers/common/driver_result.hpp"

struct Driver {};

void Use() {
  auto throwing = [](Driver& /*driver*/) { return kb::Result<void>::Success(); };
  static_assert(kb::handlers::DriverFn<decltype(throwing), Driver>);
}
