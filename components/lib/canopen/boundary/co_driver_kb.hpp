/**
 * @file co_driver_kb.hpp
 * @brief The boundary's own state and the one function the driver glue shares with the node (ADR-0038 point 3).
 * Private to `boundary/`: no public header may include it. It names the stack's CAN module by its tag and includes no
 * CANopenNode header, so only .cpp files of `boundary/` do.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_CANOPEN_BOUNDARY_CO_DRIVER_KB_HPP
#define KB_CANOPEN_BOUNDARY_CO_DRIVER_KB_HPP

#include <cstdint>

#include "kb/interfaces/can_controller.hpp"
#include "kb/interfaces/refs.hpp"

struct CO_CANmodule; // CO_driver_target.h

namespace kb::canopen::boundary {

/** @brief What the stack's CAN module (CANptr) refers to: the controller and the counters of the glue. */
struct CanPort {
  kb::iface::CanControllerRef* can{nullptr}; ///< The node's controller; null while no node is started.
  uint32_t tx_refused{0U};                   ///< Sends the controller refused (each stays queued in the stack).
  uint32_t owner_violations{0U};             ///< Stack calls outside the owner scope (debug builds).
  bool owner_active{false};                  ///< True inside the node's Start and Step.
};

/**
 * @brief Gives `rx` to the stack: the first receive object whose identifier and mask match gets it through its
 * callback. A 29-bit frame is ignored. Runs in the owner context only.
 */
void DeliverRx(CO_CANmodule& module, const kb::iface::CanRxFrame& rx) noexcept;

} // namespace kb::canopen::boundary

#endif // KB_CANOPEN_BOUNDARY_CO_DRIVER_KB_HPP
