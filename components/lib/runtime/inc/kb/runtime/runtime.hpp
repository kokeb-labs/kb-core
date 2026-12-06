/**
 * @file runtime.hpp
 * @brief Every public header of kb::runtime in one include (ADR-0037). For the HAL only:
 * applications use the vocabulary in kb::utils (reading.hpp, outcome.hpp, presence.hpp).
 *
 * Experimental: the API may change in any release candidate without a deprecation period; see the
 * status at the top of components/lib/runtime/README.md. No macro or build switch marks it.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_RUNTIME_HPP
#define KB_RUNTIME_RUNTIME_HPP

#include "kb/runtime/authority.hpp"
#include "kb/runtime/command_cell.hpp"
#include "kb/runtime/part_table.hpp"
#include "kb/runtime/presence_hub.hpp"
#include "kb/runtime/reading_cell.hpp"
#include "kb/runtime/region.hpp"
#include "kb/runtime/request_ring.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/runtime/safe_worker.hpp"
#include "kb/runtime/snapshot_cell.hpp"
#include "kb/runtime/start_runner.hpp"
#include "kb/runtime/stop_line.hpp"

#endif // KB_RUNTIME_RUNTIME_HPP
