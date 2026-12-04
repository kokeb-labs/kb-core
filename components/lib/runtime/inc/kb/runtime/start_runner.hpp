/**
 * @file start_runner.hpp
 * @brief kb::runtime::StartRunner: starts, watches and re-probes the parts one owner context owns
 * (ADR-0037 point 4, review finding B3), and ContextStatus, the cell an owner context publishes.
 *
 * Each part of the context goes through five states:
 *
 * | State | Leaves when |
 * | --- | --- |
 * | NotFitted | never (the board description says it is not there) |
 * | Blocked | every dependency is usable: to Probing |
 * | Probing | the probe is Ready: to Serving; it failed or its budget ran out: to Backoff |
 * | Serving | its live presence is Faulted or Absent: to Backoff; a dependency is lost: to Blocked
 * | | Backoff | the wait is over (it doubles up to the ceiling): to Probing |
 *
 * Every entry to Probing calls BeginProbe(), so an attempt never reuses a cursor or a cached
 * result from an earlier one (B3); a part is probed again for ever, never given up. `Busy` and
 * `Timeout` from one probe step are retried within the attempt, and the attempt's budget still
 * ends it, so a part that only ever answers Busy cannot stay Probing for ever. A failed probe that
 * reports `Ok` (a binding bug) is shown `Faulted` with cause `Fault`. Fatal parts are not run
 * here: the entry code checks them once at start.
 *
 * The budget (`budget_ms`) is the part's own probing effort, not wall time (review 2 B2): each
 * Probe() call costs one step period of the owner context (`period_us` in its ContextSpec, which
 * must be set), and a turn that finds the budget spent ends the attempt without a call. Turns are
 * shared round-robin, so with K parts probing a part gets every K-th step; charging wall time
 * made parts that started together time out together, back off together and never start. A late
 * or stalled step costs nothing extra. Parts that back off together stay in step, which only
 * shares turns: each still gets its full budget, so no stagger is added.
 *
 * Step() makes at most one Probe() call (one bus transaction), round-robin over the probing parts;
 * everything else it does is bookkeeping and Live() calls (no I/O). Cost: O(parts) per step,
 * inline, no lock.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_START_RUNNER_HPP
#define KB_RUNTIME_START_RUNNER_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/part_table.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/utils/presence.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"

namespace kb::runtime {

/**
 * @brief One part's presence as a cell carries it (ContextStatus and DomainStatus). Eight bytes,
 * every one a field, so the row is kb::utils::PaddingFree and its layout is the same in every
 * image. The part is the row's index, never a field.
 */
struct PartRow {
  Presence presence{Presence::NotFitted}; ///< Its presence.
  kb::Status cause{kb::Status::Ok};       ///< Why it is not Ok.
  uint16_t root{0U};   ///< For Blocked in a DomainStatus: the row of the chain's root. 0 elsewhere.
  uint32_t detail{0U}; ///< The driver's code.
};
static_assert(sizeof(PartRow) == 8U, "a PartRow is four fields in eight bytes, no padding");

/**
 * @brief What one owner context publishes each step: the presence of its parts (other rows unused)
 * and its stage-2 progress. Its sequence moving is also the context's heartbeat.
 */
template <PartTable T>
struct ContextStatus {
  std::array<PartRow, kPartCountOf<T>> rows{}; ///< Indexed by part; only this context's rows.
  SafeProgress<T::kRequesters> safe{};         ///< Its SafeWorker's progress.
};

/** @brief Where the runner has a part. */
enum class RunState : uint8_t { NotFitted, Blocked, Probing, Serving, Backoff };

/**
 * @brief The start runner of owner context `Ctx`: one per context, stepped only by that context.
 * @tparam T The HAL's part table. @tparam Ctx The context whose parts it runs.
 */
