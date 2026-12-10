// The driver layer of the stack (boundary/co_driver_kb.cpp) on its own, without the node: what the
// transmit queue does when the controller has no slot, which frames a "clear pending SYNC PDOs"
// drops and reports, and what a transmit object's re-initialisation does to the waiting count. This
// file includes CANopenNode headers: it is a listed boundary file (deviations/boundary-files.yml),
// and like the node tests it runs in the build container and on CI runners, not on a development
// host. SPDX-License-Identifier: MIT Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstdint>

#include "301/CO_driver.h"
#include "co_driver_kb.hpp"
#include "kb/interfaces/host/host.hpp"
#include "kb_test.hpp"

namespace i = kb::iface;
namespace b = kb::canopen::boundary;

namespace {

// One CAN module over a fake controller with one transmit slot.
struct Glue {
  Glue() : controller(1U), ref(controller), sink(ring) {
    const i::CanControllerConfig config{};
    const std::array<i::CanFilter, 1U> filters{
        {{.id = 0x000U, .mask = 0x000U, .extended = false}}}; // takes all
    started = (controller.Configure(config, filters, sink) == kb::Status::Ok) &&
              (controller.Start() == kb::Status::Ok);
    port.can = &ref;
    port.owner_active =
        true; // the lock macros of debug builds check that the owner is in its scope
    static_cast<void>(CO_CANmodule_init(&module, &port, rx.data(), static_cast<uint16_t>(rx.size()),
                                        tx.data(), static_cast<uint16_t>(tx.size()), 500U));
    CO_CANsetNormalMode(&module);
  }
  bool started{false};
  i::host::FakeCanController controller;
  i::CanControllerRef ref;
  i::CanRxRing<4U> ring{};
  i::CanRxSinkRef sink;
  b::CanPort port{};
  std::array<CO_CANrx_t, 2U> rx{};
  std::array<CO_CANtx_t, 4U> tx{};
  CO_CANmodule_t module{};
};

// Every test starts by proving the controller is on the bus; otherwise the later checks say
// nothing.
#define GLUE_REQUIRE_STARTED(g) KB_REQUIRE((g).started)

} // namespace

KB_TEST("glue: a frame without a free slot is queued and goes out in CO_CANmodule_process") {
  Glue g;
  GLUE_REQUIRE_STARTED(g);
  CO_CANtx_t* a = CO_CANtxBufferInit(&g.module, 0U, 0x181U, false, 8U, false);
  CO_CANtx_t* b2 = CO_CANtxBufferInit(&g.module, 1U, 0x182U, false, 8U, false);
  KB_REQUIRE(a != nullptr && b2 != nullptr);
  KB_CHECK(CO_CANsend(&g.module, a) == CO_ERROR_NO);  // takes the only slot
  KB_CHECK(CO_CANsend(&g.module, b2) == CO_ERROR_NO); // no slot: queued
  KB_CHECK(b2->bufferFull);
  KB_CHECK_EQ(g.module.CANtxCount, 1U);
  KB_CHECK_EQ(g.port.tx_refused, 1U);
  CO_CANmodule_process(&g.module); // the slot is still taken
  KB_CHECK_EQ(g.module.CANtxCount, 1U);
  KB_CHECK_EQ(g.controller.Transmit(), 1U);
  CO_CANmodule_process(&g.module);
  KB_CHECK_EQ(g.module.CANtxCount, 0U);
  KB_CHECK(!b2->bufferFull);
  KB_CHECK_EQ(g.controller.Transmit(), 1U);
  KB_CHECK_EQ(g.controller.Sent().size(), 2U);
  KB_CHECK_EQ(g.controller.Sent()[1].id, 0x182U);
}

KB_TEST("glue: a send over a frame that never left is an overflow and keeps the count") {
  Glue g;
  GLUE_REQUIRE_STARTED(g);
  CO_CANtx_t* a = CO_CANtxBufferInit(&g.module, 0U, 0x181U, false, 8U, false);
  CO_CANtx_t* b2 = CO_CANtxBufferInit(&g.module, 1U, 0x182U, false, 8U, false);
  KB_REQUIRE(a != nullptr && b2 != nullptr);
  static_cast<void>(CO_CANsend(&g.module, a));
  static_cast<void>(CO_CANsend(&g.module, b2));
  KB_CHECK(CO_CANsend(&g.module, b2) == CO_ERROR_TX_OVERFLOW);
  KB_CHECK_EQ(g.module.CANtxCount, 1U);
  KB_CHECK((g.module.CANerrorStatus & CO_CAN_ERRTX_OVERFLOW) != 0U);
}

