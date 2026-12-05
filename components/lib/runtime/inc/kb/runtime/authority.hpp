/**
 * @file authority.hpp
 * @brief kb::runtime::Authority: a permission to energise or drive that any context may revoke and
 * only the owner may grant again (ADR-0037 point 6, review findings M2 and, of review 2, B3).
 *
 * The state is one word: the epoch in bits 31..2, the held bit in bit 1 and the granted bit in
 * bit 0. Revoke() moves the epoch and clears the grant in one atomic step, from any context, an
 * interrupt handler included. Grant() is called by the owner context only (by structure: other
 * contexts hold no reference to it, only to Revoke through the SafeLine's stage 1) and only on an
 * explicit request that names the epoch it saw revoked: a grant prepared before a later revoke
 * finds a newer epoch and is refused, so a trip that lands between "operator presses reset" and
 * "the owner grants" is never undone. Every drive command carries the epoch of its grant; the
 * owner step forces drive to zero when Valid(epoch) is false. The epoch is needed even with the
 * revoke: after a stop and a re-grant, a latest-wins intent cell still holds the pre-stop setpoint,
 * and its old epoch makes the owner ignore it until a fresh command arrives.
 *
 * A trip is tied to the authority by the owner context's SafeWorker (review 2 B3): the first thing
 * its step does on a new trip is Hold(), which revokes and refuses every grant until Release(),
 * which it calls when a round has covered every trip it saw. So a trip from another image (which
 * cannot reach this object) still revokes before the owner's real-time work of that step, and an
 * operator reset that arrives while stage 2 still works is refused (`NotPermitted`), not granted.
 *
 * Same image only: Revoke has many writers, so the word is a `std::atomic` member and the object
 * is not a cell. Another image stops a domain by cutting its shared stop lines directly
 * (`kb,stop-shared`) and tripping the SafeLine; the owner's SafeWorker holds at its next step.
 *
 * Cost: Valid(), Granted() and Epoch() are one acquire load; Revoke(), Hold() and Release() are one
 * compare-exchange each (retried only when another change lands in between); Grant() is one
 * compare-exchange. All inline, no lock.
 *
 * @code
 * kb::runtime::Authority drive;                              // revoked, epoch 0, at start
 * drive.Revoke();                                            // from SafeLine stage 1
 * const uint32_t seen = drive.Epoch();                       // shown to the operator
 * const kb::Outcome o = drive.Grant(seen);                   // owner context, on the reset request
 * if (drive.Valid(command.epoch)) { apply(command); } else { zero_drive(); }
 * @endcode
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_AUTHORITY_HPP
#define KB_RUNTIME_AUTHORITY_HPP

#include <atomic>
#include <cstdint>

#include "kb/utils/atomic_rmw.hpp"
#include "kb/utils/outcome.hpp"
#include "kb/utils/status.hpp"

namespace kb::runtime {

// Revoke runs in interrupt handlers, so it takes no lock: its read-modify-write is the native
// instruction, or the interrupt mask on a core without one (kb/utils/atomic_rmw.hpp). The atomics
// gate (ADR-0039 point 4) proves no library call is left.

/** @brief A revocable permission with an epoch. Starts revoked at epoch 0. */
class Authority {
public:
  constexpr Authority() noexcept = default;
  Authority(const Authority&) = delete;
  Authority& operator=(const Authority&) = delete;
  Authority(Authority&&) = delete;
  Authority& operator=(Authority&&) = delete;
  ~Authority() noexcept = default;

  /** @brief Moves the epoch and clears the grant (a hold stays). Any context; never waits. */
  void Revoke() noexcept {
    change(false);
  }

  /**
   * @brief Revokes and refuses every grant until Release(): the owner context's SafeWorker, on a
   * trip it has not yet covered. Never waits.
   */
  void Hold() noexcept {
    change(true);
  }

  /** @brief Ends a hold (the SafeWorker, when a round covered every trip it saw). */
  void Release() noexcept {
    static_cast<void>(
        kb::utils::FetchAnd(state_, ~kHeldBit, std::memory_order_acq_rel)); // one atomic step
  }

  /**
   * @brief Grants again, if the authority is revoked at `expected_epoch` and not held (owner
   * context).
   * @return `Done(Ok)`; `Refused(NotPermitted)` when a stop is still being worked (held) or the
   * epoch moved since the caller saw it (a newer revoke: show the new epoch to whoever asked);
   * `Refused(AlreadyStarted)` when it is already granted at that epoch.
   */
  [[nodiscard]] kb::Outcome Grant(uint32_t expected_epoch) noexcept {
    kb::Outcome result = kb::Outcome::Refused(kb::Status::NotPermitted);
    uint32_t current = stateOf(expected_epoch);
    const uint32_t granted = current | kGrantedBit;
    if (kb::utils::CompareExchange(state_, current, granted, std::memory_order_acq_rel,
                                   std::memory_order_acquire)) {
      result = kb::Outcome::Done(kb::Status::Ok);
    } else if (current == granted) {
      result = kb::Outcome::Refused(kb::Status::AlreadyStarted);
    } else {
      // Held, or a newer revoke.
    }
    return result;
  }

  /** @brief True when the authority is granted at `epoch` (a command of that grant may act). */
  [[nodiscard]] bool Valid(uint32_t epoch) const noexcept {
    return state_.load(std::memory_order_acquire) == (stateOf(epoch) | kGrantedBit);
  }

  /** @brief True when the authority is granted (at any epoch). */
  [[nodiscard]] bool Granted() const noexcept {
    return (state_.load(std::memory_order_acquire) & kGrantedBit) != 0U;
  }

  /** @brief True while a SafeWorker holds it (grants are refused). */
  [[nodiscard]] bool Held() const noexcept {
    return (state_.load(std::memory_order_acquire) & kHeldBit) != 0U;
  }

  /** @brief The current epoch (30 bits; wraps). */
  [[nodiscard]] uint32_t Epoch() const noexcept {
    return state_.load(std::memory_order_acquire) >> kEpochShift;
  }

private:
  static constexpr uint32_t kGrantedBit = 1U;
  static constexpr uint32_t kHeldBit = 2U;
  static constexpr uint32_t kEpochShift = 2U;
  static constexpr uint32_t kEpochMask = ~(kGrantedBit | kHeldBit);
  static constexpr uint32_t kEpochStep = 1U << kEpochShift;

  /// The state of epoch `epoch`, revoked and not held.
  [[nodiscard]] static constexpr uint32_t stateOf(uint32_t epoch) noexcept {
    return (epoch << kEpochShift) & kEpochMask;
  }

  /// Moves the epoch and clears the grant; sets the hold when `hold`, else keeps it.
  void change(bool hold) noexcept {
    uint32_t current = state_.load(std::memory_order_relaxed);
    uint32_t next = nextRevoked(current, hold);
    while (!kb::utils::CompareExchange(state_, current, next, std::memory_order_acq_rel,
                                       std::memory_order_relaxed)) {
      next = nextRevoked(current, hold);
    }
  }

  [[nodiscard]] static constexpr uint32_t nextRevoked(uint32_t state, bool hold) noexcept {
    const uint32_t held = hold ? kHeldBit : (state & kHeldBit);
    return ((state & kEpochMask) + kEpochStep) | held;
  }

  std::atomic<uint32_t> state_{0U};
};

} // namespace kb::runtime

#endif // KB_RUNTIME_AUTHORITY_HPP
