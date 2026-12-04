// A part set has at least one part.
// EXPECT: (constraints not satisfied|constraint|template constraint failure)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/utils/presence.hpp"

enum class Part : uint8_t { A };

kb::PartSet<Part, 0U> s{};
