// A start runner for an owner context that declares no step period is caught: its probe budget is
// charged one period per turn (review 2 B2).
//
// EXPECT: the owner context must declare its step period
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/start_runner.hpp"

namespace rt = kb::runtime;

enum class Part : uint8_t { A };
enum class Ctx : uint8_t { Safety, Owner };
enum class Dom : uint8_t { D0 };

constexpr rt::PartSpec<Part, Ctx> Spec(Part p, Ctx owner) {
  rt::PartSpec<Part, Ctx> s{};
  s.part = p;
  s.owner = owner;
  return s;
}

constexpr rt::ContextSpec<Ctx, Dom> CtxSpec(Ctx c, bool safety) {
  rt::ContextSpec<Ctx, Dom> s{};
  s.context = c;
  s.domain = Dom::D0;
  s.safety = safety;
  return s; // period_us stays 0
}

struct Table {
  using Part = ::Part;
  using Context = ::Ctx;
  using Domain = ::Dom;
  static constexpr std::size_t kRequesters = 1U;
  static constexpr std::array<rt::PartSpec<Part, Context>, 1> kParts{Spec(Part::A, Ctx::Owner)};
  static constexpr std::array<rt::ContextSpec<Context, Domain>, 2> kContexts{
      CtxSpec(Ctx::Safety, true), CtxSpec(Ctx::Owner, false)};
};

rt::RunState First() {
  const rt::StartRunner<Table, Ctx::Owner> runner{};
  return runner.State(Part::A);
}
