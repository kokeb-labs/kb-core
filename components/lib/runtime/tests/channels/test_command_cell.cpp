// kb::runtime::CommandCell<T> (ADR-0041 point 5, G10): every row of the Poll table (done,
// superseded reads Lost(Busy), pending, an ack of another epoch), the sequence through the wrap at
// 0, a restarted sender (a new epoch, a lower sequence, the old ack still in the observation) with
// every command applied exactly once and every ticket reported correctly, an epoch change in
// flight, the epoch wrap, a restarted receiver that skips the waiting command, Submit before
// Attach, a torn read that keeps the last command, and the plain-data rules. Expected values are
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
  std::array<uint8_t, 3U> b{}; // 3 bytes: Command<Wide> would end in padding
};
static_assert(sizeof(Wide{}.b) == 3U, "the size the padding test relies on");

using Cell = rt::CommandCell<Setpoint>;
using Sender = rt::CommandSender<Setpoint>;
using Receiver = rt::CommandReceiver<Setpoint>;

constexpr uint32_t kE1 = 1U;   // a sender incarnation
constexpr uint32_t kE2 = 2U;   // the next one
const rt::CommandAck kNoAck{}; // no ack seen yet

static_assert(rt::CellValue<rt::Command<Setpoint>> && rt::CommandValue<Setpoint>);
static_assert(!rt::CommandValue<Wide>, "padding after the header words does not compile");
static_assert(sizeof(rt::Command<Setpoint>) == (sizeof(Setpoint) + 8U), "8 bytes over sizeof(T)");
static_assert(sizeof(rt::CommandAck) == 12U && kb::utils::PaddingFree<rt::CommandAck>,
              "an ack can sit in an observation cell");
static_assert(!std::is_copy_constructible_v<Sender> && !std::is_copy_assignable_v<Sender>);
static_assert(!std::is_copy_constructible_v<Receiver> && !std::is_copy_assignable_v<Receiver>);

rt::CommandAck Ack(uint32_t seq, Status s = Status::Ok, uint32_t epoch = kE1) noexcept {
  rt::CommandAck a{};
  a.applied_seq = seq;
  a.epoch = epoch;
  a.Complete(s);
  return a;
}

// Takes the next command; `ack` is what the receiver would publish.
// The command is applied at once: the ack is complete with Ok.
bool Take(Receiver& in, Setpoint& v, rt::CommandAck& ack) noexcept {
  const bool taken = in.Take(v, ack);
  if (taken) {
    ack.Complete(Status::Ok);
  }
  return taken;
}

// A cell that already holds a command (a sender that ran before).
void Seed(Cell& cell, uint32_t seq, uint32_t epoch = kE1) noexcept {
  cell.Publish(rt::Command<Setpoint>{seq, epoch, Setpoint{9.0F, 9U}});
}

} // namespace

KB_TEST("command: Submit gives Pending with the sequence, the receiver takes it once") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  const kb::Outcome o = out.Submit(Setpoint{1.5F, 2U});
  KB_CHECK(o.Kind() == kb::OutcomeKind::Pending);
  KB_CHECK_EQ(o.Ticket(), 1U);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 1U);
  KB_CHECK_EQ(ack.epoch, kE1);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK(v.amps == 1.5F);
  KB_CHECK(!Take(in, v, ack)); // the same command is not taken twice
}

KB_TEST("command: Submit before Attach is refused and publishes nothing") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  const kb::Outcome o = out.Submit(Setpoint{1.0F, 1U});
  KB_CHECK(o.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(o.Code() == Status::NotReady);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(!Take(in, v, ack));
  KB_CHECK_EQ(cell.Publishes(), 0U);
}

KB_TEST("command: Poll is Done when the ack names the ticket, with the receiver's status") {
  Cell cell{};
  Sender out{cell};
  out.Attach(kE1, kNoAck);
  const kb::Completion ok = out.Poll(5U, Ack(5U, Status::Ok));
  KB_CHECK(ok.state == CompletionState::Done);
  KB_CHECK(ok.status == Status::Ok);
  const kb::Completion bad = out.Poll(5U, Ack(5U, Status::InvalidArgument));
  KB_CHECK(bad.state == CompletionState::Done);
  KB_CHECK(bad.status == Status::InvalidArgument);
  KB_CHECK(!bad.IsDoneOk());
}

