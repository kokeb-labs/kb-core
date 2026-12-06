// kb::runtime::ReadingCell<T> (ADR-0041 point 3, G3): every row of the quality table (the reader's
// freshness verdict merged with the producer's reason), the 64-bit time split and joined, the
// producer's sample identity never re-stamped, a corrupt quality word, the plain-data rules of the
// cell, and a round trip through a SnapshotCell and a SnapshotReader. The expected qualities are
// written out as a table here, not computed by the rule, so a swapped branch cannot agree with it.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "kb/runtime/reading_cell.hpp"
#include "kb/runtime/snapshot_cell.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;
using kb::Quality;

namespace {

struct Pressure {
  float kpa{0.0F};
  uint32_t status{0U};
};

using Cell = rt::ReadingCell<Pressure>;

struct Three {
  std::array<uint8_t, 3U> b{};
};
struct Twelve {
  std::array<uint32_t, 3U> w{};
};

// The members give each type its size; reading them here is what shows that to the checker.
static_assert(sizeof(Three{}.b) == 3U && sizeof(Twelve{}.w) == 12U, "the sizes the tests rely on");

static_assert(rt::CellValue<Cell> && rt::CellValue<rt::ReadingCell<Twelve>>,
              "a ReadingCell is itself a cell value");
static_assert(sizeof(Cell) == (sizeof(Pressure) + 16U), "16 bytes over sizeof(T), no padding");
static_assert(std::is_trivially_copyable_v<Cell> && std::is_standard_layout_v<Cell>);
static_assert(rt::ReadingCellValue<Pressure> && rt::ReadingCellValue<uint64_t>);
static_assert(!rt::ReadingCellValue<Three>, "3 bytes: a word of padding would follow it");
static_assert(!rt::ReadingCellValue<uint8_t>);

constexpr std::array<Quality, 6U> kAll{Quality::NotYet, Quality::Ok,         Quality::Stale,
                                       Quality::Failed, Quality::OutOfRange, Quality::NotFitted};

kb::Reading<Pressure> Producer(Quality q, uint32_t seq, uint64_t at_us) noexcept {
  kb::Reading<Pressure> r{};
  r.value = Pressure{101.3F, 7U};
  r.quality = q;
  r.sample_seq = seq;
  r.sampled_at_us = at_us;
  return r;
}

// What a reader's SnapshotReader gives: the cell in the value, the reader's verdict in the quality.
kb::Reading<Cell> Seen(Quality reader, const Cell& cell) noexcept {
  kb::Reading<Cell> s{};
  s.value = cell;
  s.quality = reader;
  s.sample_seq = 9U;       // the reader's publish count: not the producer's
  s.sampled_at_us = 5555U; // the reader's clock: not the producer's
  return s;
}

Quality Merged(Quality reader, Quality producer) noexcept {
  return rt::FromCell(Seen(reader, rt::ToCell(Producer(producer, 3U, 100U)))).quality;
}

Quality MergedWord(Quality reader, uint32_t word) noexcept {
  Cell cell = rt::ToCell(Producer(Quality::Ok, 3U, 100U));
  cell.quality = word;
  return rt::FromCell(Seen(reader, cell)).quality;
}

constexpr rt::FreshnessPolicy kPolicy{100U, 1000U};

} // namespace

KB_TEST("reading cell: ToCell copies every field; FromCell gives them back") {
  const kb::Reading<Pressure> in = Producer(Quality::Ok, 42U, 0x0000000123456789ULL);
  const Cell cell = rt::ToCell(in);
  KB_CHECK(cell.value.kpa == 101.3F);
  KB_CHECK_EQ(cell.value.status, 7U);
  KB_CHECK_EQ(cell.quality, 1U);
  KB_CHECK_EQ(cell.sample_seq, 42U);
  KB_CHECK_EQ(cell.at_lo, 0x23456789U);
  KB_CHECK_EQ(cell.at_hi, 0x1U);
  const kb::Reading<Pressure> out = rt::FromCell(Seen(Quality::Ok, cell));
  KB_CHECK(out.value.kpa == 101.3F);
  KB_CHECK_EQ(out.value.status, 7U);
  KB_CHECK(out.quality == Quality::Ok);
  KB_CHECK_EQ(out.sample_seq, 42U);
  KB_CHECK_EQ(out.sampled_at_us, 0x0000000123456789ULL);
}

