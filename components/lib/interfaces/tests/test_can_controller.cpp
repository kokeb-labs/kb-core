// The CanController contract (ADR-0042): identifier and filter rules at their boundaries, the
// configuration check, the receive ring and sink reference, and FakeCanController through
// CanControllerRef in every state of the contract table (stopped, configured, error active,
// warning, passive, bus-off under both policies, recovering, listen-only, loopback).
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "kb/interfaces/host/host.hpp"
#include "kb/interfaces/interfaces.hpp"
#include "kb_test.hpp"

namespace h = kb::iface::host;
namespace i = kb::iface;
using kb::Status;

namespace {

static_assert(!i::CanController<int> && !i::CanRxSink<int>);
static_assert(i::CanController<i::CanControllerRef> && i::CanRxSink<i::CanRxRing<4U>>);
static_assert(!i::CanController<h::FakeCanBus>, "the blocking CanBus is a different contract");

i::CanFrame Frame(uint32_t id, uint8_t dlc = 1U, bool extended = false) {
  i::CanFrame f{};
  f.id = id;
  f.dlc = dlc;
  f.extended = extended;
  f.data[0] = static_cast<uint8_t>(id);
  return f;
}

// A sink that refuses while `full` is set, and remembers the last frame.
struct CountingSink {
  bool full{false};
  uint32_t pushes{0U};
  i::CanRxFrame last{};
  [[nodiscard]] bool Push(const i::CanRxFrame& frame) noexcept {
    ++pushes;
    last = frame;
    return !full;
  }
};

constexpr std::array<i::CanFilter, 2U> kNodeFilters{{
    {.id = 0x000U, .mask = 0x7FFU, .extended = false}, // NMT
    {.id = 0x605U, .mask = 0x7FFU, .extended = false}, // SDO request to node 5
}};

} // namespace

KB_TEST("can: enumerator values, limits and defaults") {
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::Stopped), 0U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::ErrorActive), 1U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::ErrorWarning), 2U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::ErrorPassive), 3U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::BusOff), 4U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusState::Recovering), 5U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanMode::Normal), 0U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanMode::ListenOnly), 1U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanMode::Loopback), 2U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusOffPolicy::Automatic), 0U);
  KB_CHECK_EQ(static_cast<uint8_t>(i::CanBusOffPolicy::Manual), 1U);
  KB_CHECK_EQ(i::kCanMaxBitrate, 1000000U);
  KB_CHECK_EQ(i::kCanMaxFilters, 32U);
  const i::CanControllerConfig config{};
  KB_CHECK(config.bitrate == 500000U && config.mode == i::CanMode::Normal &&
           config.bus_off == i::CanBusOffPolicy::Automatic);
  const i::CanFilter filter{};
  KB_CHECK(filter.id == 0U && filter.mask == 0U && !filter.extended);
  const i::CanControllerStatus status{};
  KB_CHECK(status.state == i::CanBusState::Stopped && status.tx_errors == 0U &&
           status.rx_errors == 0U && status.rx_lost == 0U && status.bus_off_count == 0U);
  const i::CanRxFrame rx{};
  KB_CHECK(rx.frame.id == 0U && rx.at.Us() == 0U);
}

KB_TEST("can: identifier widths and frame validity at the boundaries") {
  KB_CHECK_EQ(i::CanIdLimit(false), 0x7FFU);
  KB_CHECK_EQ(i::CanIdLimit(true), 0x1FFFFFFFU);
  KB_CHECK(i::IsValidCanFrame(Frame(0x7FFU, 8U)));
  KB_CHECK(!i::IsValidCanFrame(Frame(0x7FFU, 9U)));
  KB_CHECK(!i::IsValidCanFrame(Frame(0x800U)));
  KB_CHECK(i::IsValidCanFrame(Frame(0x800U, 0U, true)));
  KB_CHECK(i::IsValidCanFrame(Frame(0x1FFFFFFFU, 0U, true)));
  KB_CHECK(!i::IsValidCanFrame(Frame(0x20000000U, 0U, true)));
}

