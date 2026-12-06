/**
 * @file safe_worker.hpp
 * @brief kb::runtime::SafeWorker: stage 2 of a safe stop in one owner context, driving each of its
 * bus targets to safe with proven read-back (ADR-0037 point 6, review findings M4 and M5, and B1
 * and B3 of review 2).
 *
 * The owner context calls Step() first in every step (before its real-time work, so a stop never
 * waits behind it: B1). When a SafeLine counter moved since the last look, the first thing Step()
 * does is hold the context's Authority (revoke it and refuse grants: review 2 B3), so a trip from
 * any image takes the drive away before this step's real-time work. A round then covers the trips
 * seen when it opens: every target is Pending, except a target that is absent and was never
 * energised since its last confirmed safe state (VacuousSafe). Each step works one Pending target,
 * one StopStep() call (at most one bus transaction), round-robin:
 *
 * | StopStep() says | The target becomes |
 * | --- | --- |
 * | done, Ok, safe, proven | Confirmed |
 * | done, Ok, safe, not proven | Unconfirmed: a read-back without proof never confirms (M4) |
 * | not done, failed or not safe | Pending: worked again (M5) |
 *
 * The round closes when no target is Pending; its progress then covers the counts it opened with.
 * A trip that arrives while a round is open does not restart it (review 2 B1: a requester that
 * trips every step would otherwise keep target 0 the only one ever worked): the open round keeps
 * its cursor, its targets and its start time, and the trip is covered by the next round, which
 * opens as soon as this one closes. The open round cannot cover it: a target it confirmed before
 * the trip may have been driven again in between. A round is `overdue` once the deadline has
 * passed since the first trip it covers; it is still worked every step, nothing stops at the
 * deadline (M5), and a new trip never clears the flag. When a round closes with no trip left
 * uncovered, the Authority is released and the owner may grant again (the operator sees whether
 * the round was Safe or Unconfirmed first). Right after the release the worker looks at the
 * counters again: a trip that landed during the step's last StopStep() holds the Authority at once
 * and opens the next round, so no grant later in the same step can succeed (review 2 n1). A trip
 * from another image cannot revoke this image's Authority itself; it takes effect at the owner's
 * next step.
 *
 * One Authority per SafeWorker: the hold is one bit, not a count, so two workers sharing one
 * Authority would let the first round to close release it while the other still works (review 2
 * n3). Each owner context has its own drive Authority and its own worker.
 *
 * A target that never confirms keeps the Authority held (ADR-0037 point 6). What may end that is
 * the ReleasePolicy (ADR-0041 point 2, Q46): in a ship image (`RestartOnly`, the default) only a
 * restart; in a service image (`OperatorInService`) also OperatorRelease(), an explicit operator
 * action that is refused until the open round is overdue, closes it with every Pending target
 * Unconfirmed (never Safe) and counts itself in SafeProgress::operator_releases. A ship image
 * cannot call it: the policy is a template argument and the member does not compile. The HAL writes
 * the fault journal.
 *
 * Whether a chip's read-back is a proof (an identity, status bits, an enable bit, a measurement)
 * is stated by its handler binding; the binding sets `proven` from it.
 *
 * Cost: Step() is R word loads, one compare-exchange on a new trip, at most one inlined StopStep()
 * and O(N) over the target states to publish `first_target` (the targets are a template argument;
 * no virtual call, no pointer to a function). OperatorRelease() is O(N) and cold. SafeProgress is
 * 4R + 8 bytes.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_SAFE_WORKER_HPP
#define KB_RUNTIME_SAFE_WORKER_HPP

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/authority.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/utils/outcome.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"

namespace kb::runtime {

/** @brief What one stage-2 step of a target reports (at most one bus transaction). */
struct SafeStep {
  bool done{false};                  ///< The target's stop sequence finished.
  bool safe{false};                  ///< Its read-back says it is at the safe state.
  bool proven{false};                ///< That read-back is a proof (not, e.g., an all-zero frame).
  kb::Status status{kb::Status::Ok}; ///< The bus result of the step.
};

/** @brief Where a target is in the current round. */
enum class TargetState : uint8_t {
  Pending = 0,     ///< Not yet safe with proof: worked every step.
  Confirmed = 1,   ///< Safe, with proof.
  VacuousSafe = 2, ///< Absent and never energised since its last confirmed safe state.
  Unconfirmed = 3, ///< Reported safe, but its read-back cannot prove it.
};