KB_TEST("reading cell: a 64-bit time is split into two words and joined, at the edges too") {
  constexpr std::array<uint64_t, 6U> kTimes{
      0ULL, 1ULL, 0xFFFFFFFFULL, 0x100000000ULL, 0xFFFFFFFF00000000ULL, 0xFFFFFFFFFFFFFFFFULL};
  for (const uint64_t at : kTimes) {
    const Cell cell = rt::ToCell(Producer(Quality::Ok, 1U, at));
    KB_CHECK_EQ(cell.at_lo, static_cast<uint32_t>(at & 0xFFFFFFFFULL));
    KB_CHECK_EQ(cell.at_hi, static_cast<uint32_t>(at >> 32U));
    KB_CHECK_EQ(rt::FromCell(Seen(Quality::Ok, cell)).sampled_at_us, at);
  }
  // Only the high word set, and only the low word set: neither is lost or moved.
  Cell cell = rt::ToCell(Producer(Quality::Ok, 1U, 0U));
  cell.at_hi = 0xA5A5A5A5U;
  KB_CHECK_EQ(rt::FromCell(Seen(Quality::Ok, cell)).sampled_at_us, 0xA5A5A5A500000000ULL);
  cell.at_hi = 0U;
  cell.at_lo = 0xA5A5A5A5U;
  KB_CHECK_EQ(rt::FromCell(Seen(Quality::Ok, cell)).sampled_at_us, 0xA5A5A5A5ULL);
}

KB_TEST("reading cell: sample_seq and sampled_at_us are the producer's, never the reader's") {
  const Cell cell = rt::ToCell(Producer(Quality::Ok, 77U, 123456U));
  const kb::Reading<Pressure> out = rt::FromCell(Seen(Quality::Ok, cell)); // reader: seq 9, at 5555
  KB_CHECK_EQ(out.sample_seq, 77U);
  KB_CHECK_EQ(out.sampled_at_us, 123456U);
}

KB_TEST("reading cell table: a reader that says NotYet or Failed wins over any producer quality") {
  for (const Quality producer : kAll) {
    KB_CHECK(Merged(Quality::NotYet, producer) == Quality::NotYet);
    KB_CHECK(Merged(Quality::Failed, producer) == Quality::Failed);
  }
}

KB_TEST("reading cell table: a Stale reader with an Ok producer reads Stale") {
  KB_CHECK(Merged(Quality::Stale, Quality::Ok) == Quality::Stale);
}

KB_TEST("reading cell table: a Stale or Ok reader takes the producer's reason when it is not Ok") {
  // Expected, written out: producer NotYet, Stale, Failed, OutOfRange, NotFitted (never Ok here).
  constexpr std::array<Quality, 5U> kReasons{Quality::NotYet, Quality::Stale, Quality::Failed,
                                             Quality::OutOfRange, Quality::NotFitted};
  KB_CHECK(Merged(Quality::Stale, Quality::NotYet) == Quality::NotYet);
  KB_CHECK(Merged(Quality::Stale, Quality::Stale) == Quality::Stale);
  KB_CHECK(Merged(Quality::Stale, Quality::Failed) == Quality::Failed);
  KB_CHECK(Merged(Quality::Stale, Quality::OutOfRange) == Quality::OutOfRange);
  KB_CHECK(Merged(Quality::Stale, Quality::NotFitted) == Quality::NotFitted);
  KB_CHECK(Merged(Quality::Ok, Quality::NotYet) == Quality::NotYet);
  KB_CHECK(Merged(Quality::Ok, Quality::Stale) == Quality::Stale);
  KB_CHECK(Merged(Quality::Ok, Quality::Failed) == Quality::Failed);
  KB_CHECK(Merged(Quality::Ok, Quality::OutOfRange) == Quality::OutOfRange);
  KB_CHECK(Merged(Quality::Ok, Quality::NotFitted) == Quality::NotFitted);
  for (const Quality reason : kReasons) { // and as a loop, in case a row is missed above
    KB_CHECK(Merged(Quality::Ok, reason) == reason);
    KB_CHECK(Merged(Quality::Stale, reason) == reason);
  }
}