KB_TEST("glue: re-initialising a waiting transmit object takes it out of the count") {
  Glue g;
  GLUE_REQUIRE_STARTED(g);
  CO_CANtx_t* a = CO_CANtxBufferInit(&g.module, 0U, 0x181U, false, 8U, false);
  CO_CANtx_t* b2 = CO_CANtxBufferInit(&g.module, 1U, 0x182U, false, 8U, false);
  KB_REQUIRE(a != nullptr && b2 != nullptr);
  static_cast<void>(CO_CANsend(&g.module, a));
  static_cast<void>(CO_CANsend(&g.module, b2));
  KB_CHECK_EQ(g.module.CANtxCount, 1U);
  KB_REQUIRE(CO_CANtxBufferInit(&g.module, 1U, 0x282U, false, 8U, false) == b2);
  KB_CHECK_EQ(g.module.CANtxCount, 0U);
  KB_CHECK(!b2->bufferFull);
}

KB_TEST(
    "glue: clearing pending SYNC PDOs reports late only for a frame it dropped from the queue") {
  Glue g;
  GLUE_REQUIRE_STARTED(g);
  CO_CANtx_t* a = CO_CANtxBufferInit(&g.module, 0U, 0x181U, false, 8U, true);
  CO_CANtx_t* b2 = CO_CANtxBufferInit(&g.module, 1U, 0x182U, false, 8U, true);
  KB_REQUIRE(a != nullptr && b2 != nullptr);
  // The controller holds one frame, the stack one: only the stack's can be taken back.
  static_cast<void>(CO_CANsend(&g.module, a));
  static_cast<void>(CO_CANsend(&g.module, b2));
  CO_CANclearPendingSyncPDOs(&g.module);
  KB_CHECK((g.module.CANerrorStatus & CO_CAN_ERRTX_PDO_LATE) != 0U);
  KB_CHECK(!b2->bufferFull);
  KB_CHECK_EQ(g.module.CANtxCount, 0U);
  // Nothing waits any more: a second clear reports nothing new.
  g.module.CANerrorStatus = 0U;
  CO_CANclearPendingSyncPDOs(&g.module);
  KB_CHECK_EQ(g.module.CANerrorStatus, 0U);
  // A sent frame that left the stack is not "pending": no report.
  KB_CHECK_EQ(g.controller.Transmit(), 1U);
  static_cast<void>(CO_CANsend(&g.module, a));
  CO_CANclearPendingSyncPDOs(&g.module);
  KB_CHECK_EQ(g.module.CANerrorStatus, 0U);
}

KB_TEST("glue: the receive objects match identifier, mask and the remote bit") {
  Glue g;
  GLUE_REQUIRE_STARTED(g);
  struct Sink {
    uint32_t hits{0U};
  } sink;
  KB_REQUIRE(
      CO_CANrxBufferInit(&g.module, 0U, 0x605U, 0x7FFU, false, &sink, [](void* object, void*) {
        static_cast<Sink*>(object)->hits += 1U;
      }) == CO_ERROR_NO);
  i::CanRxFrame frame{};
  frame.frame.id = 0x605U;
  frame.frame.dlc = 8U;
  b::DeliverRx(g.module, frame);
  KB_CHECK_EQ(sink.hits, 1U);
  frame.frame.remote = true;
  b::DeliverRx(g.module, frame);
  KB_CHECK_EQ(sink.hits, 1U);
  frame.frame.remote = false;
  frame.frame.extended = true;
  b::DeliverRx(g.module, frame);
  KB_CHECK_EQ(sink.hits, 1U);
  frame.frame.extended = false;
  frame.frame.id = 0x606U;
  b::DeliverRx(g.module, frame);
  KB_CHECK_EQ(sink.hits, 1U);
}
