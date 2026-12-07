/**
 * @file part_table.hpp
 * @brief The HAL's part and context tables, their compile-time rules, the PartTargets contract and
 * the presence mappings (ADR-0037 point 4, review findings B3 and M10).
 *
 * A HAL describes its parts and contexts as `constexpr` data; nothing in kb::runtime names a core,
 * a product or a part (M10):
 *
 * @code
 * struct Table {
 *   using Part = MyPart;          // enum class, dense from 0
 *   using Context = MyContext;    // enum class, dense from 0
 *   using Domain = MyDomain;      // enum class, dense from 0
 *   static constexpr std::size_t kRequesters = 2U;  // SafeLine requesters per domain
 *   static constexpr std::array<kb::runtime::PartSpec<Part, Context>, 5> kParts{...};
 *   static constexpr std::array<kb::runtime::ContextSpec<Context, Domain>, 3> kContexts{...};
 * };
 * static_assert(kb::runtime::IsValid<Table>());  // each broken rule fails with its own message
 * @endcode
 *
 * One part per chip by default. Only `fatal` parts stop a start: the entry code checks them once
 * (a shared region, a clock), and the runner never probes them. Every other part starts, fails,
 * backs off and is probed again for ever; the application refuses the modes whose parts are
 * missing.
 *
 * A part is a `Plant` (default) or a `Feature` (ADR-0041 point 6): a feature is optional, never
 * fatal, and no plant part depends on it, so a missing feature cannot hide a plant part behind
 * `Blocked`.
 *
 * Cost: everything here is compile time (`PartSpec` grows from 20 to 24 bytes, in flash), except
 * the two Presence mappings (a switch each).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_PART_TABLE_HPP
#define KB_RUNTIME_PART_TABLE_HPP

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "kb/handlers/common/types.hpp"
#include "kb/utils/presence.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"

namespace kb::runtime {

/** @brief The most dependencies a part lists. */
inline constexpr std::size_t kMaxDeps = 4U;

/**
 * @brief What a part is for (ADR-0041 point 6, G6). A `Plant` part is what the product needs to run
 * (a bus, a sensor, an actuator driver); a `Feature` part is an optional extra whose absence only
 * costs the feature. `PresenceHub::Readiness()` looks at plant parts only.
 */
enum class PartKind : uint8_t {
  Plant = 0,   ///< Needed to run: it counts in Readiness().
  Feature = 1, ///< Optional: never changes Readiness(); no plant part may depend on it.
};

/** @brief One part of the table. */
template <typename Part, typename Context>
struct PartSpec {
  Part part{};                       ///< The part (its row is static_cast<size_t>(part)).
  Context owner{};                   ///< The only context that probes and serves it.
  bool fatal{false};                 ///< Checked once at start by the entry code; never probed.
  std::array<Part, kMaxDeps> deps{}; ///< Its dependencies (the first dep_count), all needed.
  uint8_t dep_count{0U};             ///< How many of `deps` are used.
  uint32_t budget_ms{100U};          ///< One attempt's probing effort: a call costs a step period.
  uint32_t backoff_ms{100U};         ///< The first wait before a re-probe; doubles each time.
  uint32_t backoff_max_ms{5000U};    ///< The longest wait before a re-probe.
  PartKind kind{PartKind::Plant};    ///< Plant (default) or Feature (G6); a fatal part is a Plant.
};

/** @brief One context of the table: the domain's safety context or an owner context. */
template <typename Context, typename Domain>
struct ContextSpec {
  Context context{};      ///< The context (its row is static_cast<size_t>(context)).
  Domain domain{};        ///< The domain it belongs to.
  bool safety{false};     ///< The domain's safety context: no bus, owns only fatal parts.
  int8_t core{-1};        ///< The core it is pinned to (-1: no affinity).
  uint32_t priority{0U};  ///< Its thread priority (kb::rtos).
  uint32_t period_us{0U}; ///< Its step period (an owner context with a StartRunner must set it).
};

/** @brief What a HAL's table type provides (see the file comment). */
template <typename T>
concept PartTable = std::is_enum_v<typename T::Part> && std::is_enum_v<typename T::Context> &&
                    std::is_enum_v<typename T::Domain> &&
                    std::same_as<std::remove_cv_t<decltype(T::kRequesters)>, std::size_t> &&
                    std::same_as<typename std::remove_cvref_t<decltype(T::kParts)>::value_type,
                                 PartSpec<typename T::Part, typename T::Context>> &&
                    std::same_as<typename std::remove_cvref_t<decltype(T::kContexts)>::value_type,
                                 ContextSpec<typename T::Context, typename T::Domain>>;

