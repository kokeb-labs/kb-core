// A T without padding but not a whole number of words (here 3 bytes) would leave padding before the
// quality word of a ReadingCell<T>: it does not compile. The fix is a reserved field up to a word.
//
// EXPECT: ReadingCellValue
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstdint>

#include "kb/runtime/reading_cell.hpp"

struct Three {
  std::array<uint8_t, 3U> b;
};

kb::runtime::ReadingCell<Three> g_cell{};
