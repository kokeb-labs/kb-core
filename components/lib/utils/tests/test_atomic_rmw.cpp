// Tests of the read-modify-write helpers (atomic_rmw.hpp). The file is built twice: in
// kb_utils_tests with the native body (the std::atomic members), and in
// kb_utils_atomic_masked_tests with KB_UTILS_ATOMIC_RMW_MASKED=1, the body Armv6-M uses, where the
// fake mask below checks that every step is masked once and the mask is restored.
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <atomic>
#include <cstdint>

#include "kb/utils/atomic_rmw.hpp"
#include "kb_test.hpp"

namespace u = kb::utils;

#if KB_UTILS_ATOMIC_RMW_MASKED == 1
namespace {
uint32_t g_depth = 0U; // masks held now
uint32_t g_saves = 0U; // kb_port_irq_save calls
uint32_t g_bad = 0U;   // restores with a state save did not return, or nested masks
constexpr uint32_t kState = 0xA5A50000U;
} // namespace

extern "C" uint32_t kb_port_irq_save(void) noexcept {
  ++g_saves;
  ++g_depth;
  if (g_depth != 1U) {
    ++g_bad;
  }
  return kState + g_saves;
}

extern "C" void kb_port_irq_restore(uint32_t state) noexcept {
  if ((g_depth != 1U) || (state != (kState + g_saves))) {
    ++g_bad;
  }
  --g_depth;
}
#define KB_MASKED_STEPS(n) (g_saves == (n)) && (g_depth == 0U) && (g_bad == 0U)
#define KB_MASK_RESET() (g_saves = 0U, g_bad = 0U)
#else
#define KB_MASKED_STEPS(n) true
#define KB_MASK_RESET() static_cast<void>(0)
#endif

namespace {
enum class Mode : uint8_t { Idle = 1U, Busy = 2U, Done = 3U };
} // namespace

KB_TEST("atomic_rmw: FetchAdd and FetchSub return the old value, wrap like the type") {
  KB_MASK_RESET();
  std::atomic<uint8_t> small{255U};
  KB_CHECK_EQ(u::FetchAdd(small, 1U, std::memory_order_relaxed), 255U);
  KB_CHECK_EQ(small.load(), 0U);
  KB_CHECK_EQ(u::FetchSub(small, 1U, std::memory_order_relaxed), 0U);
  KB_CHECK_EQ(small.load(), 255U);
  std::atomic<uint32_t> count{41U};
  KB_CHECK_EQ(u::FetchAdd(count, 2U, std::memory_order_acq_rel), 41U);
  KB_CHECK_EQ(count.load(), 43U);
  std::atomic<int16_t> signed16{-3};
  KB_CHECK_EQ(u::FetchSub(signed16, 4, std::memory_order_relaxed), -3);
  KB_CHECK_EQ(signed16.load(), -7);
  KB_CHECK(KB_MASKED_STEPS(4U));
}

KB_TEST("atomic_rmw: FetchAnd and FetchOr change only the given bits") {
  KB_MASK_RESET();
  std::atomic<uint32_t> bits{0xF0F0U};
  KB_CHECK_EQ(u::FetchAnd(bits, 0xFF00U, std::memory_order_acq_rel), 0xF0F0U);
  KB_CHECK_EQ(bits.load(), 0xF000U);
  KB_CHECK_EQ(u::FetchOr(bits, 0x000FU, std::memory_order_acq_rel), 0xF000U);
  KB_CHECK_EQ(bits.load(), 0xF00FU);
  std::atomic<uint16_t> half{0x00FFU};
  KB_CHECK_EQ(u::FetchOr(half, 0x0100U, std::memory_order_relaxed), 0x00FFU);
  KB_CHECK_EQ(half.load(), 0x01FFU);
  KB_CHECK(KB_MASKED_STEPS(3U));
}