KB_TEST("command: a newer applied command reads Lost(Busy); an older or no ack reads Pending") {
  Cell cell{};
  Sender out{cell};
  out.Attach(kE1, kNoAck);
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
  Sender out{cell};
  out.Attach(kE1, kNoAck);
  KB_CHECK(out.Poll(0xFFFFFFFFU, Ack(1U)).state == CompletionState::Lost);
  KB_CHECK(out.Poll(0xFFFFFFFFU, Ack(0xFFFFFFFFU)).state == CompletionState::Done);
  KB_CHECK(out.Poll(1U, Ack(0xFFFFFFFFU)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(0x80000000U, Ack(0xFFFFFFFFU)).state == CompletionState::Lost);
}

KB_TEST("command: an ack of another epoch is Pending, never Done or Lost") {
  Cell cell{};
  Sender out{cell};
  out.Attach(kE2, kNoAck);
  KB_CHECK(out.Poll(5U, Ack(5U, Status::Ok, kE1)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(5U, Ack(9U, Status::Ok, kE1)).state == CompletionState::Pending);
  KB_CHECK(out.Poll(5U, Ack(5U, Status::Ok, kE2)).state == CompletionState::Done);
  KB_CHECK(out.Poll(5U, Ack(9U, Status::Ok, kE2)).state == CompletionState::Lost);
}

KB_TEST("command: latest wins; the superseded ticket reads Lost, the latest reads Done") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  const uint32_t first = out.Submit(Setpoint{1.0F, 1U}).Ticket();
  const uint32_t second = out.Submit(Setpoint{2.0F, 2U}).Ticket();
  KB_CHECK_EQ(first, 1U);
  KB_CHECK_EQ(second, 2U);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 2U);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK(out.Poll(first, ack).state == CompletionState::Lost);
  KB_CHECK(out.Poll(first, ack).status == Status::Busy);
  KB_CHECK(out.Poll(second, ack).state == CompletionState::Done);
  KB_CHECK(out.Poll(second, Ack(1U)).state == CompletionState::Pending);
}

KB_TEST("command: the sequence wraps through 0 and never sends 0") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck, 0xFFFFFFFEU);
  in.Attach();
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 1U}).Ticket(), 0xFFFFFFFEU);
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 2U}).Ticket(), 0xFFFFFFFFU);
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 0xFFFFFFFFU);
  const uint32_t wrapped = out.Submit(Setpoint{0.0F, 3U}).Ticket();
  KB_CHECK_EQ(wrapped, 1U); // not 0
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 1U);
  KB_CHECK_EQ(v.mode, 3U);
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 4U}).Ticket(), 2U);
  // The Poll of the ticket before the wrap reads the one after it as newer.
  KB_CHECK(out.Poll(0xFFFFFFFFU, ack).state == CompletionState::Lost);
  // Attach with first_seq 0 starts at 1.
  Sender zero{cell};
  zero.Attach(kE2, kNoAck, 0U);
  KB_CHECK_EQ(zero.Submit(Setpoint{}).Ticket(), 1U);
}

KB_TEST("command: an empty cell has no command, and sequence 0 is never taken") {
  Cell cell{};
  Receiver in{cell};
  Setpoint v{};
  rt::CommandAck ack = Ack(77U);
  KB_CHECK(!Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 77U); // untouched
  Seed(cell, 5U);
  KB_CHECK(Take(in, v, ack));
  Seed(cell, 0U); // a hand-made command with sequence 0 means "none", whatever was taken before
  KB_CHECK(!Take(in, v, ack));
}

KB_TEST("command: a restarted sender at a lower sequence, old ack present: each applied once") {
  Cell cell{};
  Sender first{cell};
  Receiver in{cell};
  first.Attach(kE1, kNoAck);
  in.Attach();
  Setpoint v{};
  rt::CommandAck old_ack{};
  uint32_t applied = 0U;
  for (uint32_t i = 1U; i <= 5U; ++i) {
    KB_CHECK_EQ(first.Submit(Setpoint{0.0F, i}).Ticket(), i);
    KB_CHECK(Take(in, v, old_ack));
    ++applied;
  }
  KB_CHECK_EQ(old_ack.applied_seq, 5U);
  // The sender's core restarts: a new epoch, the sequence starts again at 1, the observation
  // still holds the old ack (5, epoch 1).
  Sender restarted{cell};
  restarted.Attach(kE2, kNoAck);
  rt::CommandAck ack = old_ack;
  for (uint32_t k = 1U; k <= 5U; ++k) {
    const uint32_t ticket = restarted.Submit(Setpoint{0.0F, 100U + k}).Ticket();
    KB_CHECK_EQ(ticket, k);
    // Before the receiver applies it: the old ack must not read Done or Lost.
    KB_CHECK(restarted.Poll(ticket, ack).state == CompletionState::Pending);
    KB_CHECK(Take(in, v, ack));
    ++applied;
    KB_CHECK_EQ(v.mode, 100U + k); // the new command ran, with its own payload
    KB_CHECK_EQ(ack.applied_seq, k);
    KB_CHECK_EQ(ack.epoch, kE2);
    const kb::Completion c = restarted.Poll(ticket, ack);
    KB_CHECK(c.state == CompletionState::Done);
    KB_CHECK(c.IsDoneOk());
    KB_CHECK(!Take(in, v, ack)); // not applied twice
  }
  KB_CHECK_EQ(applied, 10U);
}