template <PartTable T, typename T::Context Ctx>
class StartRunner {
public:
  static_assert(IsValid<T>(), "the part table must be valid (dependencies are earlier rows)");
  static_assert(T::kContexts[static_cast<std::size_t>(Ctx)].period_us != 0U,
                "the owner context must declare its step period: a probe turn costs one period");
  using Part = typename T::Part;
  static constexpr std::size_t kParts = kPartCountOf<T>;

  constexpr StartRunner() noexcept = default;

  /**
   * @brief One step at `now`. `presence` is every part's presence as the domain's presence hub
   * last saw it (for the dependencies).
   */
  template <typename Targets>
    requires PartTargets<Targets, Part>
  void Step(kb::Instant now, const std::array<Presence, kParts>& presence,
            Targets& targets) noexcept {
    if (!started_) {
      begin(targets);
    }
    for (std::size_t i = 0U; i < kParts; ++i) {
      if (runs(i)) {
        advance(i, now, presence, targets);
      }
    }
    probeOne(now, targets);
  }

  /** @brief The rows to publish (this context's parts; other rows NotFitted). */
  [[nodiscard]] std::array<PartRow, kParts> Rows() const noexcept {
    std::array<PartRow, kParts> out{};
    for (std::size_t i = 0U; i < kParts; ++i) {
      out[i] = rows_[i].shown;
    }
    return out;
  }

  /** @brief Where the runner has part `p` (NotFitted for a value outside the table). */
  [[nodiscard]] RunState State(Part p) const noexcept {
    return (RowOf(p) < kParts) ? rows_[RowOf(p)].state : RunState::NotFitted;
  }

private:
  struct Row {
    RunState state{RunState::NotFitted};
    PartRow shown{};
    uint64_t spent_us{0U};     ///< Probing: one step period per Probe() call of this attempt.
    kb::utils::Deadline retry; ///< Backoff: when the wait ends.
    uint32_t backoff_ms{0U};
  };

  [[nodiscard]] static constexpr bool owned(std::size_t i) noexcept {
    return T::kParts[i].owner == Ctx;
  }

  [[nodiscard]] bool runs(std::size_t i) const noexcept {
    return owned(i) && (!T::kParts[i].fatal) && (rows_[i].state != RunState::NotFitted);
  }

  template <typename Targets>
  void begin(Targets& targets) noexcept {
    started_ = true;
    for (std::size_t i = 0U; i < kParts; ++i) {
      const Part p = T::kParts[i].part;
      if (!owned(i)) {
        // Another context's part.
      } else if (T::kParts[i].fatal) {
        rows_[i].state = RunState::Serving; // checked at start: the context runs, so it passed
        rows_[i].shown.presence = Presence::Ok;
      } else if (!targets.Fitted(p)) {
        rows_[i].state = RunState::NotFitted;
        rows_[i].shown.presence = Presence::NotFitted;
      } else {
        rows_[i].state = RunState::Blocked;
        rows_[i].shown.presence = Presence::Blocked;
        rows_[i].backoff_ms = T::kParts[i].backoff_ms;
      }
    }
  }

  [[nodiscard]] static bool depsUsable(std::size_t i,
                                       const std::array<Presence, kParts>& presence) noexcept {
    bool ok = true;
    const auto& spec = T::kParts[i];
    for (std::size_t d = 0U; d < spec.dep_count; ++d) {
      ok = ok && IsUsable(presence[RowOf(spec.deps[d])]); // an earlier row (IsValid)
    }
    return ok;
  }

  template <typename Targets>
  void advance(std::size_t i, kb::Instant now, const std::array<Presence, kParts>& presence,
               Targets& targets) noexcept {
    Row& row = rows_[i];
    const Part p = T::kParts[i].part;
    const bool deps = depsUsable(i, presence);
    if (!deps) {
      row.state = RunState::Blocked;
      row.shown = makeRow(Presence::Blocked, kb::Status::NotReady, 0U);
    } else if (row.state == RunState::Blocked) {
      enterProbing(row, p, targets);
    } else if (row.state == RunState::Serving) {
      const Presence live = targets.Live(p);
      if ((live == Presence::Faulted) || (live == Presence::Absent)) {
        enterBackoff(row, i, now, makeRow(live, kb::Status::Fault, 0U));
      } else {
        row.shown = makeRow(live, kb::Status::Ok, 0U);
      }
    } else if ((row.state == RunState::Backoff) && row.retry.Expired(now)) {
      enterProbing(row, p, targets);
    } else {
      // Waiting, or probing (its budget is charged per turn, in probeOne).
    }
  }

