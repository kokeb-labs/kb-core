// The node takes frames from the ring in its own round, so the ring must be able to give them back:
// a sink that can only Push is refused at the constructor.
//
// EXPECT: (constraints not satisfied|no matching|CanRxRingLike)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/canopen/device_node.hpp"
#include "kb/interfaces/host/host.hpp"

namespace {
struct PushOnly {
  [[nodiscard]] bool Push(const kb::iface::CanRxFrame&) noexcept {
    return true;
  }
};
} // namespace

void Make(kb::iface::host::FakeCanController& controller, const kb::canopen::OdBinding& binding) {
  PushOnly ring;
  const kb::canopen::DeviceNode node{kb::canopen::NodeConfig{},
                                     kb::iface::CanControllerRef{controller}, ring, binding};
  static_cast<void>(node);
}
