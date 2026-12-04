// A cell value has no padding byte (kb::utils::PaddingFree): turning an indeterminate padding byte
// into a word is undefined behaviour, and a cell two images share needs an explicit layout. The
// fix is an explicit reserved field where the padding was.
//
// EXPECT: PaddingFree
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"

struct Padded {
  float volts;
  uint8_t state; // three padding bytes follow
  uint32_t count;
};

kb::runtime::SnapshotCell<Padded> g_cell{};
