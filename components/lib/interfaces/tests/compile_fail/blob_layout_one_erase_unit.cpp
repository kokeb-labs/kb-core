// A blob layout whose two copies share one erase unit is refused: erasing one
// copy to write the next record would wipe the other, and a power cut would
// then leave nothing (ADR-0042). Here both 128-byte copies of key 1 sit in one
// 256-byte erase unit.
//
// EXPECT: (static assertion failed|static_assert|constraints not satisfied)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstdint>
#include <span>

#include "kb/interfaces/two_copy_blob_store.hpp"

namespace {
constexpr uint32_t kProgramUnit = 8U;
constexpr uint32_t kEraseUnit = 256U;
constexpr std::array<kb::iface::BlobSlot, 1U> kLayout{
    {{.key = 1U, .copy_a = 0U, .copy_b = 128U, .copy_bytes = 128U}}};
} // namespace

static_assert(kb::iface::BlobLayoutValid(kLayout, kProgramUnit, kEraseUnit),
              "must fail: both copies are in one erase unit");
