// A whole stop under real threads (std::thread, test code only): a requester trips and waits, as
// the safety context, for the presence hub to read its round Safe; an owner context steps its
// SafeWorker and publishes its progress in its status cell. Every round completes, none reads
// Unconfirmed, and no round is reported Safe before its targets were stepped.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "kb/runtime/safe_worker.hpp"
#include "kb_test.hpp"
#include "start/start_test_table.hpp"

using namespace start_test;

namespace {

constexpr uint32_t kRounds = 2000U;
constexpr rt::FreshnessPolicy kNeverOld{~0ULL, ~0ULL};

struct CountingTargets {
  std::array<std::atomic<uint32_t>, 2> steps{};
  rt::SafeStep StopStep(std::size_t i, kb::Instant /*now*/) noexcept {
    steps[i].fetch_add(1U, std::memory_order_relaxed);
    rt::SafeStep s{};
    s.done = true;
    s.safe = true;
    s.proven = true;
    return s;
  }
  [[nodiscard]] bool Vacuous(std::size_t /*i*/) const noexcept {
    return false;
  }
};

} // namespace

KB_TEST("threads: every trip's round is read Safe through the hub, after its targets ran") {
  rt::SafeLineCell<2U> line_cell{};
  rt::SnapshotCell<rt::ContextStatus<Table>> owner_cell{};
  std::atomic<bool> done{false};
  CountingTargets targets{};
  std::thread owner([&]() {
    rt::Authority drive{};
    rt::SafeWorker<2U, 2U> worker{line_cell, drive, 1000U};
    uint64_t t = 0U;
    bool finished = false;
    while (!finished) {
      finished = done.load(std::memory_order_acquire);
      worker.Step(kb::Instant{++t}, targets);
      rt::ContextStatus<Table> s{};
      s.safe = worker.Progress();
      owner_cell.Publish(s);
    }
  });
  Hub hub{Hub::ContextCells{nullptr, &owner_cell, nullptr, nullptr}, Hub::DomainCells{}, kNeverOld};
  rt::SafeLine<2U, 0U> line{line_cell};
  uint32_t unconfirmed = 0U;
  uint32_t early = 0U;
  uint64_t t = 0U;
  for (uint32_t i = 0U; i < kRounds; ++i) {
    const uint32_t before = targets.steps[0].load(std::memory_order_relaxed);
    const uint32_t round = line.Trip().Ticket();
    rt::SafeState state = rt::SafeState::Working;
    while (state == rt::SafeState::Working) {
      hub.Refresh(kb::Instant{++t});
      state = hub.SafeStatus(0U, round);
    }
    unconfirmed += (state == rt::SafeState::Unconfirmed) ? 1U : 0U;
    early += (targets.steps[0].load(std::memory_order_relaxed) == before) ? 1U : 0U;
  }
  done.store(true, std::memory_order_release);
  owner.join();
  KB_CHECK_EQ(unconfirmed, 0U);
  KB_CHECK_EQ(early, 0U);
}

KB_TEST("threads: concurrent revokes each move the epoch once (a lost compare-exchange retries)") {
  // Revoke() may run in several contexts at once. Four threads revoke together; every call must
  // land, so a change whose compare-exchange lost the race has to retry, not give up.
  constexpr uint32_t kThreads = 4U;
  constexpr uint32_t kEach = 20000U;
  rt::Authority drive{};
  std::atomic<uint32_t> ready{0U};
  std::array<std::thread, kThreads> threads{};
  for (std::thread& t : threads) {
    t = std::thread([&]() {
      ready.fetch_add(1U, std::memory_order_acq_rel);
      while (ready.load(std::memory_order_acquire) < kThreads) {
      }
      for (uint32_t i = 0U; i < kEach; ++i) {
        drive.Revoke();
      }
    });
  }
  for (std::thread& t : threads) {
    t.join();
  }
  KB_CHECK_EQ(drive.Epoch(), kThreads * kEach);
  KB_CHECK(!drive.Granted());
}
