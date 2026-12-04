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
 * The safety context publishes Status() into its DomainStatus cell only while its liveness verdict
 * is clean; that cell moving is the domain's heartbeat for its peers. Every domain has an owner
 * context (ADR-0037 point 2); a domain without one would publish no confirmed round.
 *
 * Cost: Refresh() is one cell read per context and peer domain plus O(parts x deps); the other
 * calls read the readers' copies. All inline, no lock.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_PRESENCE_HUB_HPP
#define KB_RUNTIME_PRESENCE_HUB_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "kb/runtime/part_table.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/runtime/snapshot_cell.hpp"
#include "kb/runtime/start_runner.hpp"
#include "kb/utils/presence.hpp"
#include "kb/utils/reading.hpp"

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
 * @brief What a domain's safety context publishes: every part as this domain sees it, and per
 * SafeLine requester the trip count every owner context of the domain has covered and where that
 * round is.
 */
/** @brief One SafeLine requester's round as a DomainStatus carries it (eight bytes, no padding). */
struct SafeRound {
  uint32_t covered{0U};                ///< The trip count every owner context covered.
  SafeState state{SafeState::Working}; ///< SafeStatus() of that round.
  std::array<uint8_t, 3U> reserved{};  ///< Explicit, so the row has no padding; always 0.
};
static_assert(sizeof(SafeRound) == 8U, "a SafeRound has no padding");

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

  /** @brief What the safety context publishes into this domain's DomainStatus cell. */
  [[nodiscard]] DomainStatus<T> Status() const noexcept {
    DomainStatus<T> s{};
    for (std::size_t i = 0U; i < kParts; ++i) {
      s.parts[i] = toRow(entries_[i]);
    }
    for (std::size_t r = 0U; r < kRequesters; ++r) {
      s.safe[r].covered = coveredByAll(r);
      s.safe[r].state = SafeStatus(r, s.safe[r].covered);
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
  std::array<PresenceEntry<Part>, kParts> entries_{};
};

} // namespace kb::runtime

#endif // KB_RUNTIME_PRESENCE_HUB_HPP
