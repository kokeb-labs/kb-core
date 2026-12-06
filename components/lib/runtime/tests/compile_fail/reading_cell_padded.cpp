// A ReadingCell<T> carries T and four words; T has no padding (kb::utils::PaddingFree, the
// CellValue rule) and a whole number of words, so the cell adds none. A padded T does not compile;
// the fix is an explicit reserved field where the padding was.
//
// EXPECT: ReadingCellValue
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/runtime/reading_cell.hpp"

struct Padded {
  float volts;
  uint8_t state; // three padding bytes follow
  uint32_t count;
};

kb::runtime::ReadingCell<Padded> g_cell{};