/** @brief The stage-2 targets of one owner context (a `switch` in the HAL over its targets). */
template <typename X>
concept SafeTargets = requires(X& x, const X& cx, std::size_t target, kb::Instant now) {
  { x.StopStep(target, now) } noexcept -> std::same_as<SafeStep>;
  { cx.Vacuous(target) } noexcept -> std::same_as<bool>;
};

/** @brief How a target that never confirms may be let go (ADR-0041 point 2, Q46). */
enum class ReleasePolicy : uint8_t {
  RestartOnly,       ///< Ship image: the Authority stays held until a restart.
  OperatorInService, ///< Service image: OperatorRelease() is available.
};

/**
 * @brief Stage 2 of one owner context.
 * @tparam R The SafeLine requesters of the domain. @tparam N The context's targets (at most 254,
 * so a target index fits a byte with kNone free). @tparam P How a held Authority may end.
 */
template <std::size_t R, std::size_t N, ReleasePolicy P = ReleasePolicy::RestartOnly>
class SafeWorker {
public:
  static_assert(N <= 254U, "a context has at most 254 targets (an index is a byte, kNone is free)");
  static_assert(sizeof(SafeProgress<R>) == ((4U * R) + 8U), "SafeProgress has no padding");

  /**
   * @brief A worker on `cell` that holds `authority` (the drive permission of this context, which
   * must outlive it) while a trip is not covered; a round past `deadline_ms` is overdue.
   * @note One Authority per worker: no other SafeWorker may hold the same Authority (n3).
   */
  SafeWorker(const SafeLineCell<R>& cell, Authority& authority, uint32_t deadline_ms) noexcept
      : watch_(cell), authority_(&authority),
        deadline_us_(static_cast<uint64_t>(deadline_ms) * 1000U) {}

  /** @brief One step at `now` (first in the owner context's step). */
  template <SafeTargets X>
  void Step(kb::Instant now, X& targets) noexcept {
    see(now); // first: before anything else in the step (review 2 B3)
    if ((!progress_.working) && uncovered_) {
      open(targets);
    }
    if (progress_.working) {
      workOne(now, targets);
      closeIfDone(now, targets);
    }
  }

  /**
   * @brief An operator releases a round whose target never confirms (service image only; the HAL
   * writes the fault-journal entry). Refused with `NotPermitted` unless a round is open and overdue
   * at `now`. Otherwise every Pending target becomes Unconfirmed (never Safe), the round closes and
   * covers every trip the last Step() saw (reported Unconfirmed), the hold ends, and the line is
   * read again: a trip that landed since holds again at once and the next round works it.
   * `operator_releases` moves (it saturates at 65535) and it returns `Done(Ok)`. The Authority
   * stays revoked: the owner grants again as after any round.
   */
  [[nodiscard]] kb::Outcome OperatorRelease(kb::Instant now) noexcept {
    static_assert(P == ReleasePolicy::OperatorInService,
                  "OperatorRelease needs ReleasePolicy::OperatorInService (a ship image restarts)");
    kb::Outcome result = kb::Outcome::Refused(kb::Status::NotPermitted);
    if (progress_.working && isOverdue(now)) {
      for (std::size_t i = 0U; i < N; ++i) {
        states_[i] = (states_[i] == TargetState::Pending) ? TargetState::Unconfirmed : states_[i];
      }
      progress_.covered = watch_.Seen();
      uncovered_ = false;
      progress_.working = false;
      progress_.overdue = false;
      progress_.unconfirmed = countUnconfirmed();
      progress_.first_target = firstTarget();
      progress_.operator_releases = (progress_.operator_releases == kMaxReleases)
                                        ? kMaxReleases
                                        : static_cast<uint16_t>(progress_.operator_releases + 1U);
      authority_->Release();
      see(now); // a trip since the last Step() holds again before any grant, and is worked next
      result = kb::Outcome::Done(kb::Status::Ok);
    }
    return result;
  }

  /** @brief What the owner context publishes in its status cell. */
  [[nodiscard]] const SafeProgress<R>& Progress() const noexcept {
    return progress_;
  }

  /** @brief Where target `I` is in the current (or last) round. */
  template <std::size_t I>
  [[nodiscard]] TargetState State() const noexcept {
    static_assert(I < N, "no such target");
    return states_[I];
  }

private:
  /// Holds the Authority when a counter moved, and notes the first trip no round covers yet.
  void see(kb::Instant now) noexcept {
    if (watch_.Poll()) {
      authority_->Hold();
      if (!uncovered_) {
        uncovered_ = true;
        uncovered_us_ = now.Us();
      }
    }
  }

