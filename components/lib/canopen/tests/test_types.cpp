// The plain types of the device node's public headers (device_node.hpp, od_binding.hpp): the
// NMT values are the heartbeat message of CiA 301, and every status, configuration and identity
// field starts at zero (a node that was never started reports nothing, and a default
// configuration is refused by Start). No CANopenNode here: this runs on every host.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/canopen/device_node.hpp"
#include "kb/canopen/od_binding.hpp"
#include "kb_test.hpp"

namespace c = kb::canopen;

KB_TEST("canopen types: the NMT states carry the values of the CiA 301 heartbeat") {
  KB_CHECK_EQ(static_cast<uint8_t>(c::NmtState::Initializing), 0U);
  KB_CHECK_EQ(static_cast<uint8_t>(c::NmtState::Stopped), 4U);
  KB_CHECK_EQ(static_cast<uint8_t>(c::NmtState::Operational), 5U);
  KB_CHECK_EQ(static_cast<uint8_t>(c::NmtState::PreOperational), 127U);
}

KB_TEST("canopen types: a default node configuration is empty") {
  const c::NodeConfig config{};
  KB_CHECK_EQ(config.node_id, 0U);
  KB_CHECK_EQ(config.bit_rate, 0U);
}

KB_TEST("canopen types: a default status reports nothing") {
  const c::NodeStatus status{};
  KB_CHECK(status.nmt == c::NmtState::Initializing);
  KB_CHECK_EQ(status.error_register, 0U);
  KB_CHECK(status.bus == kb::iface::CanBusState::Stopped);
  KB_CHECK_EQ(status.rx_lost, 0U);
  KB_CHECK_EQ(status.tx_refused, 0U);
  KB_CHECK_EQ(status.tx_waiting, 0U);
  KB_CHECK_EQ(status.owner_violations, 0U);
  KB_CHECK_EQ(status.next_wake_us, 0U);
}

KB_TEST("canopen types: a default identity is all zero") {
  const c::OdIdentity identity{};
  KB_CHECK_EQ(identity.device_type, 0U);
  KB_CHECK_EQ(identity.vendor_id, 0U);
  KB_CHECK_EQ(identity.product_code, 0U);
  KB_CHECK_EQ(identity.revision, 0U);
  KB_CHECK_EQ(identity.serial, 0U);
}