  template <typename Targets>
  void probeOne(kb::Instant now, Targets& targets) noexcept {
    bool probed = false;
    for (std::size_t k = 0U; k < kParts; ++k) {
      const std::size_t i = (cursor_ + k) % kParts;
      if ((!probed) && runs(i) && (rows_[i].state == RunState::Probing)) {
        probed = true;
        cursor_ = i + 1U;
        takeTurn(i, now, targets);
      }
    }
  }

  /// Part i's turn: one Probe() call, charged one step period, while its budget lasts (B2).
  template <typename Targets>
  void takeTurn(std::size_t i, kb::Instant now, Targets& targets) noexcept {
    Row& row = rows_[i];
    if (row.spent_us >= (static_cast<uint64_t>(T::kParts[i].budget_ms) * 1000U)) {
      enterBackoff(row, i, now, makeRow(Presence::Absent, kb::Status::Timeout, 0U));
    } else {
      row.spent_us += kPeriodUs;
      handleProbe(i, now, targets.Probe(T::kParts[i].part, now), targets);
    }
  }

  template <typename Targets>
  void handleProbe(std::size_t i, kb::Instant now, const ProbeStep& s, Targets& targets) noexcept {
    Row& row = rows_[i];
    const bool retry = (s.status == kb::Status::Busy) || (s.status == kb::Status::Timeout);
    // A failure that reports Ok is a binding bug: shown as a fault, never as Probing (m5).
    const kb::Status cause = (s.status == kb::Status::Ok) ? kb::Status::Fault : s.status;
    if (s.state == ProbeState::Ready) {
      row.state = RunState::Serving;
      row.backoff_ms = T::kParts[i].backoff_ms;
      row.shown = makeRow(targets.Live(T::kParts[i].part), kb::Status::Ok, 0U);
    } else if ((s.state == ProbeState::Failed) && (!retry)) {
      enterBackoff(row, i, now, makeRow(PresenceFromFailure(cause), cause, s.detail));
    } else {
      // Working, or Busy / Timeout: try again at its next turn within the attempt's budget.
    }
  }

  template <typename Targets>
  static void enterProbing(Row& row, Part p, Targets& targets) noexcept {
    targets.BeginProbe(p); // every attempt starts from scratch (B3)
    row.state = RunState::Probing;
    row.spent_us = 0U;
    row.shown = makeRow(Presence::Probing, kb::Status::NotReady, 0U);
  }

  static void enterBackoff(Row& row, std::size_t i, kb::Instant now,
                           const PartRow& shown) noexcept {
    row.state = RunState::Backoff;
    row.shown = shown;
    row.retry = kb::utils::Deadline::After(now, kb::Milliseconds{row.backoff_ms});
    const uint32_t doubled = row.backoff_ms * 2U;
    row.backoff_ms =
        (doubled > T::kParts[i].backoff_max_ms) ? T::kParts[i].backoff_max_ms : doubled;
  }

  [[nodiscard]] static constexpr PartRow makeRow(Presence presence, kb::Status cause,
                                                 uint32_t detail) noexcept {
    PartRow r{};
    r.presence = presence;
    r.cause = cause;
    r.detail = detail;
    return r;
  }

  static constexpr uint64_t kPeriodUs = T::kContexts[static_cast<std::size_t>(Ctx)].period_us;

  std::array<Row, kParts> rows_{};
  std::size_t cursor_{0U};
  bool started_{false};
};

} // namespace kb::runtime

#endif // KB_RUNTIME_START_RUNNER_HPP
