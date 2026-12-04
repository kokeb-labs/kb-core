// kb::runtime snapshot cells and the region header in one context: wrap-safe sequence arithmetic,
// the word copy of every size, the plain-data rules of a cell (M9), publish and read, 64-bit values
// as two words under one sequence, a writer restarted in the middle of a write, the publish count
// across its wrap, the reader's quality by the age of the copy it returns on its own clock (M8,
// review 2 M1 and m3), and the M7 regression (a reader never writes the cell, never invents a
// sequence, and keeps its last good copy while the writer is torn).
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "kb/runtime/region.hpp"
#include "kb/runtime/snapshot_cell.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

template <std::size_t N>
struct Bytes {
  std::array<uint8_t, N> b{};
};

struct Obs {
  uint64_t counter{0U};
  uint32_t applied_seq{0U};
  int16_t current_ma{0};
  bool energised{false};
  // cppcheck-suppress unusedStructMember ; copied through the cell as words, never named
  uint8_t reserved{0U}; // explicit: a cell value has no padding (kb::utils::PaddingFree)
};

static_assert(std::is_trivially_copyable_v<rt::SnapshotCell<Obs>> &&
                  std::is_standard_layout_v<rt::SnapshotCell<Obs>> &&
                  std::is_trivially_default_constructible_v<rt::SnapshotCell<Obs>>,
              "M9: a snapshot cell is plain data");
static_assert(!rt::CellValue<int*> && !rt::CellValue<void (*)()>,
              "M9: no pointer crosses a channel");
static_assert(rt::CellValue<Obs> && rt::CellValue<uint64_t>);
static_assert(!rt::CellValue<Bytes<rt::kMaxCellBytes + 1U>>, "a cell copies a small value only");
static_assert(rt::kMaxCellBytes == 1024U);
static_assert(rt::CellValue<Bytes<rt::kMaxCellBytes>>, "kMaxCellBytes itself fits");
static_assert((rt::kWordsOf<Bytes<1U>> == 1U) && (rt::kWordsOf<Bytes<4U>> == 1U) &&
              (rt::kWordsOf<Bytes<5U>> == 2U));
static_assert(sizeof(rt::SnapshotCell<Obs>) == (4U * (1U + rt::kWordsOf<Obs>)));

constexpr rt::FreshnessPolicy kPolicy{100U, 1000U};

// The value's bytes come back unchanged and the bytes past it in the last word are zero.
template <std::size_t N>
bool CopyRoundTrip() noexcept {
  bool ok = true;
  for (uint32_t round = 1U; round <= 3U; ++round) {
    Bytes<N> v{};
    for (std::size_t i = 0U; i < N; ++i) {
      v.b[i] = static_cast<uint8_t>((round * 29U) + (static_cast<uint32_t>(i) * 13U) + 1U);
    }
    const rt::Words<Bytes<N>> w = rt::ToWords(v);
    const Bytes<N> back = rt::FromWords<Bytes<N>>(w);
    const auto bytes = std::bit_cast<std::array<uint8_t, 4U * rt::kWordsOf<Bytes<N>>>>(w);
    for (std::size_t i = 0U; i < N; ++i) {
      ok = ok && (back.b[i] == v.b[i]) && (bytes[i] == v.b[i]);
    }
    for (std::size_t i = N; i < bytes.size(); ++i) {
      ok = ok && (bytes[i] == 0U);
    }
  }
  return ok;
}

Obs MakeObs(uint64_t counter, uint32_t seq) noexcept {
  Obs o{};
  o.counter = counter;
  o.applied_seq = seq;
  o.current_ma = -12;
  o.energised = true;
  return o;
}

} // namespace

KB_TEST("shared word: wrap-safe distance across 2^32; load and store") {
  KB_CHECK_EQ(rt::WrapDiff(5U, 3U), 2);
  KB_CHECK_EQ(rt::WrapDiff(3U, 5U), -2);
  KB_CHECK_EQ(rt::WrapDiff(kb_test::Rt(2U), 0xFFFFFFFEU), 4);
  rt::SharedWord w{};
  KB_CHECK_EQ(rt::Load(w, std::memory_order_relaxed), 0U);
  rt::Store(w, kb_test::Rt(0xDEADBEEFU), std::memory_order_release);
  const rt::SharedWord& cw = w;
  KB_CHECK_EQ(rt::Load(cw, std::memory_order_acquire), 0xDEADBEEFU);
}

KB_TEST("shared word: values of 1 to 13 bytes survive the word copy; the tail is zero") {
  KB_CHECK(CopyRoundTrip<1>());
  KB_CHECK(CopyRoundTrip<2>());
  KB_CHECK(CopyRoundTrip<3>());
  KB_CHECK(CopyRoundTrip<4>());
  KB_CHECK(CopyRoundTrip<5>());
  KB_CHECK(CopyRoundTrip<7>());
  KB_CHECK(CopyRoundTrip<8>());
  KB_CHECK(CopyRoundTrip<9>());
  KB_CHECK(CopyRoundTrip<13>());
}

