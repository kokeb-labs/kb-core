/**
 * @file presence_hub.hpp
 * @brief kb::runtime::PresenceHub: one domain's view of every part, merged from the status cells
 * of its owner contexts and of the peer domains (ADR-0037 point 4), and DomainStatus, the cell the
 * domain's safety context publishes.
 *
 * The hub runs in the safety context and only reads (review finding M7): it reads each owner
 * context's ContextStatus and each peer domain's DomainStatus through a SnapshotReader (which
 * keeps the one copy), ages them on its own clock, and derives the `root` of every Blocked part. A
 * late cell (Stale) still gives its last copy; a silent context or peer (Failed: no new publish
 * for `fail_after_us`) makes its parts read `Probing` with cause `Timeout`, never their last good
 * presence. A hub that starts after a peer stopped (an image restart) shows that peer's last copy
 * as late, not fresh, until it reads Failed: at most `fail_after_us` after the hub's first look.
 * It also assembles the stop state of a SafeLine round from every owner context's progress (M3)
 * and publishes it per requester in the DomainStatus, so a requester in another domain sees its
 * stop confirmed (PeerSafeStatus, review 2 M3).
 *
 * A requester in another image also sees where a late stop is stuck (ADR-0041 point 2, G4 and G5):
 * SafeRound carries `overdue`, the lowest owner context that holds the round back or left a target
 * unconfirmed, and that context's first target. A context whose SafeProgress has no worker mark
 * (it runs no SafeWorker, G5) can never cover a round, so it counts as holding back and overdue at
 * once; a silent context holds back too, without a target. SafeRow() and PeerSafeRow() read it.
 *
 * The safety context publishes Status() into its DomainStatus cell only while its liveness verdict
 * is clean; that cell moving is the domain's heartbeat for its peers. Every domain has an owner
 * context (ADR-0037 point 2); a domain without one would publish no confirmed round.
 *
 * PeerFreshness() and ContextFreshness() say how long a peer domain or an owner context has been
 * silent (ADR-0041 point 4, G9): the age since its sequence last moved and the policy's verdict, so
 * a backstop with its own window does not read the same cells a second time.
 *
 * Readiness() sums up the domain's fitted plant parts (ADR-0041 point 6, G6); a feature part never
 * changes it.
 *
 * Cost: Readiness() is O(parts), called by the application. Refresh() is one cell read per context
 * and peer domain plus O(parts x deps); the other calls read the readers' copies; SafeRow() is
 * O(contexts); the freshness accessors are O(1) and the hub keeps eight bytes more (the time of the
 * last Refresh()). All inline, no lock.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_PRESENCE_HUB_HPP
#define KB_RUNTIME_PRESENCE_HUB_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include "kb/runtime/part_table.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/runtime/snapshot_cell.hpp"
#include "kb/runtime/start_runner.hpp"
#include "kb/utils/presence.hpp"
#include "kb/utils/reading.hpp"
#include "kb/utils/time.hpp"

namespace kb::runtime {

/** @brief The number of domains of table T (domains are dense from 0). */
template <PartTable T>
inline constexpr std::size_t kDomainCountOf = []() consteval {
  std::size_t count = 0U;
  for (const auto& c : T::kContexts) {
    count = (RowOf(c.domain) >= count) ? (RowOf(c.domain) + 1U) : count;
  }
  return count;
}();

/**
 * @brief One SafeLine requester's round as a DomainStatus carries it (eight bytes, no padding).
 */
struct SafeRound {
  uint32_t covered{0U};                ///< The trip count every owner context covered.
  SafeState state{SafeState::Working}; ///< SafeStatus() of that round.
  uint8_t overdue{0U};                 ///< 1: an owner context is late, or has no SafeWorker (G5).
  uint8_t first_context{kNone};        ///< Lowest owner-context row that holds the round back.
  uint8_t first_target{kNone};         ///< That context's first target; kNone when unknown.
};
static_assert(sizeof(SafeRound) == 8U, "a SafeRound has no padding");

/** @brief The age of a cell that never moved, or that does not exist. */
inline constexpr uint64_t kNoAge = std::numeric_limits<uint64_t>::max();

/**
 * @brief How long a cell has been silent and what the hub's policy says of it (ADR-0041 point 4,
 * G9): `age_us` is the time since the cell's sequence last moved, as of the last Refresh().
 */
struct Freshness {
  kb::Quality quality{kb::Quality::Failed}; ///< The hub policy's verdict.
  uint64_t age_us{kNoAge};                  ///< kNoAge: never heard, or no such cell.
};

