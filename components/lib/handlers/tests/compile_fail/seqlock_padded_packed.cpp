// A value with padding is not PaddingFree, so a Seqlock moves it as bytes, never as words: a padding
// byte is indeterminate and may be copied only as a std::byte (ADR-0037). Kept here, not as a
// static_assert in test_seqlock.cpp: the standard makes reading a padding byte in a constant
// evaluation fail, which GCC and Clang enforce and the MISRA scan's front end does not.
// EXPECT: (static assertion failed|static_assert)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/handlers/common/seqlock.hpp"

struct Padded {
  uint8_t flags{0U};
  uint32_t count{0U};
};

static_assert(kb::handlers::Seqlock<Padded>::kPacked || kb::utils::PaddingFree<Padded>);
