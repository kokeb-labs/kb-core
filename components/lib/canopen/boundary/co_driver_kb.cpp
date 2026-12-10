/**
 * @file co_driver_kb.cpp
 * @brief CANopenNode's driver interface (301/CO_driver.h) over `kb::iface::CanController` (ADR-0038
 * point 3): the stack's transmit objects go out through `TrySend` (never waiting; a frame without a
 * slot stays queued in the stack and goes out in `CO_CANmodule_process`), the receive objects are
 * filled from the owner-context drain of the node's receive ring, and the controller's bus state
 * becomes the stack's CAN error status.
 *
 * The driver functions have C linkage because the stack is C and calls them by these names
 * (ADR-0038 point 9: the `extern "C"` block is the one place kb-core defines functions with C
 * linkage; they are thin and convert to and from kb types in one place). The one `void*`
 * conversion, from the stack's `CANptr` back to the node's port, is `PortOf` (deviation record
 * DEV-KBC-005). Only files of `boundary/` include CANopenNode headers
 * (deviations/boundary-files.yml).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#include "co_driver_kb.hpp"

#include <cstddef>
#include <cstdint>

#include "301/CO_driver.h"
#include "kb/interfaces/types.hpp"
#include "kb/utils/status.hpp"

namespace kb::canopen::boundary {
namespace {

constexpr uint16_t kIdMask = 0x07FFU;   // 11-bit identifier
constexpr uint16_t kRtrIdent = 0x0800U; // remote-frame bit of a receive identifier and mask
constexpr uint32_t kRtrTx = 0x8000U;    // remote-frame bit of a transmit identifier
constexpr uint8_t kBusWarn = 96U;       // error counter at which the stack reports a warning
constexpr uint8_t kBusPassive = 128U;   // error counter at which it reports error passive

CanPort& PortOf(const CO_CANmodule_t* module) noexcept {
  // codeql::misra_deviation_next_line(DEV-KBC-005)
  return *static_cast<CanPort*>(module->CANptr);
}

// The frame a transmit object holds.
kb::iface::CanFrame FrameOf(const CO_CANtx_t& buffer) noexcept {
  kb::iface::CanFrame frame{};
  frame.id = buffer.ident & kIdMask;
  frame.extended = false;
  frame.remote = (buffer.ident & kRtrTx) != 0U;
  frame.dlc = (buffer.DLC > kb::iface::kCanMaxDlc) ? kb::iface::kCanMaxDlc : buffer.DLC;
  for (std::size_t i = 0U; i < frame.data.size(); ++i) {
    frame.data[i] = buffer.data[i];
  }
  return frame;
}

// One send attempt through the controller; false when it took no frame (the caller keeps it
// queued).
bool TrySend(CanPort& port, const CO_CANtx_t& buffer) noexcept {
  const bool sent = (port.can != nullptr) && (port.can->TrySend(FrameOf(buffer)) == kb::Status::Ok);
  if (!sent) {
    ++port.tx_refused;
  }
  return sent;
}

// The stack's CAN error status from the controller's state and counters.
uint16_t ErrorStatusOf(const CO_CANmodule_t& module,
                       const kb::iface::CanControllerStatus& bus) noexcept {
  uint16_t status = module.CANerrorStatus;
  status = static_cast<uint16_t>(
      status &
      static_cast<uint16_t>(~(CO_CAN_ERRTX_BUS_OFF | CO_CAN_ERRRX_WARNING | CO_CAN_ERRRX_PASSIVE |
                              CO_CAN_ERRTX_WARNING | CO_CAN_ERRTX_PASSIVE)));
  if ((bus.state == kb::iface::CanBusState::BusOff) ||
      (bus.state == kb::iface::CanBusState::Recovering)) {
    status = static_cast<uint16_t>(status | CO_CAN_ERRTX_BUS_OFF);
  } else {
    if (bus.rx_errors >= kBusPassive) {
      status = static_cast<uint16_t>(status | CO_CAN_ERRRX_WARNING | CO_CAN_ERRRX_PASSIVE);
    } else if (bus.rx_errors >= kBusWarn) {
      status = static_cast<uint16_t>(status | CO_CAN_ERRRX_WARNING);
    } else {
      // receive counter below the warning level
    }
    if (bus.tx_errors >= kBusPassive) {
      status = static_cast<uint16_t>(status | CO_CAN_ERRTX_WARNING | CO_CAN_ERRTX_PASSIVE);
    } else if (bus.tx_errors >= kBusWarn) {
      status = static_cast<uint16_t>(status | CO_CAN_ERRTX_WARNING);
    } else {
      // transmit counter below the warning level
    }
  }
  if ((status & CO_CAN_ERRTX_PASSIVE) == 0U) {
    status = static_cast<uint16_t>(status & static_cast<uint16_t>(~CO_CAN_ERRTX_OVERFLOW));
  }
  return status;
}

} // namespace

void DeliverRx(const CO_CANmodule_t& module, const kb::iface::CanRxFrame& rx) noexcept {
  if (rx.frame.extended) {
    return;
  }
  CO_CANrxMsg_t message{};
  message.ident = rx.frame.id | (rx.frame.remote ? kRtrIdent : 0U);
  message.DLC = (rx.frame.dlc > kb::iface::kCanMaxDlc) ? kb::iface::kCanMaxDlc : rx.frame.dlc;
  for (std::size_t i = 0U; i < rx.frame.data.size(); ++i) {
    message.data[i] = rx.frame.data[i];
  }
  for (uint16_t i = 0U; i < module.rxSize; ++i) {
    const CO_CANrx_t& buffer = module.rxArray[i];
    if ((buffer.CANrx_callback != nullptr) &&
        (((message.ident ^ buffer.ident) & buffer.mask) == 0U)) {
      buffer.CANrx_callback(buffer.object, &message);
      break;
    }
  }
}

} // namespace kb::canopen::boundary

namespace kbb = kb::canopen::boundary;

extern "C" {

void kb_co_owner_check(const CO_CANmodule_t* CANmodule) {
  kbb::CanPort& port = kbb::PortOf(CANmodule);
  if (!port.owner_active) {
    ++port.owner_violations;
  }
}

void CO_CANsetConfigurationMode(void* CANptr) {
  static_cast<void>(CANptr); // the node configures the controller before it builds the stack
}

void CO_CANsetNormalMode(CO_CANmodule_t* CANmodule) {
  CANmodule->CANnormal = true;
}

CO_ReturnError_t CO_CANmodule_init(CO_CANmodule_t* CANmodule, void* CANptr, CO_CANrx_t rxArray[],
                                   uint16_t rxSize, CO_CANtx_t txArray[], uint16_t txSize,
                                   uint16_t CANbitRate) {
  static_cast<void>(
      CANbitRate); // the controller runs at the node's bit rate (kb::iface::CanControllerConfig)
  if ((CANmodule == nullptr) || (rxArray == nullptr) || (txArray == nullptr) ||
      (CANptr == nullptr)) {
    return CO_ERROR_ILLEGAL_ARGUMENT;
  }
  CANmodule->CANptr = CANptr;
  CANmodule->rxArray = rxArray;
  CANmodule->rxSize = rxSize;
  CANmodule->txArray = txArray;
  CANmodule->txSize = txSize;
  CANmodule->CANerrorStatus = 0U;
  CANmodule->CANnormal = false;
  CANmodule->useCANrxFilters =
      false; // the controller's filters are set by the node; objects are matched here
  CANmodule->bufferInhibitFlag = false;
  CANmodule->firstCANtxMessage = true;
  CANmodule->CANtxCount = 0U;
  CANmodule->errOld = 0U;
  const kbb::CanPort& port = kbb::PortOf(CANmodule);
  CANmodule->rxLostSeen = (port.can != nullptr) ? port.can->BusStatus().rx_lost : 0U;
  for (uint16_t i = 0U; i < rxSize; ++i) {
    rxArray[i].ident = 0U;
    rxArray[i].mask = 0xFFFFU;
    rxArray[i].object = nullptr;
    rxArray[i].CANrx_callback = nullptr;
  }
  for (uint16_t i = 0U; i < txSize; ++i) {
    txArray[i].bufferFull = false;
  }
  return CO_ERROR_NO;
}

void CO_CANmodule_disable(CO_CANmodule_t* CANmodule) {
  if (CANmodule != nullptr) {
    CANmodule->CANnormal = false; // the node leaves the bus (DeviceNode::Stop)
  }
}

CO_ReturnError_t CO_CANrxBufferInit(CO_CANmodule_t* CANmodule, uint16_t index, uint16_t ident,
                                    uint16_t mask, bool_t rtr, void* object,
                                    void (*CANrx_callback)(void* object, void* message)) {
  if ((CANmodule == nullptr) || (object == nullptr) || (CANrx_callback == nullptr) ||
      (index >= CANmodule->rxSize)) {
    return CO_ERROR_ILLEGAL_ARGUMENT;
  }
  CO_CANrx_t& buffer = CANmodule->rxArray[index];
  buffer.object = object;
  buffer.CANrx_callback = CANrx_callback;
  buffer.ident = static_cast<uint16_t>((ident & 0x07FFU) | (rtr ? 0x0800U : 0U));
  buffer.mask = static_cast<uint16_t>((mask & 0x07FFU) | 0x0800U);
  return CO_ERROR_NO;
}

CO_CANtx_t* CO_CANtxBufferInit(CO_CANmodule_t* CANmodule, uint16_t index, uint16_t ident,
                               bool_t rtr, uint8_t noOfBytes, bool_t syncFlag) {
  if ((CANmodule == nullptr) || (index >= CANmodule->txSize)) {
    return nullptr;
  }
  CO_CANtx_t& buffer = CANmodule->txArray[index];
  if (buffer.bufferFull && (CANmodule->CANtxCount != 0U)) {
    // Re-initialising a buffer whose frame still waits drops that frame: it no longer counts as
    // waiting.
    CANmodule->CANtxCount = static_cast<uint16_t>(CANmodule->CANtxCount - 1U);
  }
  buffer.ident = static_cast<uint32_t>(ident & 0x07FFU) | (rtr ? 0x8000U : 0U);
  buffer.DLC = noOfBytes;
  buffer.bufferFull = false;
  buffer.syncFlag = syncFlag;
  return &buffer;
}

CO_ReturnError_t CO_CANsend(CO_CANmodule_t* CANmodule, CO_CANtx_t* buffer) {
  CO_ReturnError_t err = CO_ERROR_NO;
  kbb::CanPort& port = kbb::PortOf(CANmodule);
  if (buffer->bufferFull) {
    // The stack wrote a new frame over one that never left: the old one is lost, the new one waits
    // in its place.
    if (!CANmodule->firstCANtxMessage) {
      CANmodule->CANerrorStatus =
          static_cast<uint16_t>(CANmodule->CANerrorStatus | CO_CAN_ERRTX_OVERFLOW);
    }
    err = CO_ERROR_TX_OVERFLOW;
  } else {
    CO_LOCK_CAN_SEND(CANmodule);
    // Frames already waiting go first, so a send never overtakes an older one.
    if ((CANmodule->CANtxCount == 0U) && kbb::TrySend(port, *buffer)) {
      CANmodule->firstCANtxMessage = false;
    } else {
      buffer->bufferFull = true;
      CANmodule->CANtxCount = static_cast<uint16_t>(CANmodule->CANtxCount + 1U);
    }
    CO_UNLOCK_CAN_SEND(CANmodule);
  }
  return err;
}

void CO_CANclearPendingSyncPDOs(CO_CANmodule_t* CANmodule) {
  // Only a SYNC-triggered frame that still waits in the stack's queue can be taken back; one the
  // controller already holds cannot, so it is not reported as late.
  bool deleted = false;
  CO_LOCK_CAN_SEND(CANmodule);
  if (CANmodule->CANtxCount != 0U) {
    for (uint16_t i = 0U; i < CANmodule->txSize; ++i) {
      CO_CANtx_t& buffer = CANmodule->txArray[i];
      if (buffer.bufferFull && buffer.syncFlag) {
        buffer.bufferFull = false;
        CANmodule->CANtxCount = static_cast<uint16_t>(CANmodule->CANtxCount - 1U);
        deleted = true;
      }
    }
  }
  CO_UNLOCK_CAN_SEND(CANmodule);
  if (deleted) {
    CANmodule->CANerrorStatus =
        static_cast<uint16_t>(CANmodule->CANerrorStatus | CO_CAN_ERRTX_PDO_LATE);
  }
}

void CO_CANmodule_process(CO_CANmodule_t* CANmodule) {
  kbb::CanPort& port = kbb::PortOf(CANmodule);
  // Frames that found no slot, in the order of the transmit objects (the stack's priority order).
  if ((CANmodule->CANtxCount != 0U) && CANmodule->CANnormal) {
    CO_LOCK_CAN_SEND(CANmodule);
    bool sending = true;
    for (uint16_t i = 0U; (i < CANmodule->txSize) && sending && (CANmodule->CANtxCount != 0U);
         ++i) {
      CO_CANtx_t& buffer = CANmodule->txArray[i];
      if (buffer.bufferFull) {
        if (kbb::TrySend(port, buffer)) {
          buffer.bufferFull = false;
          CANmodule->CANtxCount = static_cast<uint16_t>(CANmodule->CANtxCount - 1U);
          CANmodule->firstCANtxMessage = false;
        } else {
          sending = false; // no slot (or off the bus): keep the order, try again next round
        }
      }
    }
    CO_UNLOCK_CAN_SEND(CANmodule);
  }
  if (port.can != nullptr) {
    const kb::iface::CanControllerStatus bus = port.can->BusStatus();
    uint16_t status = kbb::ErrorStatusOf(*CANmodule, bus);
    if (bus.rx_lost != CANmodule->rxLostSeen) {
      CANmodule->rxLostSeen = bus.rx_lost;
      status = static_cast<uint16_t>(status | CO_CAN_ERRRX_OVERFLOW);
    }
    CANmodule->CANerrorStatus = status;
  }
}

} // extern "C"