/** @brief Whether this domain's plant parts are up (ADR-0041 point 6, G6). */
enum class ReadyState : uint8_t {
  Starting, ///< A fitted plant part is still `Probing` or `Blocked`.
  Ready,    ///< Every fitted plant part is `Ok`.
  Degraded, ///< None is starting, and one is `Degraded`, `Absent` or `Faulted`.
};

/**
 * @brief What a domain's safety context publishes: every part as this domain sees it, and per
 * SafeLine requester the trip count every owner context of the domain has covered and where that
 * round is.
 */
template <PartTable T>
struct DomainStatus {
  std::array<PartRow, kPartCountOf<T>> parts{}; ///< Indexed by part; root is a row index.
  std::array<SafeRound, T::kRequesters> safe{}; ///< Per SafeLine requester.
};

/** @brief The presence hub of domain `Self` of table T. */
template <PartTable T, typename T::Domain Self>
class PresenceHub {
public:
  static_assert(IsValid<T>(), "the part table must be valid (dependencies are earlier rows)");
  static_assert(kPartCountOf<T> <= 65536U, "a PartRow names the root row in 16 bits");
  static_assert(kContextCountOf<T> <= 254U, "a SafeRound names a context in a byte, kNone is free");
  using Part = typename T::Part;
  static constexpr std::size_t kRequesters = T::kRequesters;
  static constexpr std::size_t kParts = kPartCountOf<T>;
  static constexpr std::size_t kContexts = kContextCountOf<T>;
  static constexpr std::size_t kDomains = kDomainCountOf<T>;
  using ContextCells = std::array<const SnapshotCell<ContextStatus<T>>*, kContexts>;
  using DomainCells = std::array<const SnapshotCell<DomainStatus<T>>*, kDomains>;

  /**
   * @brief A hub over the status cells of this domain's owner contexts and of the peer domains.
   * A null cell is one this image cannot reach (another domain's context, this domain's own status
   * cell): its parts read `Probing` until they can be read.
   */
  PresenceHub(const ContextCells& contexts, const DomainCells& domains,
              const FreshnessPolicy& policy) noexcept
      : context_readers_(makeReaders(contexts)), domain_readers_(makeReaders(domains)),
        policy_(policy) {}

  /** @brief Reads every cell at `now` and rebuilds the view. */
  void Refresh(kb::Instant now) noexcept {
    for (std::size_t c = 0U; c < kContexts; ++c) {
      static_cast<void>(context_readers_[c].Read(now, policy_)); // kept in the reader
    }
    for (std::size_t d = 0U; d < kDomains; ++d) {
      static_cast<void>(domain_readers_[d].Read(now, policy_));
    }
    for (std::size_t i = 0U; i < kParts; ++i) {
      entries_[i] = entryOf(i);
    }
    refreshed_ = now;
  }

  /**
   * @brief How long peer domain `d` has been silent and the policy's verdict, as of the last
   * Refresh(). The caller compares `age_us` with its own window. A domain with no cell this image
   * can reach (this domain itself, or one never heard) reads `NotYet` with kNoAge; a value outside
   * the table reads `Failed` with kNoAge. Reads no cell.
   */
  [[nodiscard]] Freshness PeerFreshness(typename T::Domain d) const noexcept {
    Freshness f{};
    if (RowOf(d) < kDomains) {
      f = freshnessOf(domain_readers_[RowOf(d)].Last());
    }
    return f;
  }

  /** @brief PeerFreshness() for owner context `c`: the same rules, from its ContextStatus cell. */
  [[nodiscard]] Freshness ContextFreshness(typename T::Context c) const noexcept {
    Freshness f{};
    if (RowOf(c) < kContexts) {
      f = freshnessOf(context_readers_[RowOf(c)].Last());
    }
    return f;
  }

  /**
   * @brief The presence of `p`, with its cause and, for Blocked, its root (NotFitted with cause
   * InvalidArgument for a value outside the table).
   */
  [[nodiscard]] PresenceEntry<Part> Entry(Part p) const noexcept {
    PresenceEntry<Part> e = makeEntry(p, Presence::NotFitted, kb::Status::InvalidArgument, 0U);
    if (RowOf(p) < kParts) {
      e = entries_[RowOf(p)];
    }
    return e;
  }

  /** @brief Every part's presence (what a StartRunner's Step() takes). */
  [[nodiscard]] std::array<Presence, kParts> Presences() const noexcept {
    std::array<Presence, kParts> out{};
    for (std::size_t i = 0U; i < kParts; ++i) {
      out[i] = entries_[i].presence;
    }
    return out;
  }