KB_TEST("command: an epoch change in flight; the old command is replaced, the new one is taken") {
  Cell cell{};
  Sender first{cell};
  Receiver in{cell};
  first.Attach(kE1, kNoAck);
  in.Attach();
  KB_CHECK_EQ(first.Submit(Setpoint{0.0F, 1U}).Ticket(), 1U);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack)); // seq 1, epoch 1
  KB_CHECK_EQ(first.Submit(Setpoint{0.0F, 2U}).Ticket(), 2U);
  // Restart before the receiver took seq 2: the new sender's seq 1 (epoch 2) replaces it.
  Sender second{cell};
  second.Attach(kE2, kNoAck);
  KB_CHECK_EQ(second.Submit(Setpoint{0.0F, 50U}).Ticket(), 1U);
  KB_CHECK(Take(in, v, ack)); // seq 1 again, but another epoch: taken
  KB_CHECK_EQ(v.mode, 50U);
  KB_CHECK_EQ(ack.applied_seq, 1U);
  KB_CHECK_EQ(ack.epoch, kE2);
  KB_CHECK(second.Poll(1U, ack).state == CompletionState::Done);
  KB_CHECK(!Take(in, v, ack));
}

KB_TEST("command: the epoch wraps through 0; epoch 0 and 0xFFFFFFFF are both ordinary values") {
  Cell cell{};
  Receiver in{cell};
  in.Attach();
  Setpoint v{};
  rt::CommandAck ack{};
  Sender high{cell};
  high.Attach(0xFFFFFFFFU, kNoAck);
  KB_CHECK_EQ(high.Submit(Setpoint{0.0F, 1U}).Ticket(), 1U);
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.epoch, 0xFFFFFFFFU);
  KB_CHECK(high.Poll(1U, ack).state == CompletionState::Done);
  Sender zero{cell};
  zero.Attach(0U, ack); // the epoch after the wrap
  KB_CHECK_EQ(zero.Submit(Setpoint{0.0F, 2U}).Ticket(), 1U);
  KB_CHECK(zero.Poll(1U, ack).state == CompletionState::Pending); // the old sender's ack
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK_EQ(ack.epoch, 0U);
  KB_CHECK(zero.Poll(1U, ack).state == CompletionState::Done);
}

KB_TEST("command: Attach restarts the sequence at 1 under the new epoch") {
  Cell cell{};
  Seed(cell, 41U);
  Sender out{cell};
  out.Attach(kE2, kNoAck);
  KB_CHECK_EQ(out.Submit(Setpoint{}).Ticket(), 1U);
  KB_CHECK_EQ(out.Submit(Setpoint{}).Ticket(), 2U);
}

KB_TEST("command: a restarted receiver skips the waiting command; its sender stays Pending") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  const uint32_t ticket = out.Submit(Setpoint{0.0F, 1U}).Ticket();
  Receiver restarted{cell}; // the owner context restarted before it took the command
  restarted.Attach();
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(!Take(restarted, v, ack));
  KB_CHECK(out.Poll(ticket, Ack(0U)).state == CompletionState::Pending);
  // A command sent after the restart is taken.
  const uint32_t next = out.Submit(Setpoint{0.0F, 2U}).Ticket();
  KB_CHECK(Take(restarted, v, ack));
  KB_CHECK_EQ(ack.applied_seq, next);
  KB_CHECK_EQ(v.mode, 2U);
  KB_CHECK(out.Poll(ticket, ack).state == CompletionState::Lost);
}