KB_TEST("reading cell table: an Ok reader with an Ok producer reads Ok") {
  KB_CHECK(Merged(Quality::Ok, Quality::Ok) == Quality::Ok);
}

KB_TEST("reading cell table: a quality word outside kb::Quality reads Failed, for every reader") {
  constexpr std::array<uint32_t, 5U> kBad{6U, 7U, 255U, 256U,
                                          0xFFFFFFFFU}; // 256: not 0 (NotYet) by truncation
  for (const uint32_t word : kBad) {
    for (const Quality reader : kAll) {
      KB_CHECK(MergedWord(reader, word) == Quality::Failed);
    }
  }
  // The last valid word still reads as itself; 6 is the first corrupt one.
  KB_CHECK(MergedWord(Quality::Ok, 5U) == Quality::NotFitted);
  KB_CHECK(MergedWord(Quality::Ok, 6U) == Quality::Failed);
}

KB_TEST("reading cell: a round trip through a SnapshotCell and a SnapshotReader") {
  rt::SnapshotCell<Cell> cell{};
  rt::SnapshotReader<Cell> in{cell};
  // Nothing published: NotYet, whatever the (zero) cell says.
  KB_CHECK(rt::FromCell(in.Read(kb::Instant{1U}, kPolicy)).quality == Quality::NotYet);

  cell.Publish(rt::ToCell(Producer(Quality::Ok, 10U, 0x100000010ULL)));
  // The first copy reads Stale until a second publish shows the writer alive (the reader's rule).
  kb::Reading<Pressure> r = rt::FromCell(in.Read(kb::Instant{10U}, kPolicy));
  KB_CHECK(r.quality == Quality::Stale);
  KB_CHECK_EQ(r.sample_seq, 10U);
  KB_CHECK_EQ(r.sampled_at_us, 0x100000010ULL);
  KB_CHECK(r.value.kpa == 101.3F);

  cell.Publish(rt::ToCell(Producer(Quality::Ok, 11U, 0x100000020ULL)));
  r = rt::FromCell(in.Read(kb::Instant{20U}, kPolicy));
  KB_CHECK(r.quality == Quality::Ok);
  KB_CHECK_EQ(r.sample_seq, 11U);
  KB_CHECK_EQ(r.sampled_at_us, 0x100000020ULL); // not the reader's 20

  // The producer's reason crosses: a sample that was out of range.
  cell.Publish(rt::ToCell(Producer(Quality::OutOfRange, 12U, 0x100000030ULL)));
  r = rt::FromCell(in.Read(kb::Instant{30U}, kPolicy));
  KB_CHECK(r.quality == Quality::OutOfRange);
  KB_CHECK_EQ(r.sample_seq, 12U);

  // A silent producer: the reader's age says Stale, then Failed, and the producer's identity stays.
  cell.Publish(rt::ToCell(Producer(Quality::Ok, 13U, 0x100000040ULL)));
  KB_CHECK(rt::FromCell(in.Read(kb::Instant{40U}, kPolicy)).quality == Quality::Ok);
  r = rt::FromCell(in.Read(kb::Instant{40U + 100U}, kPolicy));
  KB_CHECK(r.quality == Quality::Stale);
  KB_CHECK_EQ(r.sample_seq, 13U);
  r = rt::FromCell(in.Read(kb::Instant{40U + 1000U}, kPolicy));
  KB_CHECK(r.quality == Quality::Failed);
  KB_CHECK_EQ(r.sampled_at_us, 0x100000040ULL);
}