  /**
   * @brief Where this domain's start is, from its fitted plant parts only (a kind that is not
   * `Feature` counts as a plant part, the safe reading) (a `Feature` part and a
   * `NotFitted` part never change it): Starting while one is Probing or Blocked, Ready when all are
   * Ok, Degraded otherwise. Whether the start failed stays the entry code's answer (fatal parts are
   * checked once). Reads the last Refresh(); O(parts), for the application, not for every step.
   */
  [[nodiscard]] ReadyState Readiness() const noexcept {
    bool starting = false;
    bool degraded = false;
    for (std::size_t i = 0U; i < kParts; ++i) {
      const Presence p = entries_[i].presence;
      if ((T::kParts[i].kind != PartKind::Feature) && (DomainOf<T>(T::kParts[i].part) == Self) &&
          (p != Presence::NotFitted)) {
        starting = starting || (p == Presence::Probing) || (p == Presence::Blocked);
        degraded = degraded || (p != Presence::Ok);
      }
    }
    ReadyState state = ReadyState::Ready;
    if (starting) {
      state = ReadyState::Starting;
    } else if (degraded) {
      state = ReadyState::Degraded;
    } else {
      // Every fitted plant part is Ok.
    }
    return state;
  }

  /** @brief The parts of `required` that are not usable (an application refuses that mode). */
  [[nodiscard]] PartSet<Part, kParts> Missing(
      const PartSet<Part, kParts>& required) const noexcept {
    PartSet<Part, kParts> out{};
    for (std::size_t i = 0U; i < kParts; ++i) {
      const Part p = T::kParts[i].part;
      if (required.Contains(p) && (!IsUsable(entries_[i].presence))) {
        static_cast<void>(out.Insert(p));
      }
    }
    return out;
  }

  /** @brief Where round `round` of SafeLine requester `requester` of this domain is. A silent
   * owner context reads Working. */
  [[nodiscard]] SafeState SafeStatus(std::size_t requester, uint32_t round) const noexcept {
    SafeState state = SafeState::Safe;
    for (std::size_t c = 0U; c < kContexts; ++c) {
      if (isOwnerHere(c)) {
        const kb::Reading<ContextStatus<T>>& ctx = context_readers_[c].Last();
        const SafeState here =
            heard(ctx) ? SafeStateOf(ctx.value.safe, requester, round) : SafeState::Working;
        state = CombineSafe(state, here);
      }
    }
    return state;
  }

  /**
   * @brief Where round `round` of SafeLine requester `requester` of domain `domain` is: this
   * domain's own SafeStatus(), or what a peer published in its DomainStatus (Working while the
   * peer has not covered the round, is silent, or the requester does not exist).
   */
  [[nodiscard]] SafeState PeerSafeStatus(typename T::Domain domain, std::size_t requester,
                                         uint32_t round) const noexcept {
    SafeState state = SafeState::Working;
    if (domain == Self) {
      state = SafeStatus(requester, round);
    } else if (RowOf(domain) >= kDomains) {
      // No such domain.
    } else {
      const kb::Reading<DomainStatus<T>>& peer = domain_readers_[RowOf(domain)].Last();
      if (heard(peer) && (requester < kRequesters) &&
          (WrapDiff(peer.value.safe[requester].covered, round) >= 0)) {
        state = peer.value.safe[requester].state;
      }
    }
    return state;
  }

  /**
   * @brief Where the stop of SafeLine requester `requester` of this domain is stuck: the round
   * every heard owner context covered, its state, whether an owner context is late (or has no
   * SafeWorker) and the lowest context and its first target that hold it back or left a target
   * unconfirmed. A requester that does not exist reads Working, nothing else known.
   */
  [[nodiscard]] SafeRound SafeRow(std::size_t requester) const noexcept {
    SafeRound row{};
    if (requester < kRequesters) {
      row.covered = coveredByAll(requester);
      row.state = SafeStatus(requester, row.covered);
      bool found = false;
      for (std::size_t c = 0U; c < kContexts; ++c) {
        if (isOwnerHere(c)) {
          const kb::Reading<ContextStatus<T>>& ctx = context_readers_[c].Last();
          const bool silent = !heard(ctx);
          const bool no_worker = (!silent) && (ctx.value.safe.worker == 0U);
          const bool working = (!silent) && ctx.value.safe.working;
          const bool unconfirmed = (!silent) && (row.state == SafeState::Unconfirmed) &&
                                   (ctx.value.safe.unconfirmed != 0U);
          const bool late = no_worker || (working && ctx.value.safe.overdue);
          row.overdue = late ? 1U : row.overdue;
          if ((!found) && (silent || no_worker || working || unconfirmed)) {
            found = true;
            row.first_context = static_cast<uint8_t>(c);
            row.first_target = silent ? kNone : ctx.value.safe.first_target;
          }
        }
      }
    }
    return row;
  }