KB_TEST("shared word: a value with floats and explicit reserved bytes survives a cell") {
  struct Mixed {
    float pressure_kpa{0.0F};
    uint8_t flags{0U};
    std::array<uint8_t, 3U> reserved{}; // where the padding would be: every byte is a field
    double flow{0.0};
  };
  static_assert(sizeof(Mixed) == (sizeof(float) + 4U + sizeof(double)), "Mixed has no padding");
  static_assert(rt::CellValue<Mixed>, "floats are fine in a cell; padding is not");
  const Mixed in{-0.0F, 0xA5U, {}, 1234.5678};
  const Mixed out = rt::FromWords<Mixed>(rt::ToWords(in));
  KB_CHECK(std::signbit(out.pressure_kpa) && (out.pressure_kpa == 0.0F));
  KB_CHECK_EQ(out.flags, 0xA5U);
  KB_CHECK(out.flow == 1234.5678);
  rt::SnapshotCell<Mixed> cell{};
  cell.Publish(in);
  const kb::Result<Mixed> r = cell.Read();
  KB_REQUIRE(r.IsOk());
  KB_CHECK(std::signbit(r.Value().pressure_kpa));
  KB_CHECK(r.Value().flow == 1234.5678);
}

KB_TEST("snapshot cell: a zeroed cell reads NotReady; a publish reads back, 64-bit included") {
  rt::SnapshotCell<Obs> cell{};
  KB_CHECK_EQ(cell.Publishes(), 0U);
  KB_CHECK(cell.Read().Error() == kb::Status::NotReady); // never a default value as data
  cell.Publish(MakeObs(0x1FFFFFFFFULL, 3U));
  KB_CHECK_EQ(cell.Publishes(), 1U);
  const kb::Result<Obs> r = cell.Read();
  KB_REQUIRE(r.IsOk());
  KB_CHECK_EQ(r.Value().counter, 0x1FFFFFFFFULL); // two words under one sequence
  KB_CHECK_EQ(r.Value().current_ma, -12);
  KB_CHECK(r.Value().energised);
}

KB_TEST("snapshot cell: a torn cell reads Busy; a writer restarted after a half write continues") {
  rt::SnapshotCell<Obs> cell{};
  rt::Store(cell.seq, 7U, std::memory_order_release); // the old writer died mid-write
  KB_CHECK(cell.Read().Error() == kb::Status::Busy);
  cell.Publish(MakeObs(42U, 0U));
  KB_CHECK_EQ(rt::Load(cell.seq, std::memory_order_acquire), 10U);
  const kb::Result<Obs> r = cell.Read();
  KB_REQUIRE(r.IsOk());
  KB_CHECK_EQ(r.Value().counter, 42U);
}

KB_TEST("reader: NotYet, then Ok, Stale and Failed by the age of the copy it returns") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  KB_CHECK(in.Read(kb::Instant{0U}, kPolicy).quality == kb::Quality::NotYet);
  cell.Publish(MakeObs(1U, 1U));
  KB_CHECK(in.Read(kb::Instant{500U}, kPolicy).quality == kb::Quality::Stale); // m3: first copy
  cell.Publish(MakeObs(2U, 2U));
  const kb::Reading<Obs>& r = in.Read(kb::Instant{1000U}, kPolicy);
  KB_CHECK(r.quality == kb::Quality::Ok);
  KB_CHECK_EQ(r.sample_seq, 2U);
  KB_CHECK_EQ(r.sampled_at_us, 1000U); // the reader's clock when it took the copy
  KB_CHECK(&in.Last() == &r);          // the reading lives in the reader
  KB_CHECK(in.Read(kb::Instant{1099U}, kPolicy).quality == kb::Quality::Ok);
  KB_CHECK(in.Read(kb::Instant{1100U}, kPolicy).quality == kb::Quality::Stale);
  KB_CHECK(in.Read(kb::Instant{1999U}, kPolicy).quality == kb::Quality::Stale);
  KB_CHECK(in.Read(kb::Instant{2000U}, kPolicy).quality == kb::Quality::Failed);
  KB_CHECK_EQ(in.Last().value.counter, 2U); // the last copy, marked
  cell.Publish(MakeObs(3U, 3U));
  KB_CHECK(in.Read(kb::Instant{2500U}, kPolicy).quality == kb::Quality::Ok);
  KB_CHECK_EQ(in.Last().sample_seq, 3U);
  KB_CHECK_EQ(in.Last().value.counter, 3U);
}

