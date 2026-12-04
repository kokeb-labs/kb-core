// Stage 1 cuts register-level lines only: a line behind a bus is a stage-2 target (B1), also when
// it is passed together with a register-level line.
//
// EXPECT: stage 1 cuts register-level lines only
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/runtime/stop_line.hpp"

struct BusLine {
  static constexpr bool kRegisterLevel = false;
  void Cut() noexcept {}
  [[nodiscard]] kb::Result<bool> ReadBack() const noexcept {
    return kb::Result<bool>::Success(true);
  }
};

struct GpioLine {
  static constexpr bool kRegisterLevel = true;
  void Cut() noexcept {}
  [[nodiscard]] kb::Result<bool> ReadBack() const noexcept {
    return kb::Result<bool>::Success(true);
  }
};

void Stop(GpioLine& enable, BusLine& line) {
  kb::runtime::CutAll(enable, line);
}
