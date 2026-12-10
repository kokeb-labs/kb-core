// The CANopen device node (ADR-0038) on FakeCanController: boot-up, heartbeat at the 0x1017 period,
// expedited SDO upload and download, the bound manufacturer object and its aborts, NMT commands,
// the receive ring's overflow, a controller with no free transmit slot, the one-node-per-image
// rule, and zero heap use after the constructor. These tests run CANopenNode: they run in the build
// container (tools/preflight.sh --container), not on the host. SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#include "kb/canopen/device_node.hpp"
#include "kb/interfaces/host/host.hpp"
#include "kb_test.hpp"

namespace c = kb::canopen;
namespace i = kb::iface;
using kb::Status;

namespace {

// Counts every call of the global allocation functions; the zero-heap test compares it before and
// after.
std::size_t g_allocations = 0U;

} // namespace

// NOLINTBEGIN
void* operator new(std::size_t size) {
  ++g_allocations;
  void* const p = std::malloc(size);
  if (p == nullptr) {
    std::abort();
  }
  return p;
}
void operator delete(void* p) noexcept {
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
  std::free(p);
}
// NOLINTEND

namespace {

constexpr uint8_t kNode = 5U;
constexpr uint32_t kDeviceType = 0x00020192U;
constexpr uint32_t kVendor = 0x4B4F4B45U;
constexpr uint32_t kProduct = 0x00000102U;
constexpr uint32_t kRevision = 0x00010002U;
constexpr uint32_t kSerial = 0xA5A50001U;

// The object behind 0x2000: a value the test can make unreadable, refused or invalid.
struct Manufacturer {
  uint32_t value{0x11223344U};
  c::OdAccess read_result{c::OdAccess::Ok};
  c::OdAccess write_result{c::OdAccess::Ok};
  uint32_t writes{0U};
  c::DeviceNode* node{nullptr}; // when set, Write calls node->Step (a re-entrant call)
  Status reenter_result{Status::Ok};
  c::OdAccess Read(uint32_t& out) noexcept {
    if (read_result == c::OdAccess::Ok) {
      out = value;
    }
    return read_result;
  }
  c::OdAccess Write(uint32_t in) noexcept {
    ++writes;
    if (node != nullptr) {
      reenter_result = node->Step(kb::Instant{0U});
    }
    if (write_result == c::OdAccess::Ok) {
      value = in;
    }
    return write_result;
  }
};
static_assert(c::OdU32Object<Manufacturer>);

// One node on a fake controller; `Pump` is one owner round plus the bus taking what the controller
// holds.
template <std::size_t Ring = 16U>
struct Rig {
  explicit Rig(uint16_t heartbeat_ms = 100U, uint32_t tx_slots = 3U) : controller(tx_slots) {
    binding.heartbeat_ms = heartbeat_ms;
  }
  // A frame straight into the ring, as the controller's interrupt would push it (no filter in
  // between).
  void Push(const i::CanFrame& frame) {
    static_cast<void>(ring.Push(i::CanRxFrame{.frame = frame, .at = kb::Instant{now_us}}));
  }
  i::host::FakeCanController controller;
  i::CanRxRing<Ring> ring{};
  Manufacturer manufacturer{};
  c::OdBinding binding{.identity = {.device_type = kDeviceType,
                                    .vendor_id = kVendor,
                                    .product_code = kProduct,
                                    .revision = kRevision,
                                    .serial = kSerial},
                       .heartbeat_ms = 100U,
                       .manufacturer = c::OdU32Ref{manufacturer}};
  c::DeviceNode node{c::NodeConfig{.node_id = kNode, .bit_rate = 500000U},
                     i::CanControllerRef{controller}, ring, binding};
  uint64_t now_us{0U};

