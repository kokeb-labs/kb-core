// kb::handlers::Seqlock<T> with one context: publish and read back values of every size modulo the
// 4-byte word, the publish count, and the Snapshot and Stamped defaults. Torn reads against a
// concurrent writer are in test_threads.cpp.
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/handlers/common/seqlock.hpp"
#include "kb/utils/words.hpp"
#include "kb_test.hpp"

using kb::Status;
using kb::handlers::Seqlock;
namespace h = kb::handlers;

// The clean-copy rule, at the edges a race can only reach by chance: a copy is whole only when no
// write was in progress at its start (even count) and none began or ended during it (same count).
static_assert(Seqlock<uint32_t>::Clean(0U, 0U));
static_assert(Seqlock<uint32_t>::Clean(4U, 4U));
static_assert(!Seqlock<uint32_t>::Clean(3U, 3U), "a read during a write is rejected");
static_assert(!Seqlock<uint32_t>::Clean(2U, 4U), "a read overlapped by a write is rejected");
static_assert(!Seqlock<uint32_t>::Clean(2U, 3U), "a write that began during the copy is rejected");

namespace {

template <std::size_t N>
struct Bytes {
  std::array<uint8_t, N> b{};
};

// Publishes three patterns into a Seqlock<Bytes<N>> and reads each back exactly.
template <std::size_t N>
bool RoundTrip() noexcept {
  Seqlock<Bytes<N>> cell{};
  bool ok = cell.Publishes() == 0U;
  const kb::Result<Bytes<N>> initial = cell.Read();
  ok = ok && initial.IsOk();
  for (std::size_t i = 0U; i < N; ++i) {
    ok = ok && (initial.Value().b[i] == 0U);
  }
  for (uint32_t round = 1U; round <= 3U; ++round) {
    Bytes<N> v{};
    for (std::size_t i = 0U; i < N; ++i) {
      v.b[i] = static_cast<uint8_t>((round * 37U) + (static_cast<uint32_t>(i) * 11U) + 1U);
    }
    cell.Publish(v);
    Bytes<N> out{};
    uint32_t publishes = 0U;
    ok = ok && cell.TryRead(out, publishes) && (publishes == round) && (cell.Publishes() == round);
    const kb::Result<Bytes<N>> read = cell.Read();
    ok = ok && read.IsOk();
    for (std::size_t i = 0U; i < N; ++i) {
      ok = ok && (out.b[i] == v.b[i]) && (read.Value().b[i] == v.b[i]);
    }
  }
  return ok;
}

struct Mixed {
  uint64_t big{0U};
  uint16_t half{0U};
  uint8_t small{0U};
  bool flag{false};
  int32_t sign{0};
};

} // namespace

KB_TEST("seqlock: values of 1 to 13 bytes survive the word packing") {
  KB_CHECK(RoundTrip<1>());
  KB_CHECK(RoundTrip<2>());
  KB_CHECK(RoundTrip<3>());
  KB_CHECK(RoundTrip<4>());
  KB_CHECK(RoundTrip<5>());
  KB_CHECK(RoundTrip<6>());
  KB_CHECK(RoundTrip<7>());
  KB_CHECK(RoundTrip<8>());
  KB_CHECK(RoundTrip<13>());
}

KB_TEST("seqlock: a struct with mixed fields and signs reads back field by field") {
  Seqlock<Mixed> cell{};
  Mixed v{};
  v.big = 0x0123456789ABCDEFULL;
  v.half = 0xBEEFU;
  v.small = 0x7FU;
  v.flag = true;
  v.sign = -123456;
  cell.Publish(v);
  const kb::Result<Mixed> r = cell.Read();
  KB_REQUIRE(r.IsOk());
  KB_CHECK_EQ(r.Value().big, 0x0123456789ABCDEFULL);
  KB_CHECK_EQ(r.Value().half, 0xBEEFU);
  KB_CHECK_EQ(r.Value().small, 0x7FU);
  KB_CHECK(r.Value().flag);
  KB_CHECK_EQ(r.Value().sign, -123456);
}

KB_TEST("seqlock: the publish count grows by one per publish") {
  Seqlock<uint32_t> cell{};
  for (uint32_t i = 0U; i < 50U; ++i) {
    cell.Publish(i * 3U);
    KB_CHECK_EQ(cell.Publishes(), i + 1U);
    uint32_t out = 0U;
    uint32_t publishes = 0U;
    KB_REQUIRE(cell.TryRead(out, publishes));
    KB_CHECK_EQ(out, i * 3U);
    KB_CHECK_EQ(publishes, i + 1U);
  }
}

// A driver-style value with padding: three bytes after `flags`, four after `count`.
struct Padded {
  uint8_t flags{0U};
  uint32_t count{0U};
  double level{0.0};
  uint16_t code{0U};
};

KB_TEST("seqlock: a padded value travels as bytes, a padding-free one as words; both read back") {
  // That a padded value takes the byte path is the compile-fail test seqlock_padded_packed.cpp: an
  // analysis front end that does not reject reading a padding byte in a constant would accept it.
  static_assert(h::Seqlock<Mixed>::kPacked && h::Seqlock<uint32_t>::kPacked, "no padding: words");
  static_assert(h::Seqlock<h::Stamped<uint32_t>>::kPacked, "a stamped word is padding-free");
  h::Seqlock<Padded> cell{};
  for (uint32_t round = 1U; round <= 3U; ++round) {
    const Padded in{static_cast<uint8_t>(0xA0U + round), 0x01020304U * round,
                    -1.5 * static_cast<double>(round), static_cast<uint16_t>(0xBEE0U + round)};
    cell.Publish(in);
    const kb::Result<Padded> r = cell.Read();
    KB_REQUIRE(r.IsOk());
    KB_CHECK_EQ(r.Value().flags, in.flags);
    KB_CHECK_EQ(r.Value().count, in.count);
    KB_CHECK(r.Value().level == in.level);
    KB_CHECK_EQ(r.Value().code, in.code);
    KB_CHECK_EQ(cell.Publishes(), round);
  }
}

KB_TEST("seqlock: Snapshot and Stamped start empty") {
  const h::Snapshot<uint16_t> snap{};
  KB_CHECK_EQ(snap.value, 0U);
  KB_CHECK_EQ(snap.sequence, 0U);
  KB_CHECK_EQ(snap.age_us, 0U);
  const h::Stamped<uint32_t> stamped{};
  KB_CHECK(stamped.AtUs() == 0U);
  KB_CHECK_EQ(stamped.value, 0U);
  const auto made = h::Stamped<uint32_t>::Make(0xA5U, 0x0000000123456789ULL);
  KB_CHECK_EQ(made.at_lo, 0x23456789U); // the instant splits into two words and joins back
  KB_CHECK_EQ(made.at_hi, 0x1U);
  KB_CHECK(made.AtUs() == 0x0000000123456789ULL);
  KB_CHECK_EQ(made.value, 0xA5U);
  static_assert(
      kb::utils::PaddingFree<h::Stamped<uint32_t>> && kb::utils::PaddingFree<h::Stamped<double>>,
      "a stamp adds no padding to a padding-free value of four-byte multiples");
  static_assert(h::SnapshotValue<Mixed>);
  static_assert(sizeof(h::ObjectBytes<Mixed>) == sizeof(Mixed));
  KB_CHECK_EQ(h::kReadAttempts, 4U);
}
