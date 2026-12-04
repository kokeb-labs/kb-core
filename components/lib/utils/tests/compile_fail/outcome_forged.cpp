// An Outcome cannot be written field by field: it comes only from its factories (Done, Pending,
// Refused), so a ticket always rides on Pending and a status on Done or Refused (ADR-0037).
//
// EXPECT: (private|inaccessible|no matching constructor|no matching function)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/utils/outcome.hpp"

kb::Outcome Forge() {
  return kb::Outcome{kb::OutcomeKind::Done, kb::Status::Ok, 0U};
}