KB_TEST("can: filter validity and matching") {
  KB_CHECK(i::CanFilterValid({.id = 0x7FFU, .mask = 0x7FFU, .extended = false}));
  KB_CHECK(!i::CanFilterValid({.id = 0x800U, .mask = 0x7FFU, .extended = false}));
  KB_CHECK(!i::CanFilterValid({.id = 0x7FFU, .mask = 0x800U, .extended = false}));
  KB_CHECK(i::CanFilterValid({.id = 0x1FFFFFFFU, .mask = 0x1FFFFFFFU, .extended = true}));
  KB_CHECK(!i::CanFilterValid({.id = 0x20000000U, .mask = 0U, .extended = true}));
  KB_CHECK(!i::CanFilterValid({.id = 0U, .mask = 0x20000000U, .extended = true}));

  const i::CanFilter all_std{.id = 0U, .mask = 0U, .extended = false};
  KB_CHECK(i::CanFilterMatches(all_std, Frame(0x123U)));
  KB_CHECK(!i::CanFilterMatches(all_std, Frame(0x123U, 1U, true)));        // width differs
  const i::CanFilter pdo{.id = 0x180U, .mask = 0x780U, .extended = false}; // TPDO1 of every node
  KB_CHECK(i::CanFilterMatches(pdo, Frame(0x185U)));
  KB_CHECK(i::CanFilterMatches(pdo, Frame(0x1FFU)));
  KB_CHECK(!i::CanFilterMatches(pdo, Frame(0x205U)));
  const i::CanFilter ext{.id = 0x18FF0000U, .mask = 0x1FFF0000U, .extended = true};
  KB_CHECK(i::CanFilterMatches(ext, Frame(0x18FF1234U, 1U, true)));
  KB_CHECK(!i::CanFilterMatches(ext, Frame(0x18FE1234U, 1U, true)));
  KB_CHECK(!i::CanFilterMatches(ext, Frame(0x234U)));

  KB_CHECK(!i::CanFiltersMatch(std::span<const i::CanFilter>{}, Frame(0x000U)));
  KB_CHECK(i::CanFiltersMatch(kNodeFilters, Frame(0x000U)));
  KB_CHECK(i::CanFiltersMatch(kNodeFilters, Frame(0x605U))); // the second filter
  KB_CHECK(!i::CanFiltersMatch(kNodeFilters, Frame(0x606U)));
}

KB_TEST("can: the configuration check") {
  i::CanControllerConfig c{};
  KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::Ok);
  c.bitrate = 0U;
  KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::InvalidArgument);
  c.bitrate = 1U;
  KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::Ok);
  c.bitrate = i::kCanMaxBitrate;
  KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::Ok);
  c.bitrate = i::kCanMaxBitrate + 1U;
  KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::InvalidArgument);
  c.bitrate = 250000U;
  KB_CHECK_EQ(i::CanConfigCheck(c, std::span<const i::CanFilter>{}), Status::InvalidArgument);
  std::array<i::CanFilter, i::kCanMaxFilters + 1U> many{};
  KB_CHECK_EQ(i::CanConfigCheck(c, std::span<const i::CanFilter>{many}.first(i::kCanMaxFilters)),
              Status::Ok);
  KB_CHECK_EQ(i::CanConfigCheck(c, many), Status::OutOfRange);
  many[i::kCanMaxFilters - 1U].id = 0x800U; // the last one too wide
  KB_CHECK_EQ(i::CanConfigCheck(c, std::span<const i::CanFilter>{many}.first(i::kCanMaxFilters)),
              Status::InvalidArgument);
  many[0].mask = 0x800U; // the first one too
  KB_CHECK_EQ(i::CanConfigCheck(c, std::span<const i::CanFilter>{many}.first(2U)),
              Status::InvalidArgument);
  c.bitrate = 0U;
  KB_CHECK_EQ(i::CanConfigCheck(c, many), Status::InvalidArgument);
}

