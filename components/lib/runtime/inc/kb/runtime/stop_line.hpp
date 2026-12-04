/**
 * @file stop_line.hpp
 * @brief kb::runtime::StopLine: a line whose safe level removes energy, and CutAll(), stage 1 of a
 * safe stop (ADR-0037 point 6).
 *
 * A register-level line (`kRegisterLevel`) is cut by register writes only: one atomic write of the
 * safe level through a set/reset register, no read-modify-write, no bus, no lock, so stage 1 runs
 * from any context and from an interrupt handler. A line behind a bus (an expander pin, a driver's
 * enable bit) is a stage-2 target of its bus owner instead (SafeWorker). ReadBack() reads the pad
 * itself, so a stuck output is visible.
 *
 * Cost: CutAll() is one inlined Cut() per line (a register write each).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_STOP_LINE_HPP
#define KB_RUNTIME_STOP_LINE_HPP

#include <concepts>

#include "kb/utils/result.hpp"

namespace kb::runtime {

/** @brief A line whose safe level removes energy. */
template <typename L>
concept StopLine = requires(L& l, const L& cl) {
  { L::kRegisterLevel } -> std::convertible_to<bool>;
  { l.Cut() } noexcept;
  { cl.ReadBack() } noexcept -> std::same_as<kb::Result<bool>>; // true = at the safe level
};

/** @brief Stage 1: cuts every line, in order. Only register-level lines may be cut here. */
template <StopLine... Lines>
void CutAll(Lines&... lines) noexcept {
  static_assert((Lines::kRegisterLevel && ...),
                "stage 1 cuts register-level lines only; a bus line is a stage-2 target");
  (lines.Cut(), ...);
}

} // namespace kb::runtime

#endif // KB_RUNTIME_STOP_LINE_HPP
