// A Plant part that needs a Feature part is caught: a missing feature must not
// hide it.
//
// EXPECT: Plant part may not depend on a Feature part
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/part_table.hpp"

namespace rt = kb::runtime;

enum class Part : uint8_t { A, B };
enum class Ctx : uint8_t { Safety, Owner };
enum class Dom : uint8_t { D0, D1 };

constexpr rt::PartSpec<Part, Ctx> Spec(Part p, Ctx owner, rt::PartKind kind, Part dep,
                                       uint8_t deps) {
  rt::PartSpec<Part, Ctx> s{};
  s.part = p;
  s.owner = owner;
  s.kind = kind;
  s.deps[0] = dep;
  s.dep_count = deps;
  return s;
}

constexpr rt::ContextSpec<Ctx, Dom> CtxSpec(Ctx c, Dom d, bool safety) {
  rt::ContextSpec<Ctx, Dom> s{};
  s.context = c;
  s.domain = d;
  s.safety = safety;
  return s;
}

struct Table {
  using Part = ::Part;
  using Context = ::Ctx;
  using Domain = ::Dom;
  static constexpr std::size_t kRequesters = 1U;
  static constexpr std::array<rt::PartSpec<Part, Context>, 2> kParts{
      Spec(Part::A, Ctx::Owner, rt::PartKind::Feature, Part::A, 0U),
      Spec(Part::B, Ctx::Owner, rt::PartKind::Plant, Part::A, 1U)};
  static constexpr std::array<rt::ContextSpec<Context, Domain>, 2> kContexts{
      CtxSpec(Ctx::Safety, Dom::D0, true), CtxSpec(Ctx::Owner, Dom::D0, false)};
};

static_assert(rt::IsValid<Table>());