KB_TEST("can: the check rejects a mode or policy that is not an enumerator") {
  i::CanControllerConfig c{};
  for (const i::CanMode mode : {i::CanMode::Normal, i::CanMode::ListenOnly, i::CanMode::Loopback}) {
    c.mode = mode;
    KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::Ok);
  }
  for (const uint32_t raw : {3U, 4U, 127U, 255U}) {
    c.mode = static_cast<i::CanMode>(raw);
    KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::InvalidArgument);
  }
  c.mode = i::CanMode::Normal;
  for (const i::CanBusOffPolicy policy :
       {i::CanBusOffPolicy::Automatic, i::CanBusOffPolicy::Manual}) {
    c.bus_off = policy;
    KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::Ok);
  }
  for (const uint32_t raw : {2U, 3U, 128U, 255U}) {
    c.bus_off = static_cast<i::CanBusOffPolicy>(raw);
    KB_CHECK_EQ(i::CanConfigCheck(c, kNodeFilters), Status::InvalidArgument);
  }
  // The fake gives the same answer, and stays unconfigured.
  h::FakeCanController can{};
  CountingSink sink{};
  KB_CHECK_EQ(can.Configure(c, kNodeFilters, i::CanRxSinkRef{sink}), Status::InvalidArgument);
  KB_CHECK_EQ(can.Start(), Status::NotReady);
  c.bus_off = i::CanBusOffPolicy::Automatic;
  c.mode = static_cast<i::CanMode>(9U);
  KB_CHECK_EQ(can.Configure(c, kNodeFilters, i::CanRxSinkRef{sink}), Status::InvalidArgument);
}

KB_TEST("can: the filters need not outlive Configure") {
  h::FakeCanController can{};
  CountingSink sink{};
  {
    std::array<i::CanFilter, 1U> local{{{.id = 0x123U, .mask = 0x7FFU, .extended = false}}};
    KB_REQUIRE(can.Configure(i::CanControllerConfig{}, local, i::CanRxSinkRef{sink}) == Status::Ok);
    local[0] = i::CanFilter{.id = 0x7FFU, .mask = 0x7FFU, .extended = false}; // gone after this
    KB_CHECK_EQ(local[0].id, 0x7FFU);
  }
  KB_REQUIRE(can.Start() == Status::Ok);
  KB_CHECK(can.Deliver(Frame(0x123U), kb::Instant{1U}));
  KB_CHECK(!can.Deliver(Frame(0x7FFU), kb::Instant{2U}));
  KB_CHECK_EQ(sink.pushes, 1U);
}

KB_TEST("can: the receive ring through CanRxSinkRef") {
  i::CanRxRing<4U> ring{};
  i::CanRxSinkRef sink{ring};
  KB_CHECK(sink.Context() == &ring);
  KB_CHECK_EQ(i::CanRxRing<4U>::Capacity(), 4U);
  for (uint32_t k = 0U; k < 4U; ++k) {
    KB_CHECK(sink.Push(i::CanRxFrame{.frame = Frame(0x100U + k), .at = kb::Instant{k}}));
  }
  KB_CHECK(!sink.Push(i::CanRxFrame{.frame = Frame(0x200U), .at = kb::Instant{9U}}));
  KB_CHECK_EQ(ring.Size(), 4U);
  i::CanRxFrame out{};
  for (uint32_t k = 0U; k < 4U; ++k) {
    KB_REQUIRE(ring.Pop(out));
    KB_CHECK_EQ(out.frame.id, 0x100U + k);
    KB_CHECK_EQ(out.at.Us(), static_cast<uint64_t>(k));
  }
  KB_CHECK(!ring.Pop(out));
  KB_CHECK_EQ(ring.Size(), 0U);
}

