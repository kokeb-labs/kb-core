// An object bound behind 0x2000 must be readable and writable: a type with only Read is refused where the binding is
// made, not when the first SDO write arrives (ADR-0038 point 5).
//
// EXPECT: (constraints not satisfied|no matching|OdU32Object)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/canopen/od_binding.hpp"

namespace {
struct ReadOnly {
  kb::canopen::OdAccess Read(uint32_t& value) noexcept {
    value = 1U;
    return kb::canopen::OdAccess::Ok;
  }
};
} // namespace

void Bind() {
  ReadOnly object;
  const kb::canopen::OdU32Ref ref{object};
  static_cast<void>(ref);
}