KB_TEST("command: Attach on a cell left in the middle of a write skips what it can read") {
  Cell cell{};
  Seed(cell, 7U, kE2);
  const uint32_t even = rt::Load(cell.seq, std::memory_order_relaxed);
  // The sender is in the middle of a write: the sequence word is odd, the read is torn.
  rt::Store(cell.seq, even + 1U, std::memory_order_relaxed);
  Receiver in{cell};
  in.Attach(); // takes the header from the first two words: seq 7, epoch 2
  Setpoint v{};
  rt::CommandAck ack{};
  // The write ends with the same command: it is the one Attach skipped.
  rt::Store(cell.seq, even, std::memory_order_relaxed);
  KB_CHECK(!Take(in, v, ack));
  // A new command of the same epoch is taken.
  Seed(cell, 8U, kE2);
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 8U);
}

KB_TEST("command: without Attach a receiver takes the waiting command") {
  Cell cell{};
  Sender out{cell};
  out.Attach(kE1, kNoAck);
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 4U}).Ticket(), 1U);
  Receiver in{cell}; // no Attach
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(v.mode, 4U);
}

KB_TEST("command: a torn read keeps the last command and takes the next clean one") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 1U}).Ticket(), 1U);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack));
  // The sender is in the middle of the next write: the sequence word is odd.
  rt::Store(cell.seq, rt::Load(cell.seq, std::memory_order_relaxed) + 1U,
            std::memory_order_relaxed);
  v = Setpoint{3.0F, 3U};
  ack = Ack(55U);
  KB_CHECK(!Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 55U); // untouched
  KB_CHECK_EQ(v.mode, 3U);
  // The sender finishes by publishing the next command: it is taken.
  KB_CHECK_EQ(out.Submit(Setpoint{0.0F, 2U}).Ticket(), 2U);
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(ack.applied_seq, 2U);
  KB_CHECK_EQ(v.mode, 2U);
}

KB_TEST("command: a full round trip through an observation cell") {
  struct Obs {
    float actual;
    rt::CommandAck ack;
  };
  static_assert(sizeof(Obs{}.actual) == sizeof(float));
  Cell cell{};
  rt::SnapshotCell<Obs> obs_cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  const uint32_t ticket = out.Submit(Setpoint{2.5F, 1U}).Ticket();
  rt::SnapshotReader<Obs> view{obs_cell};
  const rt::FreshnessPolicy policy{1000U, 2000U};
  KB_CHECK(out.Poll(ticket, view.Read(kb::Instant{10U}, policy).value.ack).state ==
           CompletionState::Pending);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack));
  ack.Complete(Status::Ok);
  obs_cell.Publish(Obs{v.amps, ack});
  const kb::Completion done = out.Poll(ticket, view.Read(kb::Instant{20U}, policy).value.ack);
  KB_CHECK(done.IsDoneOk());
}

KB_TEST(
    "command: Attach never uses the epoch of the cell or of the ack, and returns the one used") {
  Cell cell{};
  Sender out{cell};
  // Nothing in the cell, nothing acked: the caller's epoch stands (0 is a value like any other).
  KB_CHECK_EQ(out.Attach(0U, kNoAck), 1U); // a zeroed cell holds epoch 0: moved up
  KB_CHECK_EQ(out.Attach(3U, kNoAck), 3U);
  Seed(cell, 5U, 7U);
  Sender next{cell};
  KB_CHECK_EQ(next.Attach(7U, kNoAck), 8U);                   // the cell's epoch
  KB_CHECK_EQ(next.Attach(9U, Ack(5U, Status::Ok, 9U)), 10U); // the ack's epoch
  KB_CHECK_EQ(next.Attach(8U, Ack(5U, Status::Ok, 9U)), 8U);  // free
  KB_CHECK_EQ(next.Attach(7U, Ack(5U, Status::Ok, 8U)), 9U);  // cell 7, then ack 8: two steps
  KB_CHECK_EQ(next.Attach(6U, Ack(5U, Status::Ok, 7U)), 6U);
  KB_CHECK_EQ(next.Attach(0xFFFFFFFFU, Ack(5U, Status::Ok, 0xFFFFFFFFU)), 0U); // wraps to 0
}

