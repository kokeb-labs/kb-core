// A SafeRound names a context in a byte with kNone free, so a table has at most 254 contexts
// (ADR-0041 point 2).
//
// EXPECT: a SafeRound names a context in a byte
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/presence_hub.hpp"

namespace rt = kb::runtime;

enum class P : uint8_t { Only };
enum class C : uint8_t {};
enum class D : uint8_t { Only };

constexpr std::array<rt::ContextSpec<C, D>, 255U> MakeContexts() {
  std::array<rt::ContextSpec<C, D>, 255U> out{};
  for (std::size_t i = 0U; i < out.size(); ++i) {
    out[i].context = static_cast<C>(i);
    out[i].domain = D::Only;
    out[i].safety = (i == 0U);
  }
  return out;
}

constexpr rt::PartSpec<P, C> OnlyPart() {
  rt::PartSpec<P, C> s{};
  s.part = P::Only;
  s.owner = C{};
  s.fatal = true;
  return s;
}

struct Table {
  using Part = P;
  using Context = C;
  using Domain = D;
  static constexpr std::size_t kRequesters = 1U;
  static constexpr std::array<rt::PartSpec<P, C>, 1> kParts{OnlyPart()};
  static constexpr std::array<rt::ContextSpec<C, D>, 255U> kContexts = MakeContexts();
};

using Hub = rt::PresenceHub<Table, D::Only>;

Hub* Make(const Hub::ContextCells& contexts, const Hub::DomainCells& domains) {
  static Hub hub{contexts, domains, kb::runtime::FreshnessPolicy{1U, 2U}};
  return &hub;
}