  /**
   * @brief SafeRow() of `domain`: this domain's own, or what a peer published (a default row,
   * Working, while the peer is silent, or the domain or requester does not exist).
   */
  [[nodiscard]] SafeRound PeerSafeRow(typename T::Domain domain,
                                      std::size_t requester) const noexcept {
    SafeRound row{};
    if (domain == Self) {
      row = SafeRow(requester);
    } else if (RowOf(domain) >= kDomains) {
      // No such domain.
    } else {
      const kb::Reading<DomainStatus<T>>& peer = domain_readers_[RowOf(domain)].Last();
      if (heard(peer) && (requester < kRequesters)) {
        row = peer.value.safe[requester];
      }
    }
    return row;
  }

  /** @brief How many heard owner contexts of this domain publish no SafeWorker mark (G5). */
  [[nodiscard]] std::size_t ContextsWithoutWorker() const noexcept {
    std::size_t count = 0U;
    for (std::size_t c = 0U; c < kContexts; ++c) {
      const kb::Reading<ContextStatus<T>>& ctx = context_readers_[c].Last();
      count += (isOwnerHere(c) && heard(ctx) && (ctx.value.safe.worker == 0U)) ? 1U : 0U;
    }
    return count;
  }

  /** @brief What the safety context publishes into this domain's DomainStatus cell. */
  [[nodiscard]] DomainStatus<T> Status() const noexcept {
    DomainStatus<T> s{};
    for (std::size_t i = 0U; i < kParts; ++i) {
      s.parts[i] = toRow(entries_[i]);
    }
    for (std::size_t r = 0U; r < kRequesters; ++r) {
      s.safe[r] = SafeRow(r);
    }
    return s;
  }

private:
  template <typename Cell, std::size_t N>
  [[nodiscard]] static std::array<SnapshotReader<Cell>, N> makeReaders(
      const std::array<const SnapshotCell<Cell>*, N>& cells) noexcept {
    return makeReadersAt(cells, std::make_index_sequence<N>{});
  }

  template <typename Cell, std::size_t N, std::size_t... I>
  [[nodiscard]] static std::array<SnapshotReader<Cell>, N> makeReadersAt(
      const std::array<const SnapshotCell<Cell>*, N>& cells, std::index_sequence<I...>) noexcept {
    return {SnapshotReader<Cell>{cells[I]}...};
  }

  [[nodiscard]] static constexpr bool isOwnerHere(std::size_t c) noexcept {
    return (T::kContexts[c].domain == Self) && (!T::kContexts[c].safety);
  }

  /// Requester r's trip count that every heard owner context of this domain covered (the earliest
  /// of their counts, wrap-safe). A silent context makes SafeStatus() of it read Working.
  [[nodiscard]] uint32_t coveredByAll(std::size_t r) const noexcept {
    uint32_t covered = 0U;
    bool first = true;
    for (std::size_t c = 0U; c < kContexts; ++c) {
      const kb::Reading<ContextStatus<T>>& ctx = context_readers_[c].Last();
      if (isOwnerHere(c) && heard(ctx)) {
        const uint32_t here = ctx.value.safe.covered[r];
        covered = (first || (WrapDiff(here, covered) < 0)) ? here : covered;
        first = false;
      }
    }
    return covered;
  }

  [[nodiscard]] static constexpr PresenceEntry<Part> makeEntry(Part p, Presence presence,
                                                               kb::Status cause,
                                                               uint32_t detail) noexcept {
    PresenceEntry<Part> e{};
    e.part = p;
    e.presence = presence;
    e.cause = cause;
    e.detail = detail;
    e.root = p;
    return e;
  }

  [[nodiscard]] PresenceEntry<Part> entryOf(std::size_t i) const noexcept {
    const auto& spec = T::kParts[i];
    const std::size_t c = RowOf(spec.owner);
    const std::size_t d = RowOf(DomainOf<T>(spec.part));
    const kb::Reading<DomainStatus<T>>& peer = domain_readers_[d].Last();
    PresenceEntry<Part> e = makeEntry(spec.part, Presence::Probing, silentCause(peer), 0U);
    if ((d == RowOf(Self)) && spec.fatal) {
      e = makeEntry(spec.part, Presence::Ok, kb::Status::Ok, 0U); // checked at start
    } else if (d == RowOf(Self)) {
      e = fromContext(i, context_readers_[c].Last());
    } else if (heard(peer)) {
      e = fromPeer(i, peer.value.parts[i]); // the peer's own view, root included
    } else {
      // A silent peer: Probing, with why.
    }
    return e;
  }

