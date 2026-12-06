// The part table's rules (part_table.hpp), one small table per edge: each rule is checked true at
// its boundary and false just past it, so a rule that drifts by one fails to compile here. The
// compile-fail tests show the messages; these show the edges. Also the defaults a HAL relies on
// when it leaves a field out (ADR-0037 point 4).
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/part_table.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

enum class P : uint8_t { A, B, C, D, E, F };
enum class C : uint8_t { Safety, Owner, Other };
enum class D : uint8_t { One, Two };

using Part = rt::PartSpec<P, C>;
using Ctx = rt::ContextSpec<C, D>;

constexpr Part Spec(P p, C owner, bool fatal = false) noexcept {
  Part s{};
  s.part = p;
  s.owner = owner;
  s.fatal = fatal;
  return s;
}

constexpr Part AsFeature(Part s) noexcept {
  s.kind = rt::PartKind::Feature;
  return s;
}

constexpr Part WithDeps(Part s, std::array<P, rt::kMaxDeps> deps, uint8_t count) noexcept {
  s.deps = deps;
  s.dep_count = count;
  return s;
}

constexpr Ctx Context(C c, D d, bool safety = false) noexcept {
  Ctx s{};
  s.context = c;
  s.domain = d;
  s.safety = safety;
  s.period_us = 1000U;
  return s;
}

// A table of `Np` parts and `Nc` contexts, given as values.
template <std::size_t Np, std::size_t Nc, std::array<Part, Np> Parts, std::array<Ctx, Nc> Ctxs>
struct T {
  using Part = P;
  using Context = C;
  using Domain = D;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<P, C>, Np> kParts = Parts;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<C, D>, Nc> kContexts = Ctxs;
};

constexpr std::array<Ctx, 2> kTwo{Context(C::Safety, D::One, true), Context(C::Owner, D::One)};
constexpr std::array<Ctx, 3> kThree{Context(C::Safety, D::One, true), Context(C::Owner, D::One),
                                    Context(C::Other, D::Two)};

namespace d = rt::detail;

// PartTable: every clause counts. A table whose Part is not an enum fails even when the rest is
// right.
template <typename NotEnum>
struct NonEnumPartTable {
  using Part = NotEnum;
  using Context = C;
  using Domain = D;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<NotEnum, C>, 1> kParts{};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<C, D>, 1> kContexts{};
};
static_assert(!rt::PartTable<NonEnumPartTable<int>>, "a table's Part must be an enum");

// RowsInOrder: at least one part and one context, each in enum order, owned by a listed context.
using OnePart = T<1U, 1U, std::array<Part, 1>{Spec(P::A, C::Safety, true)},
                  std::array<Ctx, 1>{Context(C::Safety, D::One, true)}>;
static_assert(d::RowsInOrder<OnePart>(), "one part and one context are enough");
using NoPart = T<0U, 2U, std::array<Part, 0>{}, kTwo>;
static_assert(!d::RowsInOrder<NoPart>(), "a table needs a part");
using NoContext = T<1U, 0U, std::array<Part, 1>{Spec(P::A, C::Owner)}, std::array<Ctx, 0>{}>;
static_assert(!d::RowsInOrder<NoContext>(), "a table needs a context");
using FirstOwnerUnlisted =
    T<2U, 2U, std::array<Part, 2>{Spec(P::A, C::Other), Spec(P::B, C::Owner)}, kTwo>;
static_assert(!d::RowsInOrder<FirstOwnerUnlisted>(), "row 0 is checked; C::Other is row 2 of 2");
using FirstContextOutOfOrder =
    T<1U, 2U, std::array<Part, 1>{Spec(P::A, C::Owner)},
      std::array<Ctx, 2>{Context(C::Owner, D::One), Context(C::Owner, D::One)}>;
static_assert(!d::RowsInOrder<FirstContextOutOfOrder>(), "context row 0 is checked");

// DepsEarlier: up to kMaxDeps dependencies, each on an earlier row.
using FourDeps =
    T<5U, 2U,
      std::array<Part, 5>{Spec(P::A, C::Owner), Spec(P::B, C::Owner), Spec(P::C, C::Owner),
                          Spec(P::D, C::Owner),
                          WithDeps(Spec(P::E, C::Owner), {P::A, P::B, P::C, P::D}, 4U)},
      kTwo>;
static_assert(d::DepsEarlier<FourDeps>(), "kMaxDeps dependencies are allowed");
using FiveDeps =
    T<2U, 2U,
      std::array<Part, 2>{Spec(P::A, C::Owner),
                          WithDeps(Spec(P::B, C::Owner), {P::A, P::A, P::A, P::A}, 5U)},
      kTwo>;
static_assert(!d::DepsEarlier<FiveDeps>(), "more than kMaxDeps is refused");
using SelfDep = T<2U, 2U,
                  std::array<Part, 2>{Spec(P::A, C::Owner),
                                      WithDeps(Spec(P::B, C::Owner), {P::B, P::A, P::A, P::A}, 1U)},
                  kTwo>;
static_assert(!d::DepsEarlier<SelfDep>(), "a part cannot depend on itself");

// DepsInDomain: needs the earlier rules, then the same domain.
using LaterDep = T<2U, 2U,
                   std::array<Part, 2>{WithDeps(Spec(P::A, C::Owner), {P::B, P::A, P::A, P::A}, 1U),
                                       Spec(P::B, C::Owner)},
                   kTwo>;