  Status Start() {
    return node.Start(kb::Instant{now_us});
  }
  // Advances the clock by `us`, runs one round, lets the controller's queue leave.
  Status Pump(uint64_t us = 0U) {
    now_us += us;
    const Status status = node.Step(kb::Instant{now_us});
    static_cast<void>(controller.Transmit());
    return status;
  }
  void Send(uint32_t id, std::array<uint8_t, 8U> data, uint8_t dlc = 8U) {
    i::CanFrame frame{};
    frame.id = id;
    frame.dlc = dlc;
    for (std::size_t k = 0U; k < data.size(); ++k) {
      frame.data[k] = data[k];
    }
    static_cast<void>(controller.Deliver(frame, kb::Instant{now_us}));
  }
  // Client request 0x600 + node: expedited upload of index/sub.
  void Upload(uint16_t index, uint8_t sub) {
    Send(0x600U + kNode, {0x40U, static_cast<uint8_t>(index & 0xFFU),
                          static_cast<uint8_t>(index >> 8U), sub, 0U, 0U, 0U, 0U});
  }
  // Expedited download of four bytes.
  void Download(uint16_t index, uint8_t sub, uint32_t value) {
    Send(0x600U + kNode,
         {0x23U, static_cast<uint8_t>(index & 0xFFU), static_cast<uint8_t>(index >> 8U), sub,
          static_cast<uint8_t>(value & 0xFFU), static_cast<uint8_t>((value >> 8U) & 0xFFU),
          static_cast<uint8_t>((value >> 16U) & 0xFFU), static_cast<uint8_t>(value >> 24U)});
  }
  void Nmt(uint8_t command) {
    Send(0x000U, {command, kNode, 0U, 0U, 0U, 0U, 0U, 0U}, 2U);
  }
  // The last frame sent with this identifier; false when none.
  [[nodiscard]] bool LastWithId(uint32_t id, i::CanFrame& out) const {
    bool found = false;
    for (const i::CanFrame& frame : controller.Sent()) {
      if (frame.id == id) {
        out = frame;
        found = true;
      }
    }
    return found;
  }
  [[nodiscard]] std::size_t CountWithId(uint32_t id) const {
    const auto sent = controller.Sent();
    return static_cast<std::size_t>(std::count_if(
        sent.begin(), sent.end(), [id](const i::CanFrame& frame) { return frame.id == id; }));
  }
};

uint32_t Le32(const i::CanFrame& frame, std::size_t at) {
  return static_cast<uint32_t>(frame.data[at]) |
         (static_cast<uint32_t>(frame.data[at + 1U]) << 8U) |
         (static_cast<uint32_t>(frame.data[at + 2U]) << 16U) |
         (static_cast<uint32_t>(frame.data[at + 3U]) << 24U);
}

constexpr uint32_t kSdoResponse = 0x580U + kNode;
constexpr uint32_t kHeartbeatId = 0x700U + kNode;

} // namespace

KB_TEST("device node: Start validates, a started node refuses a second Start, Step before Start is "
        "NotReady") {
  Rig<> rig;
  KB_CHECK(rig.node.Step(kb::Instant{0U}) == Status::NotReady);
  c::DeviceNode bad_low{c::NodeConfig{.node_id = 0U, .bit_rate = 500000U},
                        i::CanControllerRef{rig.controller}, rig.ring, rig.binding};
  c::DeviceNode bad_high{c::NodeConfig{.node_id = 128U, .bit_rate = 500000U},
                         i::CanControllerRef{rig.controller}, rig.ring, rig.binding};
  // The identifier is checked before the controller is touched: with a controller that would refuse
  // to configure, the answer is still InvalidArgument (the stack alone would also refuse 128, but
  // only after the controller was configured and started).
  rig.controller.FailConfigure(Status::Unsupported);
  KB_CHECK(bad_low.Start(kb::Instant{0U}) == Status::InvalidArgument);
  KB_CHECK(bad_high.Start(kb::Instant{0U}) == Status::InvalidArgument);
  rig.controller.FailConfigure(Status::Ok);
  KB_CHECK(rig.Start() == Status::Ok);
  KB_CHECK(rig.Start() == Status::AlreadyStarted);
  KB_CHECK(rig.node.Stop() == Status::Ok);
  KB_CHECK(rig.node.Stop() == Status::Ok); // idempotent
}

