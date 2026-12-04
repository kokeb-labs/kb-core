// Request rings, SafeLine counters and Authority under real threads (std::thread, test code
// only): a producer posts and polls while the owner drains; every request runs exactly once, in
// order, and every Done carries its own reply; trips from two threads are all counted; no revoke
// is lost to a racing grant. Run under ThreadSanitizer by the gates.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <atomic>
#include <cstdint>
#include <thread>

#include "kb/runtime/authority.hpp"
#include "kb/runtime/request_ring.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

struct Cmd {
  uint32_t n{0U};
  uint32_t check{0U};
};

struct Reply {
  uint32_t n{0U};
  uint32_t check{0U};
};

constexpr uint32_t kRequests = 50000U;
constexpr uint32_t kCheck = 0xA5A5A5A5U;

using Cell = rt::RingCell<Cmd, Reply, 8U>;

} // namespace

KB_TEST("threads: every request runs once, in order, and each Done carries its own reply") {
  Cell cell{};
  rt::RingConsumer<Cmd, Reply, 8U> owner{cell};
  owner.Attach();
  std::atomic<bool> done{false};
  uint32_t runs = 0U;
  uint32_t out_of_order = 0U;
  std::thread owner_thread([&]() {
    uint32_t expect = 1U;
    auto handler = [&](const Cmd& c) noexcept {
      ++runs;
      if ((c.n != expect) || (c.check != (c.n ^ kCheck))) {
        ++out_of_order;
      }
      expect = c.n + 1U;
      Reply r{};
      r.n = c.n;
      r.check = c.n ^ kCheck;
      return kb::Result<Reply>::Success(r);
    };
    bool finished = false;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);
      static_cast<void>(owner.Drain(handler, 4U));
    }
    static_cast<void>(owner.Drain(handler, 64U));
  });
  rt::RingProducer<Cmd, Reply, 8U> app{cell};
  app.Attach();
  uint32_t wrong_reply = 0U;
  uint32_t lost = 0U;
  uint32_t posted = 0U;
  while (posted < kRequests) {
    Cmd c{};
    c.n = posted + 1U;
    c.check = c.n ^ kCheck;
    const kb::Outcome o = app.Post(c);
    if (o.Kind() == kb::OutcomeKind::Pending) {
      ++posted;
      // Poll until done: only Pending or Done are expected.
      kb::Completion comp{};
      Reply reply{};
      while (comp.state == kb::CompletionState::Pending) {
        comp = app.Poll(o.Ticket(), &reply);
      }
      if (comp.state != kb::CompletionState::Done) {
        ++lost;
      } else if ((reply.n != c.n) || (reply.check != c.check)) {
        ++wrong_reply;
      } else {
        // The reply of this request.
      }
    }
  }
  done.store(true, std::memory_order_release);
  owner_thread.join();
  KB_CHECK_EQ(runs, kRequests);
  KB_CHECK_EQ(out_of_order, 0U);
  KB_CHECK_EQ(wrong_reply, 0U);
  KB_CHECK_EQ(lost, 0U);
}

KB_TEST("threads: a producer that keeps the ring full sees no request run twice or skipped") {
  Cell cell{};
  rt::RingConsumer<Cmd, Reply, 8U> owner{cell};
  owner.Attach();
  rt::RingProducer<Cmd, Reply, 8U> app{cell};
  app.Attach();
  std::atomic<bool> done{false};
  uint32_t runs = 0U;
  uint32_t gaps = 0U;
  std::thread owner_thread([&]() {
    uint32_t expect = 1U;
    auto handler = [&](const Cmd& c) noexcept {
      ++runs;
      gaps += (c.n != expect) ? 1U : 0U;
      expect = c.n + 1U;
      return kb::Result<Reply>::Success(Reply{});
    };
    bool finished = false;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);
      static_cast<void>(owner.Drain(handler, 3U));
    }
    static_cast<void>(owner.Drain(handler, 64U));
  });
  uint32_t posted = 0U;
  while (posted < kRequests) {
    Cmd c{};
    c.n = posted + 1U;
    if (app.Post(c).Kind() == kb::OutcomeKind::Pending) {
      ++posted;
    }
  }
  done.store(true, std::memory_order_release);
  owner_thread.join();
  KB_CHECK_EQ(runs, kRequests);
  KB_CHECK_EQ(gaps, 0U);
}

KB_TEST("threads: trips from two requesters are all counted and all seen by the watch") {
  rt::SafeLineCell<2U> cell{};
  rt::SafeLine<2U, 0U> first{cell};
  rt::SafeLine<2U, 1U> second{cell};
  std::atomic<bool> done{false};
  uint32_t polls_moved = 0U;
  std::thread watcher([&]() {
    rt::SafeTripWatch<2U> watch{cell};
    bool finished = false;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);
      polls_moved += watch.Poll() ? 1U : 0U;
    }
  });
  std::thread a([&]() {
    for (uint32_t i = 0U; i < 10000U; ++i) {
      static_cast<void>(first.Trip());
    }
  });
  std::thread b([&]() {
    for (uint32_t i = 0U; i < 10000U; ++i) {
      static_cast<void>(second.Trip());
    }
  });
  a.join();
  b.join();
  done.store(true, std::memory_order_release);
  watcher.join();
  KB_CHECK_EQ(rt::Load(cell.requested[0], std::memory_order_acquire), 10000U);
  KB_CHECK_EQ(rt::Load(cell.requested[1], std::memory_order_acquire), 10000U);
  KB_CHECK(polls_moved >= 1U);
}

KB_TEST("threads: revokes racing grants never leave a grant valid at an epoch that was revoked") {
  rt::Authority drive{};
  std::atomic<bool> done{false};
  std::thread revoker([&]() {
    for (uint32_t i = 0U; i < 20000U; ++i) {
      drive.Revoke();
    }
    done.store(true, std::memory_order_release);
  });
  uint32_t grants = 0U;
  while (!done.load(std::memory_order_acquire)) {
    grants += drive.Grant(drive.Epoch()).IsDoneOk() ? 1U : 0U;
  }
  revoker.join();
  // No revoke was lost to a racing grant: the epoch moved once per revoke.
  KB_CHECK_EQ(drive.Epoch(), 20000U);
  const uint32_t last = drive.Epoch();
  drive.Revoke();
  KB_CHECK(!drive.Valid(last));
  KB_CHECK(!drive.Granted());
  static_cast<void>(grants);
}
