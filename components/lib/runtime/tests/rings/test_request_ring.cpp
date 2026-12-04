// The request ring (request_ring.hpp): ids, Full, completions keyed by id and epoch, copy-then-
// advance, a poll that writes nothing, a producer restart, an owner restart, record reuse and the
// 2^32 id wrap, request 0 included (review 2 m1). The B2 tests fail on the old mailbox (a slot
// pointer held across the handler, a timed-out wait that freed the slot). Review 2 M2: one
// producer per ring, so an endpoint cannot be copied into a second live producer.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <atomic>
#include <cstdint>
#include <type_traits>

#include "kb/runtime/request_ring.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

struct Cmd {
  uint32_t op{0U};
  int32_t arg{0};
};

struct Reply {
  int32_t value{0};
};

using Cell = rt::RingCell<Cmd, Reply, 4U>;
using Producer = rt::RingProducer<Cmd, Reply, 4U>;
using Consumer = rt::RingConsumer<Cmd, Reply, 4U>;

static_assert(!std::is_copy_constructible_v<Producer> && !std::is_copy_assignable_v<Producer> &&
                  !std::is_move_constructible_v<Producer>,
              "review 2 M2: one producer object per ring, never a copy");
static_assert(!std::is_copy_constructible_v<Consumer> && !std::is_move_constructible_v<Consumer>,
              "one owner object per ring");

Cmd MakeCmd(uint32_t op, int32_t arg) noexcept {
  Cmd c{};
  c.op = op;
  c.arg = arg;
  return c;
}

// Doubles the argument; op 9 fails with Fault and detail 77.
kb::Result<Reply> Double(const Cmd& c) noexcept {
  Reply r{};
  r.value = c.arg * 2;
  return (c.op == 9U) ? kb::Result<Reply>::Failure(kb::Status::Fault, 77U)
                      : kb::Result<Reply>::Success(r);
}

} // namespace

KB_TEST("ring: before Attach nothing is posted or run") {
  Cell cell{};
  Producer p{cell};
  Consumer c{cell};
  KB_CHECK(p.Post(MakeCmd(1U, 1)).Code() == kb::Status::NotReady);
  p.Attach();
  KB_CHECK(p.Post(MakeCmd(1U, 1)).Code() == kb::Status::NotReady); // the owner never attached
  KB_CHECK_EQ(c.Drain(Double, 8U), 0U);
}

KB_TEST("ring: either side not attached: nothing is posted, nothing is run") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  KB_CHECK(p.Post(MakeCmd(1U, 1)).Code() == kb::Status::NotReady); // the owner is there, not it
  p.Attach();
  KB_CHECK(p.Post(MakeCmd(1U, 1)).Kind() == kb::OutcomeKind::Pending);
  Consumer idle{cell}; // a consumer object that never attached
  KB_CHECK_EQ(idle.Drain(Double, 8U), 0U);
  KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
}

KB_TEST("ring: attaching moves the epochs 1, 2, ..., never through 0") {
  Cell cell{};
  Producer p{cell};
  p.Attach();
  KB_CHECK_EQ(rt::Load(cell.producer_epoch, std::memory_order_relaxed), 1U);
  p.Attach();
  KB_CHECK_EQ(rt::Load(cell.producer_epoch, std::memory_order_relaxed), 2U);
  rt::Store(cell.owner_epoch, 0xFFFFFFFFU, std::memory_order_relaxed);
  Consumer c{cell};
  c.Attach();
  KB_CHECK_EQ(rt::Load(cell.owner_epoch, std::memory_order_relaxed), 1U); // 0 means never attached
}

KB_TEST("ring: N = 1 is a ring too") {
  rt::RingCell<Cmd, Reply, 1U> cell{};
  rt::RingConsumer<Cmd, Reply, 1U> c{cell};
  c.Attach();
  rt::RingProducer<Cmd, Reply, 1U> p{cell};
  p.Attach();
  const uint32_t id = p.Post(MakeCmd(1U, 4)).Ticket();
  KB_CHECK(p.Post(MakeCmd(1U, 5)).Code() == kb::Status::Full);
  const kb::Completion pending = p.Poll(id);
  KB_CHECK(pending.state == kb::CompletionState::Pending);
  KB_CHECK_EQ(pending.detail, 0U);
  KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
  KB_CHECK(p.Poll(id).IsDoneOk());
}