KB_TEST("device node: the first round sends the boot-up message and the node is pre-operational") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Initializing ||
           rig.node.Snapshot().nmt == c::NmtState::PreOperational);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  i::CanFrame boot{};
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, boot));
  KB_CHECK_EQ(boot.dlc, 1U);
  KB_CHECK_EQ(boot.data[0], 0U);
  KB_CHECK_EQ(boot.data[0], static_cast<uint8_t>(c::NmtState::Initializing));
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);
  KB_CHECK_EQ(rig.CountWithId(kHeartbeatId), 1U);
}

KB_TEST("device node: the heartbeat follows the 0x1017 period of the binding") {
  Rig<> rig(100U);
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  for (int ms = 1; ms <= 350; ++ms) {
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  // Boot-up, then 100, 200 and 300 ms.
  KB_CHECK_EQ(rig.CountWithId(kHeartbeatId), 4U);
  i::CanFrame beat{};
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, beat));
  KB_CHECK_EQ(beat.data[0], 127U); // pre-operational
}

KB_TEST("device node: a period of 0 means no heartbeat until a master writes 0x1017") {
  Rig<> rig(0U);
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  for (int ms = 1; ms <= 300; ++ms) {
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  KB_CHECK_EQ(rig.CountWithId(kHeartbeatId), 1U); // the boot-up only
  // Expedited download of two bytes: 0x2B, period 50 ms.
  rig.Send(0x600U + kNode, {0x2BU, 0x17U, 0x10U, 0x00U, 50U, 0U, 0U, 0U});
  KB_REQUIRE(rig.Pump() == Status::Ok);
  i::CanFrame ack{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, ack));
  KB_CHECK_EQ(ack.data[0], 0x60U);
  for (int ms = 1; ms <= 160; ++ms) {
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  KB_CHECK(rig.CountWithId(kHeartbeatId) >= 4U); // 50, 100 and 150 ms after the write
}

KB_TEST("device node: expedited upload of 0x1000 and the 0x1018 identity") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  struct Case {
    uint16_t index;
    uint8_t sub;
    uint32_t expected;
  };
  const std::array<Case, 4U> cases{{{0x1000U, 0U, kDeviceType},
                                    {0x1018U, 1U, kVendor},
                                    {0x1018U, 2U, kProduct},
                                    {0x1018U, 3U, kRevision}}};
  for (const Case& each : cases) {
    rig.Upload(each.index, each.sub);
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
    i::CanFrame reply{};
    KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
    KB_CHECK_EQ(reply.data[0], 0x43U); // expedited, four bytes
    KB_CHECK_EQ(reply.data[1], static_cast<uint8_t>(each.index & 0xFFU));
    KB_CHECK_EQ(reply.data[2], static_cast<uint8_t>(each.index >> 8U));
    KB_CHECK_EQ(reply.data[3], each.sub);
    KB_CHECK_EQ(Le32(reply, 4U), each.expected);
  }
  rig.Upload(0x1018U, 4U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame serial{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, serial));
  KB_CHECK_EQ(Le32(serial, 4U), kSerial);
  rig.Upload(0x1018U, 0U); // the number of entries: one byte
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, serial));
  KB_CHECK_EQ(serial.data[0], 0x4FU);
  KB_CHECK_EQ(serial.data[4], 4U);
}

KB_TEST("device node: an upload of an object that is not there aborts with 0x06020000") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Upload(0x3000U, 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame reply{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x80U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x06020000U);
}

KB_TEST("device node: 0x2000 reads and writes the bound object; its refusals become SDO aborts") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  i::CanFrame reply{};

  rig.Upload(0x2000U, 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x43U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x11223344U);

  rig.Download(0x2000U, 0U, 0xCAFEF00DU);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x60U);
  KB_CHECK_EQ(rig.manufacturer.value, 0xCAFEF00DU);
  KB_CHECK_EQ(rig.manufacturer.writes, 1U);

  rig.manufacturer.write_result = c::OdAccess::Refused;
  rig.Download(0x2000U, 0U, 1U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x80U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x08000022U);
  KB_CHECK_EQ(rig.manufacturer.value, 0xCAFEF00DU);

  rig.manufacturer.write_result = c::OdAccess::InvalidValue;
  rig.Download(0x2000U, 0U, 2U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x80U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x06090030U);

  rig.manufacturer.read_result = c::OdAccess::NoData;
  rig.Upload(0x2000U, 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x80U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x08000024U);
}

