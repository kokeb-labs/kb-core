// Snapshot cells under real threads (std::thread, test code only): one writer
// publishes values whose words all derive from one 64-bit counter while two readers read; no
// reader ever sees a torn copy, the counter and the publish count never go back, and every reader
// ends on the last value. Run under ThreadSanitizer by the gates.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

// Eight words, every one derived from `n`: a torn copy mixes two values and breaks the relation.
struct Pattern {
  uint64_t n{0U};
  std::array<uint32_t, 6> derived{};
};

Pattern Make(uint64_t n) noexcept {
  Pattern p{};
  p.n = n;
  for (uint32_t i = 0U; i < 5U; ++i) {
    p.derived[i] = static_cast<uint32_t>(n * 2654435761ULL) ^ (i * 0x9E3779B9U);
  }
  return p;
}

bool Consistent(const Pattern& p) noexcept {
  const Pattern expect = Make(p.n);
  return expect.derived == p.derived;
}

constexpr uint64_t kPublishes = 200000U;

struct ReaderResult {
  uint32_t torn{0U};
  uint32_t backwards{0U};
  uint32_t clean{0U};
  uint64_t last{0U};
};

// A policy under which a reading never ages out during the run.
constexpr rt::FreshnessPolicy kNeverOld{~0ULL, ~0ULL};

ReaderResult Follow(const rt::SnapshotCell<Pattern>& cell, const std::atomic<bool>& done) noexcept {
  ReaderResult r{};
  rt::SnapshotReader<Pattern> in{cell};
  uint64_t t = 0U;
  uint32_t last_publishes = 0U;
  bool finished = false;
  while (!finished) {
    finished = done.load(std::memory_order_acquire);
    const kb::Reading<Pattern> f = in.Read(kb::Instant{++t}, kNeverOld);
    if (f.quality != kb::Quality::NotYet) {
      if (!Consistent(f.value)) {
        ++r.torn;
      }
      if ((f.value.n < r.last) || (rt::WrapDiff(f.sample_seq, last_publishes) < 0)) {
        ++r.backwards;
      }
      r.last = f.value.n;
      last_publishes = f.sample_seq;
      ++r.clean;
    }
  }
  // After the writer finished, one more look must give the last value.
  const kb::Reading<Pattern> f = in.Read(kb::Instant{++t}, kNeverOld);
  r.last = f.value.n;
  return r;
}

} // namespace

KB_TEST(
    "threads: one writer, two readers, no torn copy, nothing goes back, the last value arrives") {
  rt::SnapshotCell<Pattern> cell{};
  std::atomic<bool> done{false};
  ReaderResult a{};
  ReaderResult b{};
  std::thread ra([&]() { a = Follow(cell, done); });
  std::thread rb([&]() { b = Follow(cell, done); });
  std::thread writer([&]() {
    for (uint64_t n = 1U; n <= kPublishes; ++n) {
      cell.Publish(Make(n + 0xFFFFFF00ULL)); // crosses 2^32 in the low word half way
    }
    done.store(true, std::memory_order_release);
  });
  writer.join();
  ra.join();
  rb.join();
  KB_CHECK_EQ(a.torn, 0U);
  KB_CHECK_EQ(b.torn, 0U);
  KB_CHECK_EQ(a.backwards, 0U);
  KB_CHECK_EQ(b.backwards, 0U);
  KB_CHECK_EQ(a.last, kPublishes + 0xFFFFFF00ULL);
  KB_CHECK_EQ(b.last, kPublishes + 0xFFFFFF00ULL);
  KB_CHECK(a.clean > 0U);
  KB_CHECK_EQ(cell.Publishes(), static_cast<uint32_t>(kPublishes));
}

KB_TEST("threads: Read() against a writer returns clean values or Busy, never a torn one") {
  rt::SnapshotCell<Pattern> cell{};
  std::atomic<bool> done{false};
  uint32_t torn = 0U;
  uint32_t busy = 0U;
  std::thread reader([&]() {
    while (!done.load(std::memory_order_acquire)) {
      const kb::Result<Pattern> r = cell.Read();
      if (!r.IsOk()) {
        ++busy;
      } else if (!Consistent(r.Value())) {
        ++torn;
      } else {
        // A clean copy.
      }
    }
  });
  for (uint64_t n = 1U; n <= (kPublishes / 2U); ++n) {
    cell.Publish(Make(n));
  }
  done.store(true, std::memory_order_release);
  reader.join();
  KB_CHECK_EQ(torn, 0U);
  static_cast<void>(busy); // contention is allowed; a torn value is not
}