KB_TEST("ring: a new producer run on a ring its old run filled waits for the owner to take them") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer old_run{cell};
  old_run.Attach();
  for (int32_t i = 0; i < 4; ++i) {
    static_cast<void>(old_run.Post(MakeCmd(1U, i)));
  }
  Producer fresh{cell}; // its tickets are empty, but the four slots are still queued
  fresh.Attach();
  KB_CHECK(fresh.Post(MakeCmd(1U, 9)).Code() == kb::Status::Full);
  KB_CHECK_EQ(c.Drain(Double, 1U), 1U); // dropped: an old run's request
  KB_CHECK(fresh.Post(MakeCmd(1U, 9)).Kind() == kb::OutcomeKind::Pending);
}

KB_TEST("ring: post, drain, poll gives Done with the reply; a failure keeps status and detail") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const kb::Outcome a = p.Post(MakeCmd(1U, 21));
  const kb::Outcome b = p.Post(MakeCmd(9U, 0));
  KB_CHECK(a.Kind() == kb::OutcomeKind::Pending);
  KB_CHECK_EQ(a.Ticket(), 1U);
  KB_CHECK_EQ(b.Ticket(), 2U);
  Reply reply{};
  KB_CHECK(p.Poll(a.Ticket(), &reply).state == kb::CompletionState::Pending);
  KB_CHECK_EQ(c.Drain(Double, 8U), 2U);
  const kb::Completion done = p.Poll(a.Ticket(), &reply);
  KB_CHECK(done.IsDoneOk());
  KB_CHECK_EQ(reply.value, 42);
  const kb::Completion failed = p.Poll(b.Ticket(), &reply);
  KB_CHECK(failed.state == kb::CompletionState::Done);
  KB_CHECK(failed.status == kb::Status::Fault);
  KB_CHECK_EQ(failed.detail, 77U);
  KB_CHECK_EQ(reply.value, 42); // a failed reply is not copied out
}

KB_TEST("ring: N posts fill it (Full, nothing done); one drain frees a slot") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  for (int32_t i = 0; i < 4; ++i) {
    KB_CHECK(p.Post(MakeCmd(1U, i)).Kind() == kb::OutcomeKind::Pending);
  }
  const kb::Outcome full = p.Post(MakeCmd(1U, 4));
  KB_CHECK(full.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(full.Code() == kb::Status::Full);
  KB_CHECK_EQ(c.Drain(Double, 1U), 1U);
  KB_CHECK(p.Post(MakeCmd(1U, 4)).Kind() == kb::OutcomeKind::Pending);
}

KB_TEST("B2: the consumer runs its copy; a slot is posted again only once its request completed") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  for (int32_t i = 0; i < 4; ++i) {
    static_cast<void>(p.Post(MakeCmd(1U, 10 + i)));
  }
  // During the first request's handler its slot is overwritten (as a racing writer would) and the
  // producer tries to post into it. The old mailbox held a pointer into that slot and ran the new
  // payload under the old id; here the handler has its own copy, and the post waits for completion.
  int32_t seen_before = 0;
  int32_t seen_after = 0;
  kb::Status during = kb::Status::Ok;
  auto handler = [&](const Cmd& cmd) noexcept {
    if (during == kb::Status::Ok) {
      seen_before = cmd.arg;
      during = p.Post(MakeCmd(1U, 99)).Code();
      rt::StoreWords(cell.slots[0].payload, rt::ToWords(MakeCmd(1U, -1)),
                     std::memory_order_relaxed);
      seen_after = cmd.arg;
    }
    Reply r{};
    r.value = cmd.arg;
    return kb::Result<Reply>::Success(r);
  };
  KB_CHECK_EQ(c.Drain(handler, 1U), 1U);
  KB_CHECK(during == kb::Status::Full); // request 1 was still running
  KB_CHECK_EQ(seen_before, 10);
  KB_CHECK_EQ(seen_after, 10);
  Reply reply{};
  KB_CHECK(p.Poll(1U, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 10);
  KB_CHECK_EQ(p.Post(MakeCmd(1U, 99)).Ticket(), 5U); // request 1 completed: its slot is free
  KB_CHECK(p.Poll(1U, &reply).IsDoneOk());           // and its record is kept until 5 completes
  KB_CHECK_EQ(c.Drain(handler, 8U), 4U);
  KB_CHECK(p.Poll(5U, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 99);
  KB_CHECK(p.Poll(1U).state == kb::CompletionState::Lost); // its record was reused
}

KB_TEST("ring: after an owner restart, a skipped request does not hold its slot") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  for (int32_t i = 0; i < 4; ++i) {
    static_cast<void>(p.Post(MakeCmd(1U, i)));
  }
  Consumer restarted{cell};
  restarted.Attach(); // skips all four
  KB_CHECK(p.Post(MakeCmd(1U, 7)).Kind() == kb::OutcomeKind::Pending);
  KB_CHECK(p.Poll(1U).state == kb::CompletionState::Lost);
}