KB_TEST(
    "device node: a download of the wrong size to 0x2000 is refused before the object sees it") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  // Expedited, two bytes indicated, to a four-byte object: data too short (0x06070013).
  rig.Send(0x600U + kNode, {0x2BU, 0x00U, 0x20U, 0x00U, 1U, 2U, 0U, 0U});
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame reply{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(reply.data[0], 0x80U);
  KB_CHECK_EQ(Le32(reply, 4U), 0x06070013U);
  KB_CHECK_EQ(rig.manufacturer.writes, 0U);
}

KB_TEST("device node: NMT commands change the state and the node answers with a heartbeat") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);

  rig.Nmt(0x01U); // start
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Operational);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok); // a change of state is reported in the round after it
  i::CanFrame beat{};
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, beat));
  KB_CHECK_EQ(beat.data[0], 5U);
  KB_CHECK_EQ(beat.data[0], static_cast<uint8_t>(c::NmtState::Operational));

  rig.Nmt(0x02U); // stop
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Stopped);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, beat));
  KB_CHECK_EQ(beat.data[0], 4U);
  KB_CHECK_EQ(beat.data[0], static_cast<uint8_t>(c::NmtState::Stopped));

  // A stopped node answers no SDO request.
  const std::size_t before = rig.CountWithId(kSdoResponse);
  rig.Upload(0x1000U, 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.CountWithId(kSdoResponse), before);

  rig.Nmt(0x80U); // pre-operational
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, beat));
  KB_CHECK_EQ(beat.data[0], 127U);
  KB_CHECK_EQ(beat.data[0], static_cast<uint8_t>(c::NmtState::PreOperational));
}

KB_TEST("device node: an NMT command for another node is ignored") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Send(0x000U, {0x01U, static_cast<uint8_t>(kNode + 1U), 0U, 0U, 0U, 0U, 0U, 0U}, 2U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);
  rig.Send(0x000U, {0x01U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}, 2U); // node 0: all nodes
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Operational);
}