KB_TEST("reader: a policy left at its zero default trusts nothing: every copy reads Failed") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  cell.Publish(MakeObs(1U, 1U));
  static_cast<void>(in.Read(kb::Instant{0U}, rt::FreshnessPolicy{}));
  cell.Publish(MakeObs(2U, 2U));
  KB_CHECK(in.Read(kb::Instant{0U}, rt::FreshnessPolicy{}).quality == kb::Quality::Failed);
  rt::FreshnessPolicy no_stale_limit{};
  no_stale_limit.fail_after_us = 1000U; // the stale limit left at 0: every copy reads Stale
  KB_CHECK(in.Read(kb::Instant{0U}, no_stale_limit).quality == kb::Quality::Stale);
}

KB_TEST("M8: a value republished unchanged is fresh; a frozen writer ages on the reader's clock") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  cell.Publish(MakeObs(7U, 7U));
  KB_CHECK(in.Read(kb::Instant{0U}, kPolicy).quality == kb::Quality::Stale); // first copy
  // The writer keeps publishing the same value: the sequence moves, so it is fresh (age is not
  // taken from the value or from the writer's clock).
  for (uint64_t t = 50U; t < 5000U; t += 50U) {
    cell.Publish(MakeObs(7U, 7U));
    KB_CHECK(in.Read(kb::Instant{t}, kPolicy).quality == kb::Quality::Ok);
  }
  // The writer stops: only the reader's clock moves.
  KB_CHECK(in.Read(kb::Instant{5050U}, kPolicy).quality == kb::Quality::Stale);
  KB_CHECK(in.Read(kb::Instant{5950U}, kPolicy).quality == kb::Quality::Failed);
}

KB_TEST("review 2 M1: a writer that dies mid-publish leaves an old value that ages, never Ok") {
  constexpr rt::FreshnessPolicy kMs{100000U, 200000U}; // stale at 100 ms, failed at 200 ms
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  cell.Publish(MakeObs(0U, 0U));
  static_cast<void>(in.Read(kb::Instant{0U}, kMs));
  cell.Publish(MakeObs(1U, 1U));
  KB_CHECK(in.Read(kb::Instant{1U}, kMs).quality == kb::Quality::Ok);
  // At 90 ms the writer starts v2 and dies: the sequence is odd and stays odd.
  rt::Store(cell.seq, rt::Load(cell.seq, std::memory_order_relaxed) + 1U,
            std::memory_order_release);
  rt::Store(cell.words[0], 0xAAAAAAAAU, std::memory_order_relaxed);
  const kb::Reading<Obs>& at150 = in.Read(kb::Instant{150000U}, kMs);
  KB_CHECK_EQ(at150.value.counter, 1U);
  KB_CHECK(at150.quality == kb::Quality::Stale); // the copy is 150 ms old
  KB_CHECK(in.Read(kb::Instant{200001U}, kMs).quality == kb::Quality::Failed);
}

KB_TEST("review 2 M1: a cell that only ever reads torn ages, although its sequence moves") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  cell.Publish(MakeObs(0U, 0U));
  static_cast<void>(in.Read(kb::Instant{0U}, kPolicy));
  cell.Publish(MakeObs(1U, 1U));
  KB_CHECK(in.Read(kb::Instant{10U}, kPolicy).quality == kb::Quality::Ok);
  // A writer on another core is always in the middle of a write when this reader looks.
  uint32_t seq = rt::Load(cell.seq, std::memory_order_relaxed);
  for (uint64_t t = 20U; t <= 1010U; t += 10U) {
    seq += 2U;
    rt::Store(cell.seq, seq | 1U, std::memory_order_release);
    static_cast<void>(in.Read(kb::Instant{t}, kPolicy));
  }
  KB_CHECK(in.Last().quality == kb::Quality::Failed);
  KB_CHECK_EQ(in.Last().value.counter, 1U);
}

KB_TEST("review 2 m3: a reader that starts after its writer died never reads its value Ok") {
  rt::SnapshotCell<Obs> cell{};
  cell.Publish(MakeObs(4U, 4U)); // the writer published once, then stopped
  rt::SnapshotReader<Obs> late{cell};
  KB_CHECK(late.Read(kb::Instant{0U}, kPolicy).quality == kb::Quality::Stale);
  KB_CHECK(late.Read(kb::Instant{50U}, kPolicy).quality == kb::Quality::Stale);
  KB_CHECK(late.Read(kb::Instant{1000U}, kPolicy).quality == kb::Quality::Failed);
  cell.Publish(MakeObs(5U, 5U)); // a second publish: the writer is alive
  KB_CHECK(late.Read(kb::Instant{1001U}, kPolicy).quality == kb::Quality::Ok);
}