KB_TEST("B2: a caller that gives up writes nothing; the request still runs once and reports Done") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const uint32_t id = p.Post(MakeCmd(1U, 5)).Ticket();
  const Cell before = cell;
  // The caller's own deadline passes: it stops polling. Poll reads only, so nothing shared moves
  // (the old mailbox freed the slot on a timeout, and the next post reused it).
  KB_CHECK(p.Poll(id).state == kb::CompletionState::Pending);
  KB_CHECK_EQ(rt::Load(cell.tail, std::memory_order_relaxed),
              rt::Load(before.tail, std::memory_order_relaxed));
  KB_CHECK_EQ(rt::Load(cell.head, std::memory_order_relaxed), 1U);
  const uint32_t next = p.Post(MakeCmd(1U, 6)).Ticket();
  KB_CHECK_EQ(next, 2U);
  int32_t runs = 0;
  auto handler = [&](const Cmd& cmd) noexcept {
    ++runs;
    Reply r{};
    r.value = cmd.arg;
    return kb::Result<Reply>::Success(r);
  };
  KB_CHECK_EQ(c.Drain(handler, 8U), 2U);
  KB_CHECK_EQ(runs, 2);
  Reply reply{};
  KB_CHECK(p.Poll(id, &reply).IsDoneOk()); // a late Done is still reported
  KB_CHECK_EQ(reply.value, 5);
  KB_CHECK(p.Poll(next, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 6);
}

KB_TEST("B2: a restarted producer context cuts off its old run; those slots are dropped, not run") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer first{cell};
  first.Attach();
  const uint32_t queued = first.Post(MakeCmd(1U, 1)).Ticket();
  Producer second{cell}; // the producer context restarted: its new run attaches
  second.Attach();
  KB_CHECK(first.Post(MakeCmd(1U, 2)).Code() == kb::Status::Busy);
  const uint32_t ok = second.Post(MakeCmd(1U, 3)).Ticket();
  int32_t runs = 0;
  auto handler = [&](const Cmd& cmd) noexcept {
    ++runs;
    Reply r{};
    r.value = cmd.arg;
    return kb::Result<Reply>::Success(r);
  };
  KB_CHECK_EQ(c.Drain(handler, 8U), 2U);
  KB_CHECK_EQ(runs, 1);
  KB_CHECK(first.Poll(queued).state == kb::CompletionState::Lost);
  Reply reply{};
  KB_CHECK(second.Poll(ok, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 3);
}

KB_TEST("ring: an owner restart skips the queue; those tickets read Lost, not Pending forever") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const uint32_t done = p.Post(MakeCmd(1U, 1)).Ticket();
  KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
  const uint32_t queued = p.Post(MakeCmd(1U, 2)).Ticket();
  Consumer restarted{cell};
  restarted.Attach();
  KB_CHECK_EQ(restarted.Drain(Double, 8U), 0U);
  KB_CHECK(p.Poll(queued).state == kb::CompletionState::Lost);
  // A request whose record the old run finished is still reported: the record proves it ran.
  KB_CHECK(p.Poll(done).IsDoneOk());
  const uint32_t after = p.Post(MakeCmd(1U, 3)).Ticket();
  KB_CHECK_EQ(restarted.Drain(Double, 8U), 1U);
  KB_CHECK(p.Poll(after).IsDoneOk());
}

KB_TEST("ring: a reused record reads Lost; an unknown ticket reads Lost") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const uint32_t first = p.Post(MakeCmd(1U, 1)).Ticket();
  for (uint32_t i = 0U; i < 4U; ++i) { // N = 4 more completions reuse record 0
    KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
    static_cast<void>(p.Post(MakeCmd(1U, 2)));
  }
  KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
  KB_CHECK(p.Poll(first).state == kb::CompletionState::Lost);
  KB_CHECK(p.Poll(1000U).state == kb::CompletionState::Lost);
}

