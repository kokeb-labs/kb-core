// A part set is over the HAL's part enum, never a plain integer.
// EXPECT: (constraints not satisfied|constraint|template constraint failure)
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/utils/presence.hpp"

kb::PartSet<int, 5U> s{};