KB_TEST("can: lifecycle and configuration through CanControllerRef") {
  h::FakeCanController fake{};
  i::CanControllerRef can{fake};
  KB_CHECK(can.Context() == &fake);
  i::CanRxRing<8U> ring{};
  const i::CanControllerConfig config{};
  KB_CHECK_EQ(can.Start(), Status::NotReady);
  KB_CHECK_EQ(can.TrySend(Frame(0x701U)), Status::NotReady);
  KB_CHECK_EQ(can.StartRecovery(), Status::NotReady);
  KB_CHECK_EQ(can.TxFree(), 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::Stopped);
  KB_CHECK_EQ(can.Configure({.bitrate = 0U}, kNodeFilters, i::CanRxSinkRef{ring}),
              Status::InvalidArgument);
  KB_CHECK_EQ(can.Start(), Status::NotReady); // a refused Configure keeps nothing
  fake.FailConfigure(Status::Fault);
  KB_CHECK_EQ(can.Configure(config, kNodeFilters, i::CanRxSinkRef{ring}), Status::Fault);
  fake.FailConfigure(Status::Ok);
  KB_CHECK_EQ(can.Configure(config, kNodeFilters, i::CanRxSinkRef{ring}), Status::Ok);
  KB_CHECK_EQ(fake.Filters().size(), 2U);
  KB_CHECK_EQ(fake.Config().bitrate, 500000U);
  KB_CHECK_EQ(can.Configure(config, kNodeFilters, i::CanRxSinkRef{ring}), Status::Ok); // stopped
  KB_CHECK(can.BusStatus().state == i::CanBusState::Stopped);
  fake.FailStart(Status::BusError);
  KB_CHECK_EQ(can.Start(), Status::BusError);
  fake.FailStart(Status::Ok);
  KB_CHECK_EQ(can.Start(), Status::Ok);
  KB_CHECK_EQ(can.Start(), Status::Ok); // already on the bus
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorActive);
  KB_CHECK_EQ(can.Configure(config, kNodeFilters, i::CanRxSinkRef{ring}), Status::Busy);
  KB_CHECK_EQ(can.StartRecovery(), Status::Ok); // nothing to recover
  KB_CHECK_EQ(can.Stop(), Status::Ok);
  KB_CHECK_EQ(can.Stop(), Status::Ok);
  KB_CHECK(can.BusStatus().state == i::CanBusState::Stopped);
  fake.SetLoopbackSupported(false);
  KB_CHECK_EQ(can.Configure({.mode = i::CanMode::Loopback}, kNodeFilters, i::CanRxSinkRef{ring}),
              Status::Unsupported);
}

KB_TEST("can: non-blocking send, transmit slots and order") {
  h::FakeCanController fake{3U};
  i::CanControllerRef can{fake};
  i::CanRxRing<8U> ring{};
  KB_REQUIRE(can.Configure({}, kNodeFilters, i::CanRxSinkRef{ring}) == Status::Ok);
  KB_REQUIRE(can.Start() == Status::Ok);
  KB_CHECK_EQ(can.TxFree(), 3U);
  KB_CHECK_EQ(can.TrySend(Frame(0x800U)), Status::InvalidArgument);
  KB_CHECK_EQ(can.TrySend(Frame(0x701U, 9U)), Status::InvalidArgument);
  KB_CHECK_EQ(can.TrySend(Frame(0x181U)), Status::Ok);
  KB_CHECK_EQ(can.TrySend(Frame(0x281U)), Status::Ok);
  KB_CHECK_EQ(can.TrySend(Frame(0x381U)), Status::Ok);
  KB_CHECK_EQ(can.TxFree(), 0U);
  KB_CHECK_EQ(can.TrySend(Frame(0x481U)), Status::Full);
  KB_CHECK_EQ(fake.Transmit(1U), 1U);
  KB_CHECK_EQ(can.TxFree(), 1U);
  KB_CHECK_EQ(can.TrySend(Frame(0x481U)), Status::Ok);
  KB_CHECK_EQ(fake.Transmit(), 3U);
  KB_REQUIRE(fake.Sent().size() == 4U);
  KB_CHECK(fake.Sent()[0].id == 0x181U && fake.Sent()[1].id == 0x281U &&
           fake.Sent()[2].id == 0x381U && fake.Sent()[3].id == 0x481U);
  KB_CHECK_EQ(ring.Size(), 0U); // Normal mode: own frames do not come back
  KB_CHECK_EQ(can.TrySend(Frame(0x701U)), Status::Ok);
  KB_CHECK_EQ(can.Stop(), Status::Ok);
  KB_CHECK_EQ(fake.Queued(), 0U); // dropped by Stop
  KB_CHECK_EQ(can.TrySend(Frame(0x701U)), Status::NotReady);
}

