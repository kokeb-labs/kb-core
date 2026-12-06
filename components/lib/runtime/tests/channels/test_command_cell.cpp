// kb::runtime::CommandCell<T> (ADR-0041 point 5, G10): every row of the Poll
// table (done, superseded reads Lost(Busy), pending), the sequence through the
// wrap at 0, a restarted sender that starts again at a lower number and is
// still heard, a restarted receiver that skips the waiting command, a torn read
// that keeps the last command, and the plain-data rules. Expected values are
// written out as numbers, not computed by the rule under test.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstdint>
#include <type_traits>

#include "kb/runtime/command_cell.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;
using kb::CompletionState;
using kb::Status;

namespace {

struct Setpoint {
  float amps{0.0F};
  uint32_t mode{0U};
};

struct Wide {
  uint64_t big{0U}; // 8-byte aligned: Command<Wide> would have a hole after the
                    // sequence word
};

using Cell = rt::CommandCell<Setpoint>;
using Sender = rt::CommandSender<Setpoint>;
using Receiver = rt::CommandReceiver<Setpoint>;

static_assert(rt::CellValue<rt::Command<Setpoint>> && rt::CommandValue<Setpoint>);
static_assert(!rt::CommandValue<Wide>, "a hole after the sequence word does not compile");
static_assert(sizeof(rt::Command<Setpoint>) == (sizeof(Setpoint) + 4U), "4 bytes over sizeof(T)");
static_assert(sizeof(rt::CommandAck) == 8U && kb::utils::PaddingFree<rt::CommandAck>,
              "an ack can sit in an observation cell");
static_assert(!std::is_copy_constructible_v<Sender> && !std::is_copy_assignable_v<Sender>);
static_assert(!std::is_copy_constructible_v<Receiver> && !std::is_copy_assignable_v<Receiver>);

rt::CommandAck Ack(uint32_t seq, Status s = Status::Ok) noexcept {
  rt::CommandAck a{};
  a.applied_seq = seq;
  a.status = s;
  return a;
}

// A cell that already holds a command with sequence `seq` (a sender that ran
// before).
void Seed(Cell& cell, uint32_t seq) noexcept {
  cell.Publish(rt::Command<Setpoint>{seq, Setpoint{9.0F, 9U}});
}

} // namespace

KB_TEST("command: Submit gives Pending with the sequence, the receiver takes "
        "it once") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  const kb::Outcome o = out.Submit(Setpoint{1.5F, 2U});
  KB_CHECK(o.Kind() == kb::OutcomeKind::Pending);
  KB_CHECK_EQ(o.Ticket(), 1U);
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 1U);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK(v.amps == 1.5F);
  KB_CHECK(!in.Take(v, seq)); // the same command is not taken twice
}

KB_TEST("command: Poll is Done when the ack names the ticket, with the "
        "receiver's status") {
  Cell cell{};
  const Sender out{cell};
  const kb::Completion ok = out.Poll(5U, Ack(5U, Status::Ok));
  KB_CHECK(ok.state == CompletionState::Done);
  KB_CHECK(ok.status == Status::Ok);
  const kb::Completion bad = out.Poll(5U, Ack(5U, Status::InvalidArgument));
  KB_CHECK(bad.state == CompletionState::Done);
  KB_CHECK(bad.status == Status::InvalidArgument);
  KB_CHECK(!bad.IsDoneOk());
}

KB_TEST("command: a newer applied command reads Lost(Busy); an older or no ack "
        "reads Pending") {
  Cell cell{};
  const Sender out{cell};
  const kb::Completion lost = out.Poll(5U, Ack(6U));
  KB_CHECK(lost.state == CompletionState::Lost);
  KB_CHECK(lost.status == Status::Busy);
  const kb::Completion far = out.Poll(5U, Ack(900U));
  KB_CHECK(far.state == CompletionState::Lost);
  KB_CHECK(out.Poll(5U, Ack(4U)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(5U, Ack(1U)).state == CompletionState::Pending);
  // Nothing applied yet (0) is not "after" a ticket that sits near the wrap.
  KB_CHECK(out.Poll(5U, Ack(0U)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(0xFFFFFFFEU, Ack(0U)).state == CompletionState::Pending);
}

KB_TEST("command: Poll is wrap-aware") {
  Cell cell{};
  const Sender out{cell};
  KB_CHECK(out.Poll(0xFFFFFFFFU, Ack(1U)).state == CompletionState::Lost);
  KB_CHECK(out.Poll(0xFFFFFFFFU, Ack(0xFFFFFFFFU)).state == CompletionState::Done);
  KB_CHECK(out.Poll(1U, Ack(0xFFFFFFFFU)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(0x80000000U, Ack(0xFFFFFFFFU)).state == CompletionState::Lost);
}

KB_TEST("command: latest wins; the superseded ticket reads Lost, the latest "
        "reads Done") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  const uint32_t first = out.Submit(Setpoint{1.0F, 1U}).Ticket();
  const uint32_t second = out.Submit(Setpoint{2.0F, 2U}).Ticket();
  KB_CHECK_EQ(first, 1U);
  KB_CHECK_EQ(second, 2U);
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 2U);
  KB_CHECK_EQ(v.mode, 2U);
  const rt::CommandAck ack = Ack(seq);
  KB_CHECK(out.Poll(first, ack).state == CompletionState::Lost);
  KB_CHECK(out.Poll(first, ack).status == Status::Busy);
  KB_CHECK(out.Poll(second, ack).state == CompletionState::Done);
  KB_CHECK(out.Poll(second, Ack(1U)).state == CompletionState::Pending);
}

KB_TEST("command: the sequence wraps through 0 and never sends 0") {
  Cell cell{};
  Seed(cell, 0xFFFFFFFEU);
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(!in.Take(v, seq)); // Attach skipped the seeded command
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 1U}).Ticket(), 0xFFFFFFFFU);
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 0xFFFFFFFFU);
  const kb::Outcome wrapped = out.Submit(Setpoint{0.0F, 2U});
  KB_CHECK_EQ(wrapped.Ticket(), 1U); // not 0
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 1U);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 3U}).Ticket(), 2U);
}