KB_TEST("review 2 m2: the publish count skips 0 at its wrap, so a value never reads NotReady") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> in{cell};
  rt::Store(cell.seq, 0xFFFFFFFCU, std::memory_order_relaxed); // 2^31 - 2 publishes so far
  cell.Publish(MakeObs(1U, 1U));
  KB_CHECK_EQ(cell.Publishes(), 0x7FFFFFFFU);
  KB_CHECK_EQ(in.Read(kb::Instant{0U}, kPolicy).sample_seq, 0x7FFFFFFFU);
  cell.Publish(MakeObs(2U, 2U));
  KB_CHECK_EQ(rt::Load(cell.seq, std::memory_order_relaxed), 2U); // never 0 again
  KB_CHECK_EQ(cell.Publishes(), 1U);
  const kb::Result<Obs> r = cell.Read();
  KB_REQUIRE(r.IsOk());
  KB_CHECK_EQ(r.Value().counter, 2U);
  const kb::Reading<Obs>& after = in.Read(kb::Instant{10U}, kPolicy);
  KB_CHECK_EQ(after.sample_seq, 1U);
  KB_CHECK(after.quality == kb::Quality::Ok);
  // A writer that died mid-write just before the wrap also continues at 1.
  rt::Store(cell.seq, 0xFFFFFFFDU, std::memory_order_relaxed);
  cell.Publish(MakeObs(3U, 3U));
  KB_CHECK_EQ(rt::Load(cell.seq, std::memory_order_relaxed), 2U);
}

KB_TEST("reader: a null cell (not reachable from this image) reads NotYet for ever") {
  rt::SnapshotReader<Obs> in{static_cast<const rt::SnapshotCell<Obs>*>(nullptr)};
  KB_CHECK(in.Read(kb::Instant{0U}, kPolicy).quality == kb::Quality::NotYet);
  KB_CHECK(in.Read(kb::Instant{1000000U}, kPolicy).quality == kb::Quality::NotYet);
}

KB_TEST("M7: a reader never writes the cell, never invents a sequence, and keeps its last copy") {
  rt::SnapshotCell<Obs> cell{};
  rt::SnapshotReader<Obs> a{cell};
  rt::SnapshotReader<Obs> b{cell};
  for (uint32_t i = 1U; i <= 5U; ++i) {
    cell.Publish(MakeObs(i, i));
    const uint32_t seq_before = rt::Load(cell.seq, std::memory_order_acquire);
    const auto words_before = rt::LoadWords(cell.words, std::memory_order_acquire);
    const kb::Reading<Obs> ra = a.Read(kb::Instant{i * 10U}, kPolicy);
    const kb::Reading<Obs> rb = b.Read(kb::Instant{i * 10U}, kPolicy);
    KB_CHECK_EQ(rt::Load(cell.seq, std::memory_order_acquire), seq_before);
    KB_CHECK(rt::LoadWords(cell.words, std::memory_order_acquire) == words_before);
    KB_CHECK_EQ(ra.sample_seq, cell.Publishes()); // exactly the writer's count, never +1
    KB_CHECK_EQ(rb.sample_seq, cell.Publishes());
    KB_CHECK_EQ(ra.value.applied_seq, i);
  }
  // The writer restarts and stops mid-write: the reader keeps its last good copy.
  rt::Store(cell.seq, rt::Load(cell.seq, std::memory_order_relaxed) + 1U,
            std::memory_order_release);
  rt::Store(cell.words[0], 0xAAAAAAAAU, std::memory_order_relaxed);
  const kb::Reading<Obs> torn = a.Read(kb::Instant{60U}, kPolicy);
  KB_CHECK_EQ(torn.value.counter, 5U); // not the torn words, not a default
  KB_CHECK_EQ(torn.sample_seq, 5U);
  KB_CHECK(torn.quality == kb::Quality::Ok); // its copy, taken at 50, is 10 old
  KB_CHECK(a.Read(kb::Instant{1050U}, kPolicy).quality == kb::Quality::Failed); // stuck writer ages
}

KB_TEST("region: a zeroed header is NotReady; each mismatch has its own status") {
  rt::RegionHeader h{};
  KB_CHECK(rt::CheckRegionHeader(h, 0x4B42U, 1U, 64U).Error() == kb::Status::NotReady);
  rt::PublishRegionHeader(h, 0x4B42U, 1U, 64U);
  KB_CHECK(rt::CheckRegionHeader(h, 0x4B42U, 1U, 64U).IsOk());
  KB_CHECK(rt::CheckRegionHeader(h, 0x4B43U, 1U, 64U).Error() == kb::Status::NoDevice);
  KB_CHECK(rt::CheckRegionHeader(h, 0x4B42U, 2U, 64U).Error() == kb::Status::Unsupported);
  const kb::Result<void> size = rt::CheckRegionHeader(h, 0x4B42U, 1U, 68U);
  KB_CHECK(size.Error() == kb::Status::CrcMismatch);
  KB_CHECK_EQ(size.Detail(), 64U); // the size the owner was built with
}
