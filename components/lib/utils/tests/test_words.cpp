// Tests of the word packing (words.hpp): bytes in host order, least significant byte first in a
// word, the tail of the last word zero, and the padding check.
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

#include "kb/utils/words.hpp"
#include "kb_test.hpp"

namespace u = kb::utils;

namespace {

template <std::size_t N>
struct Bytes {
  std::array<uint8_t, N> b{};
};

struct Reading {
  float volts{0.0F};
  uint8_t state{0U};
  std::array<uint8_t, 3U> reserved{};
  double flow{0.0};
};

// Every byte of N comes back, the words hold them least significant first, the tail is zero.
template <std::size_t N>
bool RoundTrip() noexcept {
  Bytes<N> v{};
  for (std::size_t i = 0U; i < N; ++i) {
    v.b[i] = static_cast<uint8_t>(0x11U + (static_cast<uint32_t>(i) * 0x23U));
  }
  const u::Words<Bytes<N>> w = u::ToWords(v);
  const Bytes<N> back = u::FromWords<Bytes<N>>(w);
  bool ok = (w.size() == ((N + 3U) / 4U));
  for (std::size_t i = 0U; i < (4U * w.size()); ++i) {
    const auto byte = static_cast<uint8_t>((w[i / 4U] >> (8U * (i % 4U))) & 0xFFU);
    const uint8_t expect = (i < N) ? v.b[i] : 0U;
    ok = ok && (byte == expect);
  }
  return ok && (back.b == v.b);
}

} // namespace

static_assert(u::kWordsOf<uint8_t> == 1U && u::kWordsOf<uint32_t> == 1U &&
              u::kWordsOf<Bytes<5>> == 2U && u::kWordsOf<double> == 2U);
static_assert(u::PaddingFree<uint32_t> && u::PaddingFree<float> && u::PaddingFree<Bytes<3>> &&
                  u::PaddingFree<Reading>,
              "plain values, floats and explicit reserved bytes are padding-free");
static_assert(u::ToWords(uint32_t{0x01020304U})[0] == 0x01020304U, "one word, host order");
static_assert(u::FromWords<uint16_t>(u::Words<uint16_t>{0xBEEFU}) == 0xBEEFU);

KB_TEST("words: every width round-trips, least significant byte first, the tail zero") {
  KB_CHECK(RoundTrip<1>());
  KB_CHECK(RoundTrip<2>());
  KB_CHECK(RoundTrip<3>());
  KB_CHECK(RoundTrip<4>());
  KB_CHECK(RoundTrip<5>());
  KB_CHECK(RoundTrip<7>());
  KB_CHECK(RoundTrip<8>());
  KB_CHECK(RoundTrip<9>());
  KB_CHECK(RoundTrip<13>());
}

KB_TEST("words: floats keep their bits, a negative zero included") {
  const Reading in{-0.0F, 0x5AU, {0x01U, 0x02U, 0x03U}, -1234.5678};
  const Reading out = u::FromWords<Reading>(u::ToWords(in));
  KB_CHECK(std::signbit(out.volts) && (out.volts == 0.0F));
  KB_CHECK_EQ(out.state, 0x5AU);
  KB_CHECK(out.reserved == in.reserved); // reserved bytes are fields: they travel too
  KB_CHECK(out.flow == -1234.5678);
  KB_CHECK_EQ(u::ToWords(1.0F)[0], std::bit_cast<uint32_t>(1.0F));
}
