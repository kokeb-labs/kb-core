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

#include "kb/runtime/command_cell.hpp"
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

// A command sender and a receiver on two threads (ADR-0041 point 5): the
// payload's words derive from its sequence, so a torn or mismatched command is
// seen; the receiver acknowledges what it took through an observation cell. No
// Poll() reads Done for a ticket the receiver did not apply with that sequence
// and payload, a taken sequence is never taken twice in a row, and the last
// command reaches the receiver.
namespace {

struct Order {
  uint32_t key{0U};
  std::array<uint32_t, 4U> derived{};
};

Order MakeOrder(uint32_t key) noexcept {
  Order o{};
  o.key = key;
  for (uint32_t i = 0U; i < 4U; ++i) {
    o.derived[i] = (key * 2654435761U) ^ (i * 0x9E3779B9U);
  }
  return o;
}

struct Obs {
  rt::CommandAck ack;
  uint32_t key{0U}; // the payload key the receiver applied with that ack
  uint32_t reserved{0U};
};
static_assert(sizeof(Obs{}.reserved) == sizeof(uint32_t),
              "the padding word that keeps Obs a whole number of words");

constexpr uint32_t kCommands = 100000U;
constexpr uint32_t kFirstSeq = 0xFFFFFF00U; // the first half crosses the wrap through 0

} // namespace

KB_TEST("threads: a command sender and a receiver, no Done without a matching "
        "ack") {
  rt::CommandCell<Order> cell{};
  rt::SnapshotCell<Obs> obs_cell{};
  rt::CommandSender<Order> out{cell};
  rt::CommandReceiver<Order> in{cell};
  out.Attach(1U, rt::CommandAck{}, kFirstSeq);
  in.Attach();
  std::atomic<bool> done{false};
  uint32_t bad_payload = 0U;
  uint32_t repeats = 0U;
  uint32_t last_taken = 0U;
  uint32_t last_key = 0U;
  std::thread receiver([&]() {
    bool finished = false;
    uint32_t prev = 0U;
    uint32_t prev_epoch = 0U;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);
      Order o{};
      rt::CommandAck got{};
      if (in.Take(o, got)) {
        const uint32_t seq = got.applied_seq;
        bad_payload += (o.derived == MakeOrder(o.key).derived) ? 0U : 1U;
        repeats += ((seq == prev) && (got.epoch == prev_epoch)) ? 1U : 0U;
        prev = seq;
        prev_epoch = got.epoch;
        last_taken = seq;
        last_key = o.key;
        Obs obs{};
        got.Complete(kb::Status::Ok);
        obs.ack = got;
        obs.key = o.key;
        obs_cell.Publish(obs);
      }
    }
  });
  rt::SnapshotReader<Obs> view{obs_cell};
  uint32_t false_done = 0U;
  uint32_t done_count = 0U;
  uint32_t t = 0U;
  uint32_t last_ticket = 0U;
  rt::CommandSender<Order> restarted{cell};
  for (uint32_t k = 1U; k <= kCommands; ++k) {
    if (k == (kCommands / 2U)) {
      // The sender restarts: a new epoch and a lower sequence, the old ack still in the
      // observation until the receiver replaces it.
      restarted.Attach(2U, rt::CommandAck{}, 1U);
    }
    rt::CommandSender<Order>& sender = (k < (kCommands / 2U)) ? out : restarted;
    const uint32_t ticket = sender.Submit(MakeOrder(k)).Ticket();
    last_ticket = ticket;
    const kb::Reading<Obs>& r = view.Read(kb::Instant{++t}, kNeverOld);
    const kb::Completion c = sender.Poll(ticket, r.value.ack);
    if (c.state == kb::CompletionState::Done) {
      ++done_count;
      // Done only for the ticket's own command: the receiver applied this
      // sequence with key k.
      false_done += (r.value.key == k) ? 0U : 1U;
    }
  }
  done.store(true, std::memory_order_release);
  receiver.join();
  KB_CHECK_EQ(bad_payload, 0U);
  KB_CHECK_EQ(repeats, 0U);
  KB_CHECK_EQ(false_done, 0U);
  KB_CHECK_EQ(last_taken,
              last_ticket); // latest wins, and the last one is not lost
  KB_CHECK_EQ(last_key, kCommands);
  static_cast<void>(done_count); // how many were seen Done depends on the race
}