  /// Opens a round over every trip seen so far, timed from the first one it covers.
  template <typename X>
  void open(const X& targets) noexcept {
    round_ = watch_.Seen();
    opened_us_ = uncovered_us_;
    uncovered_ = false;
    cursor_ = 0U;
    progress_.working = true;
    for (std::size_t i = 0U; i < N; ++i) {
      states_[i] = targets.Vacuous(i) ? TargetState::VacuousSafe : TargetState::Pending;
    }
  }

  template <typename X>
  void workOne(kb::Instant now, X& targets) noexcept {
    bool worked = false;
    for (std::size_t k = 0U; k < N; ++k) {
      // cursor_ is at most N and k below N, so one wrap is enough (no modulo: N may be 0).
      std::size_t i = cursor_ + k;
      if (i >= N) {
        i -= N;
      }
      if ((!worked) && (states_[i] == TargetState::Pending)) {
        worked = true;
        cursor_ = i + 1U;
        const SafeStep s = targets.StopStep(i, now);
        const bool safe_now = s.done && (s.status == kb::Status::Ok) && s.safe;
        if (safe_now && s.proven) {
          states_[i] = TargetState::Confirmed;
        } else if (safe_now) {
          states_[i] = TargetState::Unconfirmed; // M4: no proof, no confirmation
        } else {
          // Not done, failed or not safe: worked again (M5).
        }
      }
    }
  }

  [[nodiscard]] uint16_t countUnconfirmed() const noexcept {
    uint16_t unconfirmed = 0U;
    for (std::size_t i = 0U; i < N; ++i) {
      unconfirmed =
          static_cast<uint16_t>(unconfirmed + ((states_[i] == TargetState::Unconfirmed) ? 1U : 0U));
    }
    return unconfirmed;
  }

  /// Open round: the first Pending target; finished round: the first Unconfirmed one; else kNone.
  [[nodiscard]] uint8_t firstTarget() const noexcept {
    const TargetState wanted = progress_.working ? TargetState::Pending : TargetState::Unconfirmed;
    uint8_t first = kNone;
    for (std::size_t i = N; i > 0U; --i) {
      first = (states_[i - 1U] == wanted) ? static_cast<uint8_t>(i - 1U) : first;
    }
    return first;
  }

  [[nodiscard]] bool isOverdue(kb::Instant now) const noexcept {
    return progress_.working &&
           (kb::utils::ElapsedUs(now, kb::Instant{opened_us_}) >= deadline_us_);
  }

  template <typename X>
  void closeIfDone(kb::Instant now, const X& targets) noexcept {
    bool pending = false;
    for (std::size_t i = 0U; i < N; ++i) {
      pending = pending || (states_[i] == TargetState::Pending);
    }
    if (!pending) {
      progress_.covered = round_;
      progress_.unconfirmed = countUnconfirmed();
      progress_.working = false;
      if (!uncovered_) {
        authority_->Release();
        see(now); // n1: a trip during the last StopStep() holds again before any grant
      }
      if (uncovered_) {
        open(targets); // the trips that came in during this round
      }
    }
    progress_.overdue = isOverdue(now);
    progress_.first_target = firstTarget();
  }

  /// The progress a worker starts with: no round, and the worker mark set (G5).
  [[nodiscard]] static SafeProgress<R> initialProgress() noexcept {
    SafeProgress<R> p{};
    p.worker = 1U;
    return p;
  }

  static constexpr uint16_t kMaxReleases = 0xFFFFU; ///< The counter saturates, it never wraps.

  SafeTripWatch<R> watch_;
  Authority* authority_;
  uint64_t deadline_us_;
  SafeProgress<R> progress_{initialProgress()};
  std::array<uint32_t, R> round_{};
  std::array<TargetState, N> states_{}; // empty for a context with no target
  uint64_t opened_us_{0U};
  uint64_t uncovered_us_{0U}; ///< When the first trip no open round covers was seen.
  std::size_t cursor_{0U};
  bool uncovered_{false}; ///< A trip was seen that no open round covers.
};

} // namespace kb::runtime

#endif // KB_RUNTIME_SAFE_WORKER_HPP