KB_TEST("command: an empty cell has no command, and sequence 0 is never taken") {
  Cell cell{};
  Receiver in{cell};
  Setpoint v{};
  uint32_t seq = 77U;
  KB_CHECK(!in.Take(v, seq));
  KB_CHECK_EQ(seq, 77U); // untouched
  Seed(cell, 5U);
  KB_CHECK(in.Take(v, seq));
  Seed(cell, 0U); // a hand-made command with sequence 0 means "none", whatever
                  // was taken before
  KB_CHECK(!in.Take(v, seq));
}

KB_TEST("command: a restarted sender that starts again at a lower number is "
        "still heard") {
  Cell cell{};
  Sender first{cell};
  Receiver in{cell};
  first.Attach();
  in.Attach();
  for (uint32_t i = 0U; i < 5U; ++i) {
    KB_CHECK_EQ(first.Submit(Setpoint{0.0F, i}).Ticket(), i + 1U);
  }
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 5U);
  // A new sender that never calls Attach() starts again at 1: lower, but
  // different.
  Sender restarted{cell};
  KB_CHECK_EQ(restarted.Submit(Setpoint{0.0F, 100U}).Ticket(), 1U);
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 1U);
  KB_CHECK_EQ(v.mode, 100U);
}

KB_TEST("command: Attach continues the cell's sequence and reads a cell that "
        "holds one") {
  Cell cell{};
  Seed(cell, 41U);
  Sender out{cell};
  out.Attach();
  KB_CHECK_EQ(out.Submit(Setpoint{}).Ticket(), 42U);
  Cell fresh{};
  Sender from_zero{fresh};
  from_zero.Attach();
  KB_CHECK_EQ(from_zero.Submit(Setpoint{}).Ticket(), 1U);
}

KB_TEST("command: Attach on a cell left in the middle of a write still "
        "continues its sequence") {
  Cell cell{};
  Seed(cell, 7U);
  // The old sender stopped after it began a write: the sequence word is odd,
  // the read is torn.
  rt::Store(cell.seq, rt::Load(cell.seq, std::memory_order_relaxed) + 1U,
            std::memory_order_relaxed);
  Sender out{cell};
  out.Attach();
  KB_CHECK_EQ(out.Submit(Setpoint{}).Ticket(), 8U);
}

KB_TEST("command: a restarted receiver skips the waiting command; its sender "
        "stays Pending") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  const uint32_t ticket = out.Submit(Setpoint{0.0F, 1U}).Ticket();
  Receiver restarted{cell}; // the owner context restarted before it took the command
  restarted.Attach();
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(!restarted.Take(v, seq));
  KB_CHECK(out.Poll(ticket, Ack(0U)).state == CompletionState::Pending);
  // A command sent after the restart is taken.
  const uint32_t next = out.Submit(Setpoint{0.0F, 2U}).Ticket();
  KB_CHECK(restarted.Take(v, seq));
  KB_CHECK_EQ(seq, next);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK(out.Poll(ticket, Ack(seq)).state == CompletionState::Lost);
}

KB_TEST("command: without Attach a receiver takes the waiting command") {
  Cell cell{};
  Sender out{cell};
  out.Attach();
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 4U}).Ticket(), 1U);
  Receiver in{cell}; // no Attach
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(v.mode, 4U);
}

KB_TEST("command: a torn read keeps the last command and takes the next clean "
        "one") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 1U}).Ticket(), 1U);
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  // The sender is in the middle of the next write: the sequence word is odd.
  rt::Store(cell.seq, rt::Load(cell.seq, std::memory_order_relaxed) + 1U,
            std::memory_order_relaxed);
  v = Setpoint{3.0F, 3U};
  seq = 55U;
  KB_CHECK(!in.Take(v, seq));
  KB_CHECK_EQ(seq, 55U); // untouched
  KB_CHECK_EQ(v.mode, 3U);
  // The sender finishes by publishing the next command: it is taken.
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 2U}).Ticket(), 2U);
  KB_CHECK(in.Take(v, seq));
  KB_CHECK_EQ(seq, 2U);
  KB_CHECK_EQ(v.mode, 2U);
}

KB_TEST("command: a full round trip through an observation cell") {
  struct Obs {
    float actual;
    rt::CommandAck ack;
  };
  Cell cell{};
  rt::SnapshotCell<Obs> obs_cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach();
  in.Attach();
  const uint32_t ticket = out.Submit(Setpoint{2.5F, 1U}).Ticket();
  rt::SnapshotReader<Obs> view{obs_cell};
  const rt::FreshnessPolicy policy{1000U, 2000U};
  KB_CHECK(out.Poll(ticket, view.Read(kb::Instant{10U}, policy).value.ack).state ==
           CompletionState::Pending);
  Setpoint v{};
  uint32_t seq = 0U;
  KB_CHECK(in.Take(v, seq));
  obs_cell.Publish(Obs{v.amps, Ack(seq, Status::Ok)});
  const kb::Completion done = out.Poll(ticket, view.Read(kb::Instant{20U}, policy).value.ack);
  KB_CHECK(done.IsDoneOk());
}