static_assert(!d::DepsInDomain<LaterDep>(), "a dependency listed later fails here too");

// FatalOnFatal: only the used dependencies count (row 0 is not fatal and is not a dependency).
using FatalChain =
    T<3U, 2U,
      std::array<Part, 3>{Spec(P::A, C::Owner), Spec(P::B, C::Owner, true),
                          WithDeps(Spec(P::C, C::Owner, true), {P::B, P::A, P::A, P::A}, 1U)},
      kTwo>;
static_assert(d::FatalOnFatal<FatalChain>(), "a fatal part on a fatal part");

// FatalIsPlant (G6): a fatal Plant is allowed, a fatal Feature is not, a non-fatal Feature is.
using FatalPlant = T<1U, 2U, std::array<Part, 1>{Spec(P::A, C::Safety, true)}, kTwo>;
static_assert(d::FatalIsPlant<FatalPlant>(), "a fatal Plant part");
using FatalFeature = T<1U, 2U, std::array<Part, 1>{AsFeature(Spec(P::A, C::Safety, true))}, kTwo>;
static_assert(!d::FatalIsPlant<FatalFeature>(), "a fatal part must be a Plant");
using LaterFatalFeature =
    T<2U, 2U, std::array<Part, 2>{Spec(P::A, C::Owner), AsFeature(Spec(P::B, C::Safety, true))},
      kTwo>;
static_assert(!d::FatalIsPlant<LaterFatalFeature>(), "every row is checked, not only the first");
using PlainFeature =
    T<2U, 2U, std::array<Part, 2>{Spec(P::A, C::Owner), AsFeature(Spec(P::B, C::Owner))}, kTwo>;
static_assert(d::FatalIsPlant<PlainFeature>(), "a feature that is not fatal");

// PlantNotOnFeature (G6): a Plant on a Plant, a Feature on a Feature and a Feature on a Plant are
// allowed; a Plant on a Feature is not, whichever dependency of the list it is.
using FeatureOnPlant =
    T<2U, 2U,
      std::array<Part, 2>{Spec(P::A, C::Owner),
                          AsFeature(WithDeps(Spec(P::B, C::Owner), {P::A, P::A, P::A, P::A}, 1U))},
      kTwo>;
static_assert(d::PlantNotOnFeature<FeatureOnPlant>(), "a feature may need a plant part");
using FeatureOnFeature =
    T<3U, 2U,
      std::array<Part, 3>{Spec(P::A, C::Owner), AsFeature(Spec(P::B, C::Owner)),
                          AsFeature(WithDeps(Spec(P::C, C::Owner), {P::B, P::A, P::A, P::A}, 1U))},
      kTwo>;
static_assert(d::PlantNotOnFeature<FeatureOnFeature>(), "a feature may need a feature");
using PlantOnFeature =
    T<2U, 2U,
      std::array<Part, 2>{AsFeature(Spec(P::A, C::Owner)),
                          WithDeps(Spec(P::B, C::Owner), {P::A, P::A, P::A, P::A}, 1U)},
      kTwo>;
static_assert(!d::PlantNotOnFeature<PlantOnFeature>(), "a plant part may not need a feature");
using PlantOnFeatureLast =
    T<3U, 2U,
      std::array<Part, 3>{Spec(P::A, C::Owner), AsFeature(Spec(P::B, C::Owner)),
                          WithDeps(Spec(P::C, C::Owner), {P::A, P::B, P::A, P::A}, 2U)},
      kTwo>;
static_assert(!d::PlantNotOnFeature<PlantOnFeatureLast>(), "the second dependency counts too");
using PlantUnusedDepSlot =
    T<3U, 2U,
      std::array<Part, 3>{Spec(P::A, C::Owner), AsFeature(Spec(P::B, C::Owner)),
                          WithDeps(Spec(P::C, C::Owner), {P::A, P::B, P::B, P::B}, 1U)},
      kTwo>;
static_assert(d::PlantNotOnFeature<PlantUnusedDepSlot>(), "only the used dependencies count");

// The whole table, across two domains.
using Valid = T<2U, 3U, std::array<Part, 2>{Spec(P::A, C::Owner), Spec(P::B, C::Other)}, kThree>;
static_assert(rt::IsValid<Valid>());

// What a HAL gets when it leaves a field out.
static_assert(rt::kMaxDeps == 4U);
static_assert(Part{}.budget_ms == 100U);
static_assert(Part{}.backoff_ms == 100U);
static_assert(Part{}.backoff_max_ms == 5000U);
static_assert(!Part{}.fatal && (Part{}.dep_count == 0U));
static_assert(Part{}.kind == rt::PartKind::Plant, "a part is a Plant unless the HAL says Feature");
static_assert(!Ctx{}.safety);
static_assert(Ctx{}.core == -1);
static_assert(Ctx{}.priority == 0U);
static_assert(Ctx{}.period_us == 0U);
static_assert(rt::ProbeStep{}.detail == 0U);
static_assert(rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::Busy).detail == 0U);

} // namespace

KB_TEST("part table: the rules hold at their edges (checked at compile time above)") {
  KB_CHECK(rt::IsValid<Valid>());
}
