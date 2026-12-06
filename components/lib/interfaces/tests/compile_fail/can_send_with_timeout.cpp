// The CAN controller contract's send never waits: a TrySend() that takes a timeout does not satisfy
// it, because a protocol stack's owner context must not block on the bus (ADR-0038, ADR-0042).
//
// EXPECT: (static assertion failed|static_assert|constraints not satisfied)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>
#include <span>

#include "kb/interfaces/can_controller.hpp"

struct WaitingCan {
  kb::Status Configure(const kb::iface::CanControllerConfig& config,
                       std::span<const kb::iface::CanFilter> filters,
                       kb::iface::CanRxSinkRef sink) noexcept {
    static_cast<void>(sink);
    return kb::iface::CanConfigCheck(config, filters);
  }
  kb::Status Start() noexcept {
    return kb::Status::Ok;
  }
  kb::Status Stop() noexcept {
    return kb::Status::Ok;
  }
  kb::Status TrySend(const kb::iface::CanFrame& frame, kb::Milliseconds timeout) noexcept {
    return ((frame.dlc != 0U) && (timeout.Count() != 0U)) ? kb::Status::Ok : kb::Status::Full;
  }
  uint32_t TxFree() const noexcept {
    return 1U;
  }
  kb::iface::CanControllerStatus BusStatus() const noexcept {
    return {};
  }
  kb::Status StartRecovery() noexcept {
    return kb::Status::Ok;
  }
};
static_assert(kb::iface::CanController<WaitingCan>, "must fail: TrySend takes a timeout");