KB_TEST("can: receive into the sink with time stamps, filtered, losses counted") {
  h::FakeCanController fake{};
  i::CanControllerRef can{fake};
  CountingSink sink{};
  KB_REQUIRE(can.Configure({}, kNodeFilters, i::CanRxSinkRef{sink}) == Status::Ok);
  KB_CHECK(!fake.Deliver(Frame(0x000U), kb::Instant{5U})); // stopped: nothing heard
  KB_CHECK_EQ(sink.pushes, 0U);
  KB_REQUIRE(can.Start() == Status::Ok);
  KB_CHECK(fake.Deliver(Frame(0x605U, 8U), kb::Instant{1234U}));
  KB_CHECK_EQ(sink.last.frame.id, 0x605U);
  KB_CHECK_EQ(sink.last.at.Us(), 1234U);
  KB_CHECK(!fake.Deliver(Frame(0x606U), kb::Instant{1300U})); // filtered, not a loss
  KB_CHECK_EQ(sink.pushes, 1U);
  KB_CHECK_EQ(can.BusStatus().rx_lost, 0U);
  sink.full = true;
  KB_CHECK(!fake.Deliver(Frame(0x000U), kb::Instant{1400U}));
  KB_CHECK_EQ(can.BusStatus().rx_lost, 1U);
  fake.LoseFrames(2U);
  KB_CHECK_EQ(can.BusStatus().rx_lost, 3U);
  KB_CHECK(sink.full);
  sink.full = false;
  KB_CHECK_EQ(can.Stop(), Status::Ok);
  KB_CHECK(!fake.Deliver(Frame(0x000U), kb::Instant{1500U})); // never after Stop
  KB_CHECK_EQ(sink.pushes, 2U);
  KB_REQUIRE(can.Configure({}, kNodeFilters, i::CanRxSinkRef{sink}) == Status::Ok);
  KB_CHECK_EQ(can.BusStatus().rx_lost, 0U); // counted since Configure
}

KB_TEST("can: fault confinement states and automatic bus-off recovery") {
  h::FakeCanController fake{};
  i::CanControllerRef can{fake};
  i::CanRxRing<8U> ring{};
  KB_REQUIRE(can.Configure({}, kNodeFilters, i::CanRxSinkRef{ring}) == Status::Ok);
  KB_REQUIRE(can.Start() == Status::Ok);
  fake.SetErrorCounters(95U, 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorActive);
  fake.SetErrorCounters(96U, 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorWarning);
  fake.SetErrorCounters(0U, 96U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorWarning);
  fake.SetErrorCounters(127U, 127U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorWarning);
  fake.SetErrorCounters(128U, 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorPassive);
  KB_CHECK_EQ(can.TrySend(Frame(0x081U)), Status::Ok); // passive still sends
  fake.SetErrorCounters(0U, 128U);
  const i::CanControllerStatus passive = can.BusStatus();
  KB_CHECK(passive.state == i::CanBusState::ErrorPassive);
  KB_CHECK(passive.tx_errors == 0U && passive.rx_errors == 128U);
  fake.SetErrorCounters(255U, 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorPassive);
  fake.SetErrorCounters(256U, 0U);
  const i::CanControllerStatus off = can.BusStatus();
  KB_CHECK(off.state == i::CanBusState::Recovering); // Automatic: recovering at once
  KB_CHECK_EQ(off.bus_off_count, 1U);
  KB_CHECK_EQ(fake.Queued(), 0U); // the queued frame was lost
  KB_CHECK_EQ(can.TrySend(Frame(0x081U)), Status::BusError);
  KB_CHECK_EQ(can.TxFree(), 0U);
  KB_CHECK(!fake.Deliver(Frame(0x000U), kb::Instant{1U}));
  KB_CHECK_EQ(can.StartRecovery(), Status::Ok); // already recovering
  fake.FinishRecovery();
  const i::CanControllerStatus back = can.BusStatus();
  KB_CHECK(back.state == i::CanBusState::ErrorActive);
  KB_CHECK(back.tx_errors == 0U && back.rx_errors == 0U && back.bus_off_count == 1U);
  KB_CHECK_EQ(can.TrySend(Frame(0x081U)), Status::Ok);
}