KB_TEST("review 2 N1: id 0 on a fresh producer is not its ticket and reads Lost, InvalidArgument") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer old_run{cell};
  old_run.Attach();
  for (uint32_t i = 0U; i < 4U; ++i) { // the old run writes every record, record 3 with id 4
    static_cast<void>(old_run.Post(MakeCmd(1U, 1)));
    KB_CHECK_EQ(c.Drain(Double, 8U), 1U);
  }
  Producer fresh{cell}; // a new run: none of its tickets is filled yet
  fresh.Attach();
  const kb::Completion zero = fresh.Poll(0U); // the ticket slot of id 0 is empty, not "id 0"
  KB_CHECK(zero.state == kb::CompletionState::Lost);
  KB_CHECK(zero.status == kb::Status::InvalidArgument);
  KB_CHECK_EQ(zero.detail, 0U);
}

KB_TEST("ring: ids cross 2^32 (through 0) and still match their records") {
  Cell cell{};
  rt::Store(cell.head, 0xFFFFFFFEU, std::memory_order_relaxed); // as if 2^32 - 2 posts ran
  rt::Store(cell.tail, 0xFFFFFFFEU, std::memory_order_relaxed);
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const uint32_t a = p.Post(MakeCmd(1U, 1)).Ticket();
  const uint32_t b = p.Post(MakeCmd(1U, 2)).Ticket();
  const uint32_t d = p.Post(MakeCmd(1U, 3)).Ticket();
  KB_CHECK_EQ(a, 0xFFFFFFFFU);
  KB_CHECK_EQ(b, 0U);
  KB_CHECK_EQ(d, 1U);
  KB_CHECK_EQ(c.Drain(Double, 8U), 3U);
  Reply reply{};
  KB_CHECK(p.Poll(a, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 2);
  KB_CHECK(p.Poll(b, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 4);
  KB_CHECK(p.Poll(d, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 6);
}

KB_TEST("ring: Drain takes at most max requests per call") {
  Cell cell{};
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  for (int32_t i = 0; i < 3; ++i) {
    static_cast<void>(p.Post(MakeCmd(1U, i)));
  }
  KB_CHECK_EQ(c.Drain(Double, 2U), 2U);
  KB_CHECK_EQ(c.Drain(Double, 2U), 1U);
  KB_CHECK_EQ(c.Drain(Double, 2U), 0U);
}

KB_TEST("review 2 m1: request 0 at the 2^32 wrap keeps its slot and ticket while it runs") {
  Cell cell{};
  rt::Store(cell.head, 0xFFFFFFFFU, std::memory_order_relaxed); // as if 2^32 - 1 posts ran
  rt::Store(cell.tail, 0xFFFFFFFFU, std::memory_order_relaxed);
  // Record 3 as such a ring left it: the request 4 posts before id 0 (id 2^32 - 4) wrote it.
  rt::Store(cell.records[3].id_begin, 0xFFFFFFFCU, std::memory_order_relaxed);
  rt::Store(cell.records[3].id_end, 0xFFFFFFFCU, std::memory_order_relaxed);
  Consumer c{cell};
  c.Attach();
  Producer p{cell};
  p.Attach();
  const kb::Outcome zero = p.Post(MakeCmd(1U, 1));
  KB_CHECK(zero.Kind() == kb::OutcomeKind::Pending);
  KB_CHECK_EQ(zero.Ticket(), 0U);
  KB_CHECK(p.Poll(0U).state == kb::CompletionState::Pending);
  for (int32_t i = 2; i <= 4; ++i) {
    KB_CHECK(p.Post(MakeCmd(1U, i)).Kind() == kb::OutcomeKind::Pending);
  }
  KB_CHECK(p.Post(MakeCmd(1U, 5)).Code() == kb::Status::Full);
  kb::Status during = kb::Status::Ok;
  kb::CompletionState polled = kb::CompletionState::Done;
  auto handler = [&](const Cmd& cmd) noexcept {
    if (during == kb::Status::Ok) {
      during = p.Post(MakeCmd(1U, 6)).Code(); // request 0 still runs: its slot is not free
      polled = p.Poll(0U).state;              // and it is not Lost
    }
    return Double(cmd);
  };
  KB_CHECK_EQ(c.Drain(handler, 1U), 1U);
  KB_CHECK(during == kb::Status::Full);
  KB_CHECK(polled == kb::CompletionState::Pending);
  Reply reply{};
  KB_CHECK(p.Poll(0U, &reply).IsDoneOk());
  KB_CHECK_EQ(reply.value, 2);
  KB_CHECK_EQ(p.Post(MakeCmd(1U, 6)).Ticket(), 4U); // now its slot is free
}
