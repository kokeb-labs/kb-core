// The part table and fake targets the start tests share. Two domains: D0 has a safety context that
// owns the fatal shared region and one owner context with a bus, a chip behind it, a sensor (a
// Feature part) behind the chip and a part this board does not fit; D1 owns one remote part.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#ifndef KB_RUNTIME_TESTS_START_TEST_TABLE_HPP
#define KB_RUNTIME_TESTS_START_TEST_TABLE_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/part_table.hpp"
#include "kb/runtime/presence_hub.hpp"
#include "kb/runtime/start_runner.hpp"

namespace start_test {

namespace rt = kb::runtime;

enum class Part : uint8_t { Region, Bus, Chip, Spare, Remote, Sensor };
enum class Ctx : uint8_t { Safety0, Owner0, Safety1, Owner1 };
enum class Dom : uint8_t { D0, D1 };

inline constexpr std::size_t kPartCount = 6U;

constexpr rt::PartSpec<Part, Ctx> Spec(Part p, Ctx owner, bool fatal, Part dep,
                                       uint8_t dep_count) noexcept {
  rt::PartSpec<Part, Ctx> s{};
  s.part = p;
  s.owner = owner;
  s.fatal = fatal;
  s.deps[0] = dep;
  s.dep_count = dep_count;
  s.budget_ms = 10U;
  s.backoff_ms = 100U;
  s.backoff_max_ms = 400U;
  return s;
}

constexpr rt::PartSpec<Part, Ctx> AsFeature(rt::PartSpec<Part, Ctx> s) noexcept {
  s.kind = rt::PartKind::Feature;
  return s;
}

constexpr rt::ContextSpec<Ctx, Dom> CtxSpec(Ctx c, Dom d, bool safety) noexcept {
  rt::ContextSpec<Ctx, Dom> s{};
  s.context = c;
  s.domain = d;
  s.safety = safety;
  s.period_us = 1000U; // a probe turn costs 1 ms of budget
  return s;
}

struct Table {
  using Part = start_test::Part;
  using Context = Ctx;
  using Domain = Dom;
  static constexpr std::size_t kRequesters = 2U;
  static constexpr std::array<rt::PartSpec<Part, Context>, kPartCount> kParts{
      Spec(Part::Region, Ctx::Safety0, true, Part::Region, 0U),
      Spec(Part::Bus, Ctx::Owner0, false, Part::Region, 1U),
      Spec(Part::Chip, Ctx::Owner0, false, Part::Bus, 1U),
      Spec(Part::Spare, Ctx::Owner0, false, Part::Region, 0U),
      Spec(Part::Remote, Ctx::Owner1, false, Part::Region, 0U),
      AsFeature(Spec(Part::Sensor, Ctx::Owner0, false, Part::Chip, 1U)), // the one feature part
  };
  static constexpr std::array<rt::ContextSpec<Context, Domain>, 4> kContexts{
      CtxSpec(Ctx::Safety0, Dom::D0, true), CtxSpec(Ctx::Owner0, Dom::D0, false),
      CtxSpec(Ctx::Safety1, Dom::D1, true), CtxSpec(Ctx::Owner1, Dom::D1, false)};
};

static_assert(rt::IsValid<Table>());

using Presences = std::array<kb::Presence, kPartCount>;

constexpr std::size_t Row(Part p) noexcept {
  return static_cast<std::size_t>(p);
}

/** Fake parts: each answers its probe with `answer` and reports `live` while it serves. */
struct FakeTargets {
  std::array<bool, kPartCount> fitted{true, true, true, false, true, true};
  std::array<kb::Presence, kPartCount> live{kb::Presence::Ok, kb::Presence::Ok, kb::Presence::Ok,
                                            kb::Presence::Ok, kb::Presence::Ok, kb::Presence::Ok};
  std::array<rt::ProbeStep, kPartCount> answer{
      rt::MakeProbeStep(rt::ProbeState::Ready), rt::MakeProbeStep(rt::ProbeState::Ready),
      rt::MakeProbeStep(rt::ProbeState::Ready), rt::MakeProbeStep(rt::ProbeState::Ready),
      rt::MakeProbeStep(rt::ProbeState::Ready), rt::MakeProbeStep(rt::ProbeState::Ready)};
  std::array<uint32_t, kPartCount> begins{};
  std::array<uint32_t, kPartCount> probes{};

  void BeginProbe(Part p) noexcept {
    ++begins[Row(p)];
  }
  rt::ProbeStep Probe(Part p, kb::Instant /*now*/) noexcept {
    ++probes[Row(p)];
    return answer[Row(p)];
  }
  [[nodiscard]] kb::Presence Live(Part p) const noexcept {
    return live[Row(p)];
  }
  [[nodiscard]] bool Fitted(Part p) const noexcept {
    return fitted[Row(p)];
  }
};

static_assert(rt::PartTargets<FakeTargets, Part>);

using Runner = rt::StartRunner<Table, Ctx::Owner0>;
using Hub = rt::PresenceHub<Table, Dom::D0>;

/** What the hub of D0 would show: the fatal region Ok, the owner's own rows, the rest Probing. */
inline Presences ViewOf(const Runner& runner) noexcept {
  Presences out{};
  const auto rows = runner.Rows();
  for (std::size_t i = 0U; i < kPartCount; ++i) {
    out[i] = rows[i].presence;
  }
  out[Row(Part::Region)] = kb::Presence::Ok;
  out[Row(Part::Remote)] = kb::Presence::Probing;
  return out;
}

/** Microseconds from milliseconds. */
constexpr kb::Instant Ms(uint64_t ms) noexcept {
  return kb::Instant{ms * 1000U};
}

} // namespace start_test

#endif // KB_RUNTIME_TESTS_START_TEST_TABLE_HPP