  /// A row as a DomainStatus carries it: the part is the index, the root a row index.
  [[nodiscard]] static constexpr PartRow toRow(const PresenceEntry<Part>& e) noexcept {
    PartRow row{};
    row.presence = e.presence;
    row.cause = e.cause;
    row.root = static_cast<uint16_t>(RowOf(e.root));
    row.detail = e.detail;
    return row;
  }

  /// Row i of a peer's DomainStatus. A root outside the table (a peer of another table version)
  /// names the part itself.
  [[nodiscard]] static constexpr PresenceEntry<Part> fromPeer(std::size_t i,
                                                              const PartRow& row) noexcept {
    PresenceEntry<Part> e = makeEntry(T::kParts[i].part, row.presence, row.cause, row.detail);
    if (row.root < kParts) {
      e.root = T::kParts[row.root].part;
    }
    return e;
  }

  [[nodiscard]] PresenceEntry<Part> fromContext(
      std::size_t i, const kb::Reading<ContextStatus<T>>& ctx) const noexcept {
    const Part p = T::kParts[i].part;
    PresenceEntry<Part> e = makeEntry(p, Presence::Probing, silentCause(ctx), 0U);
    if (heard(ctx)) {
      const PartRow& row = ctx.value.rows[i];
      e = makeEntry(p, row.presence, row.cause, row.detail);
      if (row.presence == Presence::Blocked) {
        e.root = rootOf(i);
      }
    }
    return e;
  }

  /// The first part of the chain that is not Blocked (dependencies are earlier rows, already set).
  [[nodiscard]] Part rootOf(std::size_t i) const noexcept {
    const auto& spec = T::kParts[i];
    Part root = spec.part;
    bool found = false;
    for (std::size_t k = 0U; k < spec.dep_count; ++k) {
      const PresenceEntry<Part>& dep = entries_[RowOf(spec.deps[k])]; // an earlier row (IsValid)
      if ((!found) && (!IsUsable(dep.presence))) {
        found = true;
        root = (dep.presence == Presence::Blocked) ? dep.root : dep.part;
      }
    }
    return root;
  }

  template <typename V>
  [[nodiscard]] Freshness freshnessOf(const kb::Reading<V>& r) const noexcept {
    Freshness f{};
    f.quality = r.quality;
    if (r.quality != kb::Quality::NotYet) {
      f.age_us = kb::utils::ElapsedUs(refreshed_, kb::Instant{r.sampled_at_us});
    }
    return f;
  }

  /// True when a cell's copy may be used: fresh, or late but not yet silent.
  template <typename V>
  [[nodiscard]] static constexpr bool heard(const kb::Reading<V>& r) noexcept {
    return (r.quality == kb::Quality::Ok) || (r.quality == kb::Quality::Stale);
  }

  template <typename V>
  [[nodiscard]] static constexpr kb::Status silentCause(const kb::Reading<V>& r) noexcept {
    return (r.quality == kb::Quality::NotYet) ? kb::Status::NotReady : kb::Status::Timeout;
  }

  std::array<SnapshotReader<ContextStatus<T>>, kContexts> context_readers_;
  std::array<SnapshotReader<DomainStatus<T>>, kDomains> domain_readers_;
  FreshnessPolicy policy_;
  kb::Instant refreshed_{}; ///< `now` of the last Refresh(); the ages are measured to it.
  std::array<PresenceEntry<Part>, kParts> entries_{};
};

/**
 * @brief Host-test helper (ADR-0041 point 2, G5): true when every owner context of the hub's domain
 * that the hub has heard publishes the SafeWorker mark. A HAL calls
 * it after stepping its composition, as `KB_CHECK(ExpectEveryOwnerContextHasWorker(hub))`.
 */
template <PartTable T, typename T::Domain Self>
[[nodiscard]] bool ExpectEveryOwnerContextHasWorker(const PresenceHub<T, Self>& hub) noexcept {
  return hub.ContextsWithoutWorker() == 0U;
}

} // namespace kb::runtime

#endif // KB_RUNTIME_PRESENCE_HUB_HPP