KB_TEST(
    "command: the caller repeats the old epoch; Attach picks another and each ticket is right") {
  Cell cell{};
  Sender first{cell};
  Receiver in{cell};
  first.Attach(kE1, kNoAck);
  in.Attach();
  Setpoint v{};
  rt::CommandAck ack{};
  for (uint32_t i = 1U; i <= 5U; ++i) {
    KB_CHECK_EQ(first.Submit(Setpoint{0.0F, i}).Ticket(), i);
    KB_CHECK(in.Take(v, ack));
    ack.Complete(Status::Ok);
  }
  // The sender's reset counter was in RAM and came back as 1: the cell and the ack show it.
  Sender restarted{cell};
  KB_CHECK_EQ(restarted.Attach(kE1, ack), 2U);
  uint32_t applied = 0U;
  for (uint32_t k = 1U; k <= 5U; ++k) {
    const uint32_t ticket = restarted.Submit(Setpoint{0.0F, 200U + k}).Ticket();
    KB_CHECK(restarted.Poll(ticket, ack).state == CompletionState::Pending);
    KB_CHECK(in.Take(v, ack));
    ++applied;
    KB_CHECK_EQ(v.mode, 200U + k);
    KB_CHECK(restarted.Poll(ticket, ack).state == CompletionState::Pending); // taken, not applied
    ack.Complete(Status::Ok);
    KB_CHECK(restarted.Poll(ticket, ack).IsDoneOk());
  }
  KB_CHECK_EQ(applied, 5U);
}

KB_TEST("command: residual, cell and ack wiped and the epoch repeated: the first command is not "
        "applied and its ticket stays Pending") {
  Cell cell{};
  Sender first{cell};
  Receiver in{cell};
  first.Attach(kE1, kNoAck);
  in.Attach();
  KB_CHECK_EQ(first.Submit(Setpoint{0.0F, 1U}).Ticket(), 1U);
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(Take(in, v, ack)); // the receiver remembers (1, epoch 1)
  ack.Complete(Status::Ok);
  // The sender's whole region is zeroed on its cold boot; the receiver keeps running. The cell
  // cannot show a new sender when the caller repeats the epoch.
  cell = Cell{};
  const rt::CommandAck wiped{};
  Sender reborn{cell};
  KB_CHECK_EQ(reborn.Attach(kE1, wiped), kE1);
  const uint32_t ticket = reborn.Submit(Setpoint{0.0F, 99U}).Ticket();
  KB_CHECK_EQ(ticket, 1U);
  KB_CHECK(!Take(in, v, ack)); // the same (sequence, epoch) as the last one taken
  KB_CHECK(reborn.Poll(ticket, wiped).state == CompletionState::Pending); // never Done or Lost
  // The next command differs in sequence and is heard.
  const uint32_t next = reborn.Submit(Setpoint{0.0F, 100U}).Ticket();
  KB_CHECK(Take(in, v, ack));
  KB_CHECK_EQ(v.mode, 100U);
  KB_CHECK_EQ(ack.applied_seq, next);
}

KB_TEST("command: an ack published before the command is applied reads Pending, not Done(Ok)") {
  Cell cell{};
  Sender out{cell};
  Receiver in{cell};
  out.Attach(kE1, kNoAck);
  in.Attach();
  const uint32_t ticket = out.Submit(Setpoint{0.0F, 1U}).Ticket();
  Setpoint v{};
  rt::CommandAck ack{};
  KB_CHECK(in.Take(v, ack));
  KB_CHECK_EQ(ack.applied, 0U);
  KB_CHECK(ack.status != Status::Ok);
  KB_CHECK(out.Poll(ticket, ack).state == CompletionState::Pending);
  ack.Complete(Status::InvalidArgument);
  KB_CHECK_EQ(ack.applied, 1U);
  const kb::Completion c = out.Poll(ticket, ack);
  KB_CHECK(c.state == CompletionState::Done);
  KB_CHECK(c.status == Status::InvalidArgument);
}

KB_TEST("command: an empty ack is all zeros, and a sender not attached yet holds epoch 0") {
  const rt::CommandAck empty{};
  KB_CHECK_EQ(empty.applied_seq, 0U);
  KB_CHECK_EQ(empty.epoch, 0U);
  KB_CHECK_EQ(empty.applied, 0U);
  Cell cell{};
  const Sender out{cell};
  // Before Attach() the sender's epoch is 0: an ack of epoch 0 is of "its" incarnation.
  KB_CHECK(out.Poll(3U, Ack(3U, Status::Ok, 0U)).state == CompletionState::Done);
  KB_CHECK(out.Poll(3U, Ack(3U, Status::Ok, kE1)).state == CompletionState::Pending);
}
