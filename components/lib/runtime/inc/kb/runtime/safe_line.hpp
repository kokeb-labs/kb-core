/**
 * @file safe_line.hpp
 * @brief kb::runtime::SafeLine: the path of a safe-stop request, which is never refused and never
 * queued behind ordinary commands (ADR-0037 point 6, review findings B1 and M3).
 *
 * A trip is a counter, not a message. Each requester (an operator input, a fault handler, another
 * domain) owns one word of `requested[]` and bumps it; nothing can be full, so a trip cannot be
 * refused `Busy` the way a stop that shared a command FIFO could (B1).
 *
 * The order of a stop is written out by the caller: stage 1 first (cut the register-level stop
 * lines with CutAll() and revoke the owner contexts' Authority in the same image; another image
 * cuts the lines it shares, `kb,stop-shared`), then Trip(), which asks every owner context of the
 * domain for stage 2. Each owner context's SafeWorker also holds its Authority as the first thing
 * of its next step, so a trip takes the drive even from an image that cannot reach the Authority
 * (review 2 B3). Trip() returns `Pending{round}`: the round is the requester's trip count, and the
 * stop is confirmed when every owner context's SafeProgress covers it (SafeStateOf() per context,
 * combined by the presence hub), so a stop has a visible completion (M3).
 *
 * Cost: Trip() is one word load and one release store; SafeTripWatch::Poll() is R word loads; no
 * lock, callable from an interrupt handler.
 *
 * @code
 * kb::runtime::SafeLineCell<2U> safe_cell;                          // zeroed, never constructed
 * kb::runtime::SafeLine<2U, kEstopInput> estop{safe_cell};          // one endpoint per requester
 * kb::runtime::CutAll(master_enable, pump_timer);                   // stage 1 (stop_line.hpp)
 * drive_authority.Revoke();
 * const kb::Outcome o = estop.Trip();                               // Pending{round}
 * @endcode
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_SAFE_LINE_HPP
#define KB_RUNTIME_SAFE_LINE_HPP

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/outcome.hpp"

namespace kb::runtime {

/** @brief The trip counters of one domain, one per requester. Plain data: zero it. */
template <std::size_t R>
struct SafeLineCell {
  std::array<SharedWord, R> requested; ///< Trips per requester (its own word).
};

/**
 * @brief The endpoint of requester `Self` on a SafeLine. Only that requester trips through it (one
 * writer per word).
 */
template <std::size_t R, std::size_t Self>
class SafeLine {
public:
  static_assert(Self < R, "the requester index must be below R");

  /** @brief The endpoint on `cell`, which must outlive it. */
  explicit SafeLine(SafeLineCell<R>& cell) noexcept : cell_(&cell) {}

  /** @brief Asks for stage 2. Never refused, never queued. @return `Pending{round}`. */
  [[nodiscard]] kb::Outcome Trip() noexcept {
    const uint32_t round = Load(cell_->requested[Self], std::memory_order_relaxed) + 1U;
    Store(cell_->requested[Self], round, std::memory_order_release);
    return kb::Outcome::Pending(round);
  }

private:
  SafeLineCell<R>* cell_;
};

/**
 * @brief A reader of the trip counters: has anyone tripped since the last look? Each owner
 * context's SafeWorker has one; it opens a round when the counters move. Reads only.
 */
template <std::size_t R>
class SafeTripWatch {
public:
  /** @brief Watches `cell`, which must outlive the watch. Trips before construction count once. */
  explicit SafeTripWatch(const SafeLineCell<R>& cell) noexcept : cell_(&cell) {}

  /** @brief True when any counter moved since the last call; Seen() then holds the new counts. */
  [[nodiscard]] bool Poll() noexcept {
    bool moved = false;
    for (std::size_t r = 0U; r < R; ++r) {
      const uint32_t now = Load(cell_->requested[r], std::memory_order_acquire);
      moved = moved || (now != seen_[r]);
      seen_[r] = now;
    }
    return moved;
  }

  /** @brief The counts the last Poll() saw. */
  [[nodiscard]] const std::array<uint32_t, R>& Seen() const noexcept {
    return seen_;
  }

private:
  const SafeLineCell<R>* cell_;
  std::array<uint32_t, R> seen_{};
};

/** @brief "No target" / "no context" in a one-byte index of a stop round (ADR-0041 point 2). */
inline constexpr uint8_t kNone = 0xFFU;

/**
 * @brief What an owner context publishes about its stage-2 rounds, in its status cell.
 * `covered[r]` is requester r's trip count that the last finished round answered. 4R + 8 bytes,
 * every byte a field (ADR-0041 point 2).
 */
template <std::size_t R>
struct SafeProgress {
  std::array<uint32_t, R> covered{}; ///< Per requester: the round the last finished round covered.
  uint16_t unconfirmed{0U};          ///< Targets the last finished round could not prove safe.
  bool working{false};               ///< A round is open.
  bool overdue{false};               ///< The open round is past its deadline (still worked).
  uint8_t first_target{kNone};       ///< Open round: the first Pending target; finished: the first
                                     ///< Unconfirmed one; kNone otherwise.
  uint8_t worker{0U};                ///< 1 when a SafeWorker wrote this; 0 for a default (G5).
  uint16_t operator_releases{
      0U}; ///< Operator releases in a service image (Q46); saturates at 65535.
};

/** @brief Where a stop round is. */
enum class SafeState : uint8_t {
  Working = 0,     ///< Some owner context has not finished a round that covers it.
  Safe = 1,        ///< Every owner context finished such a round with every target proven safe.
  Unconfirmed = 2, ///< Every owner context finished, and some target could not be proven safe.
};

/** @brief Where round `round` of requester `requester` is in one owner context's progress. */
template <std::size_t R>
[[nodiscard]] constexpr SafeState SafeStateOf(const SafeProgress<R>& progress,
                                              std::size_t requester, uint32_t round) noexcept {
  SafeState state = SafeState::Working;
  if ((requester >= R) || (WrapDiff(progress.covered[requester], round) < 0)) {
    // Not covered yet (or no such requester).
  } else if (progress.unconfirmed != 0U) {
    state = SafeState::Unconfirmed;
  } else {
    state = SafeState::Safe;
  }
  return state;
}

/** @brief The state of a stop over two owner contexts: Working wins, then Unconfirmed. */
[[nodiscard]] constexpr SafeState CombineSafe(SafeState a, SafeState b) noexcept {
  SafeState state = SafeState::Safe;
  if ((a == SafeState::Working) || (b == SafeState::Working)) {
    state = SafeState::Working;
  } else if ((a == SafeState::Unconfirmed) || (b == SafeState::Unconfirmed)) {
    state = SafeState::Unconfirmed;
  } else {
    // Both safe.
  }
  return state;
}

} // namespace kb::runtime

#endif // KB_RUNTIME_SAFE_LINE_HPP
