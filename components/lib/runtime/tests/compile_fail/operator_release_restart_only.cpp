// A ship image (the default ReleasePolicy::RestartOnly) cannot call OperatorRelease: only a restart
// releases a held Authority (ADR-0041 point 2, Q46).
//
// EXPECT: OperatorRelease needs ReleasePolicy::OperatorInService
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/runtime/safe_worker.hpp"

kb::Outcome Release(kb::runtime::SafeWorker<2U, 3U>& worker) {
  return worker.OperatorRelease(kb::Instant{0U});
}