KB_TEST(
    "atomic_rmw: Exchange stores the new value and returns the old, for integers, bool and enums") {
  KB_MASK_RESET();
  std::atomic<uint32_t> word{7U};
  KB_CHECK_EQ(u::Exchange(word, 9U, std::memory_order_acq_rel), 7U);
  KB_CHECK_EQ(word.load(), 9U);
  std::atomic<bool> flag{false};
  KB_CHECK(!u::Exchange(flag, true, std::memory_order_acq_rel));
  KB_CHECK(flag.load());
  std::atomic<Mode> mode{Mode::Idle};
  KB_CHECK(u::Exchange(mode, Mode::Busy, std::memory_order_acq_rel) == Mode::Idle);
  KB_CHECK(mode.load() == Mode::Busy);
  KB_CHECK(KB_MASKED_STEPS(3U));
}

KB_TEST("atomic_rmw: CompareExchange swaps only on a match and reports what it found") {
  KB_MASK_RESET();
  std::atomic<uint8_t> state{1U};
  uint8_t expected = 1U;
  KB_CHECK(u::CompareExchange(state, expected, 2U, std::memory_order_acq_rel,
                              std::memory_order_acquire));
  KB_CHECK_EQ(state.load(), 2U);
  KB_CHECK_EQ(expected, 1U); // unchanged on success
  expected = 1U;
  KB_CHECK(!u::CompareExchange(state, expected, 3U, std::memory_order_acq_rel,
                               std::memory_order_acquire));
  KB_CHECK_EQ(state.load(), 2U); // no change on a mismatch
  KB_CHECK_EQ(expected, 2U);     // the value found
  std::atomic<bool> busy{false};
  bool idle = false;
  KB_CHECK(u::CompareExchange(busy, idle, true, std::memory_order_acq_rel));
  idle = false;
  KB_CHECK(!u::CompareExchange(busy, idle, true, std::memory_order_acq_rel));
  KB_CHECK(idle);
  std::atomic<Mode> mode{Mode::Busy};
  Mode want = Mode::Busy;
  KB_CHECK(u::CompareExchange(mode, want, Mode::Done, std::memory_order_release));
  KB_CHECK(mode.load() == Mode::Done);
  want = Mode::Busy;
  KB_CHECK(!u::CompareExchange(mode, want, Mode::Idle, std::memory_order_relaxed));
  KB_CHECK(want == Mode::Done);
  KB_CHECK(KB_MASKED_STEPS(6U));
}

KB_TEST("atomic_rmw: a loop written for the weak form ends (the helper never fails spuriously)") {
  KB_MASK_RESET();
  std::atomic<uint32_t> word{0x10U};
  uint32_t current = word.load(std::memory_order_relaxed);
  uint32_t tries = 0U;
  while (!u::CompareExchange(word, current, current | 0x1U, std::memory_order_acq_rel)) {
    ++tries;
  }
  KB_CHECK_EQ(tries, 0U);
  KB_CHECK_EQ(word.load(), 0x11U);
  KB_CHECK(KB_MASKED_STEPS(1U));
}

KB_TEST("atomic_rmw: FailureOrder derives the failure order as the standard does") {
  KB_CHECK(u::FailureOrder(std::memory_order_acq_rel) == std::memory_order_acquire);
  KB_CHECK(u::FailureOrder(std::memory_order_release) == std::memory_order_relaxed);
  KB_CHECK(u::FailureOrder(std::memory_order_acquire) == std::memory_order_acquire);
  KB_CHECK(u::FailureOrder(std::memory_order_relaxed) == std::memory_order_relaxed);
  KB_CHECK(u::FailureOrder(std::memory_order_seq_cst) == std::memory_order_seq_cst);
}

static_assert(u::AtomicWord<uint8_t> && u::AtomicWord<uint32_t> && u::AtomicWord<bool> &&
              u::AtomicWord<Mode>);
static_assert(!u::AtomicWord<uint64_t> && !u::AtomicWord<float>,
              "no 64-bit and no floating-point read-modify-write");