KB_TEST("can: manual bus-off policy waits for StartRecovery") {
  h::FakeCanController fake{};
  i::CanControllerRef can{fake};
  i::CanRxRing<8U> ring{};
  KB_REQUIRE(can.Configure({.bus_off = i::CanBusOffPolicy::Manual}, kNodeFilters,
                           i::CanRxSinkRef{ring}) == Status::Ok);
  KB_REQUIRE(can.Start() == Status::Ok);
  fake.SetErrorCounters(300U, 0U);
  KB_CHECK(can.BusStatus().state == i::CanBusState::BusOff);
  fake.FinishRecovery(); // bus-off does not end by itself
  KB_CHECK(can.BusStatus().state == i::CanBusState::BusOff);
  KB_CHECK_EQ(can.TrySend(Frame(0x081U)), Status::BusError);
  KB_CHECK_EQ(can.StartRecovery(), Status::Ok);
  KB_CHECK(can.BusStatus().state == i::CanBusState::Recovering);
  fake.FinishRecovery();
  KB_CHECK(can.BusStatus().state == i::CanBusState::ErrorActive);
  KB_CHECK_EQ(can.Stop(), Status::Ok);
  KB_CHECK_EQ(can.Start(), Status::Ok);
  KB_CHECK_EQ(can.BusStatus().bus_off_count, 1U); // counted since Configure, not since Start
}

KB_TEST("can: listen-only refuses to send; loopback returns own frames to the sink") {
  h::FakeCanController fake{};
  i::CanControllerRef can{fake};
  i::CanRxRing<8U> ring{};
  KB_REQUIRE(can.Configure({.mode = i::CanMode::ListenOnly}, kNodeFilters, i::CanRxSinkRef{ring}) ==
             Status::Ok);
  KB_REQUIRE(can.Start() == Status::Ok);
  KB_CHECK_EQ(can.TrySend(Frame(0x605U)), Status::Unsupported);
  KB_CHECK(fake.Deliver(Frame(0x605U), kb::Instant{7U}));
  KB_REQUIRE(can.Stop() == Status::Ok);
  KB_REQUIRE(can.Configure({.mode = i::CanMode::Loopback}, kNodeFilters, i::CanRxSinkRef{ring}) ==
             Status::Ok);
  KB_REQUIRE(can.Start() == Status::Ok);
  KB_CHECK_EQ(can.TrySend(Frame(0x605U)), Status::Ok);
  KB_CHECK_EQ(can.TrySend(Frame(0x701U)), Status::Ok); // sent, filtered out on the way back
  KB_CHECK_EQ(fake.Transmit(8U, kb::Instant{99U}), 2U);
  i::CanRxFrame out{};
  KB_REQUIRE(ring.Pop(out)); // the listen-only frame
  KB_CHECK_EQ(out.at.Us(), 7U);
  KB_REQUIRE(ring.Pop(out));
  KB_CHECK_EQ(out.frame.id, 0x605U);
  KB_CHECK_EQ(out.at.Us(), 99U);
  KB_CHECK(!ring.Pop(out));
}