KB_TEST("device node: a full receive ring is counted and Step never waits for it") {
  Rig<4U> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  uint32_t taken = 0U;
  for (int k = 0; k < 10; ++k) {
    i::CanFrame sync{};
    sync.id = 0x080U;
    sync.dlc = 0U;
    taken += rig.controller.Deliver(sync, kb::Instant{0U}) ? 1U : 0U;
  }
  KB_CHECK_EQ(taken, 4U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.node.Snapshot().rx_lost, 6U);
  KB_CHECK_EQ(rig.ring.Size(), 0U);
  // The node still answers.
  rig.Upload(0x1000U, 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame reply{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(Le32(reply, 4U), kDeviceType);
}

KB_TEST(
    "device node: a controller with no free transmit slot makes Step queue the frame, not wait") {
  Rig<> rig(0U, 1U); // one transmit slot, no heartbeat
  KB_REQUIRE(rig.Start() == Status::Ok);
  // Round without the bus taking the boot-up: the slot stays full.
  KB_REQUIRE(rig.node.Step(kb::Instant{0U}) == Status::Ok);
  rig.Upload(0x1000U, 0U);
  KB_REQUIRE(rig.node.Step(kb::Instant{1000U}) == Status::Ok);
  const c::NodeStatus waiting = rig.node.Snapshot();
  KB_CHECK(waiting.tx_waiting >= 1U || waiting.tx_refused >= 1U);
  KB_CHECK(waiting.next_wake_us <= 1000U); // the node asks to be run again soon
  // The bus takes the boot-up; later rounds move the waiting reply into the freed slot.
  uint64_t t = 1000U;
  for (int k = 0; k < 8; ++k) {
    static_cast<void>(rig.controller.Transmit());
    t += 1000U;
    KB_REQUIRE(rig.node.Step(kb::Instant{t}) == Status::Ok);
  }
  static_cast<void>(rig.controller.Transmit());
  i::CanFrame reply{};
  KB_REQUIRE(rig.LastWithId(kSdoResponse, reply));
  KB_CHECK_EQ(Le32(reply, 4U), kDeviceType);
  KB_CHECK_EQ(rig.node.Snapshot().tx_waiting, 0U);
}

KB_TEST("device node: one node owns the stack at a time") {
  Rig<> first;
  Rig<> second;
  KB_REQUIRE(first.Start() == Status::Ok);
  KB_CHECK(second.Start() == Status::Busy);
  KB_REQUIRE(first.node.Stop() == Status::Ok);
  KB_CHECK(second.Start() == Status::Ok);
  KB_CHECK(first.Start() == Status::Busy);
}

KB_TEST("device node: a stopped and restarted node boots again") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  KB_REQUIRE(rig.node.Stop() == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Initializing);
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  KB_CHECK_EQ(rig.CountWithId(kHeartbeatId), 2U); // two boot-ups
}

KB_TEST("device node: no allocation after the constructor, through boot, heartbeat, SDO and NMT") {
  Rig<> rig(100U);
  const std::size_t before = g_allocations;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  for (int ms = 1; ms <= 250; ++ms) {
    if (ms == 50) {
      rig.Upload(0x1018U, 1U);
    }
    if (ms == 100) {
      rig.Download(0x2000U, 0U, 7U);
    }
    if (ms == 150) {
      rig.Nmt(0x01U);
    }
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  KB_REQUIRE(rig.node.Stop() == Status::Ok);
  KB_CHECK_EQ(g_allocations - before, 0U);
}

KB_TEST("device node: Snapshot reports no ownership violation in a normal run") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  for (int k = 0; k < 20; ++k) {
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  KB_CHECK_EQ(rig.node.Snapshot().owner_violations, 0U);
  KB_CHECK(!rig.node.TakeApplicationReset());
}

KB_TEST("device node: reset node is reported once through TakeApplicationReset") {
  Rig<> rig;
  KB_CHECK(!rig.node.TakeApplicationReset()); // nothing is pending on a node never reset
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Nmt(0x81U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.TakeApplicationReset());
  KB_CHECK(!rig.node.TakeApplicationReset());
}

KB_TEST("device node: reset communication builds the stack again and boots again") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  const std::size_t boots = rig.CountWithId(kHeartbeatId);
  rig.Nmt(0x82U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame boot{};
  KB_REQUIRE(rig.LastWithId(kHeartbeatId, boot));
  KB_CHECK(rig.CountWithId(kHeartbeatId) > boots);
  KB_CHECK_EQ(boot.data[0], 0U); // the last frame is the new boot-up
}

KB_TEST("device node: bus-off raises the EMCY, leaves Operational, and the queue drains after "
        "recovery") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Nmt(0x01U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::Operational);

  rig.controller.SetErrorCounters(256U,
                                  0U); // bus-off: automatic recovery starts, queued frames are lost
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  const c::NodeStatus off = rig.node.Snapshot();
  KB_CHECK(off.nmt == c::NmtState::PreOperational); // CO_NMT_ERR_ON_BUSOFF_HB
  KB_CHECK(off.bus == i::CanBusState::Recovering);
  KB_CHECK(off.tx_waiting >=
           1U); // the EMCY and the state heartbeat wait: the controller refuses while recovering
  KB_CHECK(off.tx_refused >= 1U);
  KB_CHECK_EQ(rig.CountWithId(0x085U), 0U);

  rig.controller.FinishRecovery();
  for (int k = 0; k < 6; ++k) {
    KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  }
  KB_CHECK_EQ(rig.node.Snapshot().tx_waiting, 0U);
  KB_CHECK(rig.node.Snapshot().bus == i::CanBusState::ErrorActive);
  // The first EMCY is the bus-off one: code 0x8140, error bit 0x12.
  const auto sent = rig.controller.Sent();
  const auto found = std::find_if(sent.begin(), sent.end(),
                                  [](const i::CanFrame& frame) { return frame.id == 0x085U; });
  KB_REQUIRE(found != sent.end());
  const i::CanFrame* const first = &*found;
  KB_CHECK_EQ(first->data[0], 0x40U);
  KB_CHECK_EQ(first->data[1], 0x81U);
  KB_CHECK_EQ(first->data[3], 0x12U);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);
}