/** @brief The number of parts of table T. */
template <PartTable T>
inline constexpr std::size_t kPartCountOf = T::kParts.size();

/** @brief The number of contexts of table T. */
template <PartTable T>
inline constexpr std::size_t kContextCountOf = T::kContexts.size();

/** @brief The row of an enum value (parts, contexts and domains are dense from 0). */
template <typename E>
  requires std::is_enum_v<E>
[[nodiscard]] constexpr std::size_t RowOf(E e) noexcept {
  return static_cast<std::size_t>(e);
}

/** @brief The domain that owns part `p`. */
template <PartTable T>
[[nodiscard]] constexpr typename T::Domain DomainOf(typename T::Part p) noexcept {
  return T::kContexts[RowOf(T::kParts[RowOf(p)].owner)].domain;
}

namespace detail {

template <PartTable T>
[[nodiscard]] consteval bool RowsInOrder() noexcept {
  bool ok = kPartCountOf<T> >= 1U; // a part's owner must be listed, so a context exists too
  for (std::size_t i = 0U; i < kPartCountOf<T>; ++i) {
    ok = ok && (RowOf(T::kParts[i].part) == i) && (RowOf(T::kParts[i].owner) < kContextCountOf<T>);
  }
  for (std::size_t c = 0U; c < kContextCountOf<T>; ++c) {
    ok = ok && (RowOf(T::kContexts[c].context) == c);
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool DepsEarlier() noexcept {
  bool ok = true;
  for (std::size_t i = 0U; i < kPartCountOf<T>; ++i) {
    const auto& p = T::kParts[i];
    ok = ok && (p.dep_count <= kMaxDeps);
    for (std::size_t d = 0U; ok && (d < p.dep_count); ++d) {
      ok = RowOf(p.deps[d]) < i;
    }
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool DepsInDomain() noexcept {
  bool ok = DepsEarlier<T>() && RowsInOrder<T>();
  for (std::size_t i = 0U; ok && (i < kPartCountOf<T>); ++i) {
    const auto& p = T::kParts[i];
    for (std::size_t d = 0U; ok && (d < p.dep_count); ++d) {
      ok = DomainOf<T>(p.deps[d]) == DomainOf<T>(p.part);
    }
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool FatalOnFatal() noexcept {
  bool ok = DepsEarlier<T>();
  for (std::size_t i = 0U; ok && (i < kPartCountOf<T>); ++i) {
    const auto& p = T::kParts[i];
    for (std::size_t d = 0U; ok && (d < p.dep_count); ++d) {
      ok = (!p.fatal) || T::kParts[RowOf(p.deps[d])].fatal;
    }
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool FatalIsPlant() noexcept {
  bool ok = true;
  for (std::size_t i = 0U; i < kPartCountOf<T>; ++i) {
    const auto& p = T::kParts[i];
    ok = ok && ((!p.fatal) || (p.kind == PartKind::Plant));
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool PlantNotOnFeature() noexcept {
  bool ok = DepsEarlier<T>();
  for (std::size_t i = 0U; ok && (i < kPartCountOf<T>); ++i) {
    const auto& p = T::kParts[i];
    for (std::size_t d = 0U; ok && (d < p.dep_count); ++d) {
      ok = (p.kind != PartKind::Plant) || (T::kParts[RowOf(p.deps[d])].kind == PartKind::Plant);
    }
  }
  return ok;
}

template <PartTable T>
[[nodiscard]] consteval bool SafetyOwnsOnlyFatal() noexcept {
  bool ok = RowsInOrder<T>();
  for (std::size_t i = 0U; ok && (i < kPartCountOf<T>); ++i) {
    const auto& p = T::kParts[i];
    ok = (!T::kContexts[RowOf(p.owner)].safety) || p.fatal;
  }
  return ok;
}

} // namespace detail

/** @brief Instantiating it checks every rule of table T; each broken rule names itself. */
template <PartTable T>
struct CheckedTable {
  static_assert(detail::RowsInOrder<T>(),
                "part table: each part and context once, in enum order, owned by a listed context");
  static_assert(detail::DepsEarlier<T>(),
                "part table: a dependency must be listed before the part that needs it");
  static_assert(detail::DepsInDomain<T>(),
                "part table: a dependency must be owned in the same domain as the part");
  static_assert(detail::FatalOnFatal<T>(),
                "part table: a fatal part may depend only on fatal parts");
  static_assert(detail::FatalIsPlant<T>(),
                "part table: a fatal part must be a Plant, not a Feature");
  static_assert(detail::PlantNotOnFeature<T>(),
                "part table: a Plant part may not depend on a Feature part");
  static_assert(detail::SafetyOwnsOnlyFatal<T>(),
                "part table: the safety context owns no bus, so it owns only fatal parts");
  static constexpr bool kValid = true;
};

/** @brief True for a valid table; a broken rule is a compile error naming the rule. */
template <PartTable T>
[[nodiscard]] consteval bool IsValid() noexcept {
  return CheckedTable<T>::kValid;
}

/** @brief Where one probe step left a part. */
enum class ProbeState : uint8_t {
  Working = 0, ///< Not finished: call Probe() again next step.
  Ready = 1,   ///< Found and started: the part serves.
  Failed = 2,  ///< This attempt failed with `status` (Busy and Timeout are retried).
};

/** @brief The answer of one PartTargets::Probe() call (at most one bus transaction). */
struct ProbeStep {
  ProbeState state{ProbeState::Working};
  kb::Status status{kb::Status::Ok}; ///< Why it failed (Failed only).
  uint32_t detail{0U};               ///< The driver's code (Failed only).
};

/** @brief A ProbeStep with `state`, and for Failed its `status` and `detail`. */
[[nodiscard]] constexpr ProbeStep MakeProbeStep(ProbeState state,
                                                kb::Status status = kb::Status::Ok,
                                                uint32_t detail = 0U) noexcept {
  ProbeStep s{};
  s.state = state;
  s.status = status;
  s.detail = detail;
  return s;
}

/**
 * @brief What the start runner calls on the HAL's parts. Static dispatch: the HAL implements it
 * with a `switch` over its Part enum; no virtual function, no `void*`.
 *
 * BeginProbe() is called on every entry to Probing (first start, after a back-off, after a
 * dependency came back), so no part can answer from an earlier attempt (B3). It normally calls the
 * handler's restart, which destroys the driver and starts the plan from its first stage.
 */
template <typename X, typename Part>
concept PartTargets = requires(X& x, const X& cx, Part p, kb::Instant now) {
  { x.BeginProbe(p) } noexcept;
  { x.Probe(p, now) } noexcept -> std::same_as<ProbeStep>; // at most one bus transaction
  { cx.Live(p) } noexcept -> std::same_as<Presence>;       // a serving part, no I/O
  { cx.Fitted(p) } noexcept -> std::same_as<bool>;         // from the board description only
};

/** @brief The presence of a handler from its health record. */
[[nodiscard]] constexpr Presence PresenceFromHealth(const kb::handlers::HealthRecord& r) noexcept {
  Presence p = Presence::Probing;
  switch (r.state) {
  case kb::handlers::HealthState::Ready:
    p = Presence::Ok;
    break;
  case kb::handlers::HealthState::Degraded:
    p = Presence::Degraded;
    break;
  case kb::handlers::HealthState::Faulted:
    p = Presence::Faulted;
    break;
  case kb::handlers::HealthState::Unknown:
  case kb::handlers::HealthState::Starting:
  case kb::handlers::HealthState::Recovering:
  default:
    p = Presence::Probing;
    break;
  }
  return p;
}

/**
 * @brief The presence a failed probe leaves: `Absent` when nothing answered or the identity was
 * wrong (NoDevice, CrcMismatch, Timeout at the end of the budget), `Faulted` when it answered and
 * failed, `Probing` for Ok.
 */
[[nodiscard]] constexpr Presence PresenceFromFailure(kb::Status status) noexcept {
  Presence p = Presence::Faulted;
  if (status == kb::Status::Ok) {
    p = Presence::Probing;
  } else if ((status == kb::Status::NoDevice) || (status == kb::Status::CrcMismatch) ||
             (status == kb::Status::Timeout)) {
    p = Presence::Absent;
  } else {
    // It answered and failed.
  }
  return p;
}

} // namespace kb::runtime

#endif // KB_RUNTIME_PART_TABLE_HPP