KB_TEST("device node: a lost frame raises the receive-overflow EMCY once") {
  Rig<4U> rig(0U);
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  for (int k = 0; k < 8; ++k) {
    i::CanFrame sync{};
    sync.id = 0x080U;
    sync.dlc = 0U;
    static_cast<void>(rig.controller.Deliver(sync, kb::Instant{0U}));
  }
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  i::CanFrame emcy{};
  KB_REQUIRE(rig.LastWithId(0x085U, emcy));
  KB_CHECK_EQ(emcy.data[0], 0x10U); // 0x8110, CAN overrun
  KB_CHECK_EQ(emcy.data[1], 0x81U);
  KB_CHECK_EQ(emcy.data[3], 0x13U);
  KB_CHECK_EQ(rig.CountWithId(0x085U), 1U);
}

KB_TEST("device node: a 29-bit frame and a remote frame on the SDO identifier get no reply") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  i::CanFrame request{};
  request.id = 0x600U + kNode;
  request.dlc = 8U;
  request.data = {0x40U, 0x00U, 0x10U, 0x00U, 0U, 0U, 0U, 0U};
  i::CanFrame extended = request;
  extended.extended = true;
  i::CanFrame remote = request;
  remote.remote = true;
  rig.Push(extended);
  rig.Push(remote);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.CountWithId(kSdoResponse), 0U);
  rig.Push(request); // the same frame as a plain data frame is answered
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.CountWithId(kSdoResponse), 1U);
}

KB_TEST("device node: more frames than one round takes make the node ask to run again at once") {
  Rig<128U> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  for (int k = 0; k < 70; ++k) {
    i::CanFrame sync{};
    sync.id = 0x080U;
    sync.dlc = 0U;
    KB_REQUIRE(rig.controller.Deliver(sync, kb::Instant{0U}));
  }
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.node.Snapshot().next_wake_us, 0U);
  KB_CHECK_EQ(rig.ring.Size(), 6U); // 64 taken
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK_EQ(rig.ring.Size(), 0U);
  KB_CHECK(rig.node.Snapshot().next_wake_us != 0U);
}

KB_TEST("device node: Step called from inside the stack answers Busy and is counted") {
  Rig<> rig;
  rig.manufacturer.node = &rig.node;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Download(0x2000U, 0U, 5U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.manufacturer.reenter_result == Status::Busy);
  KB_CHECK_EQ(rig.manufacturer.writes, 1U);
  KB_CHECK_EQ(rig.node.Snapshot().owner_violations, 1U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok); // the node works on
}

KB_TEST("device node: a failed Start leaves nothing behind") {
  Rig<> first;
  Rig<> second;
  first.controller.FailConfigure(Status::Unsupported);
  KB_CHECK(first.Start() == Status::Unsupported);
  KB_CHECK(second.Start() == Status::Ok); // the owner was not taken
  KB_REQUIRE(second.node.Stop() == Status::Ok);
  first.controller.FailConfigure(Status::Ok);
  first.controller.FailStart(Status::Fault);
  KB_CHECK(first.Start() == Status::Fault);
  KB_CHECK(first.node.Step(kb::Instant{0U}) == Status::NotReady);
  first.controller.FailStart(Status::Ok);
  KB_CHECK(first.Start() == Status::Ok);
  KB_REQUIRE(first.Pump() == Status::Ok);
  KB_CHECK_EQ(first.CountWithId(kHeartbeatId), 1U);
}

KB_TEST("device node: frames left in the ring by an earlier run are not given to the next one") {
  Rig<> rig;
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_REQUIRE(rig.Pump() == Status::Ok);
  rig.Nmt(0x01U); // two frames in the ring, not yet taken
  i::CanFrame sync{};
  sync.id = 0x080U;
  KB_REQUIRE(rig.controller.Deliver(sync, kb::Instant{0U}));
  KB_CHECK_EQ(rig.ring.Size(), 2U);
  KB_REQUIRE(rig.node.Stop() == Status::Ok);
  KB_REQUIRE(rig.Start() == Status::Ok);
  KB_CHECK_EQ(rig.ring.Size(), 0U);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_REQUIRE(rig.Pump(1000U) == Status::Ok);
  KB_CHECK(rig.node.Snapshot().nmt == c::NmtState::PreOperational);
}
