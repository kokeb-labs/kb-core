/**
 * @file request_ring.hpp
 * @brief kb::runtime::RingCell, RingProducer and RingConsumer: commands that run exactly once, from
 * one producer context to one owner context, with completions the owner keeps (ADR-0037 point 5).
 *
 * For exactly-once commands only (secure-element operations, service moves, configuration pushes,
 * SDO-driven writes). A setpoint or intent is a latest-wins SnapshotCell, not a ring.
 *
 * The cell has two halves, each written by one side only:
 *
 * | Words | Writer | What |
 * | --- | --- | --- |
 * | `head`, `producer_epoch`, `slots[N]` | the producer | requests: id, producer epoch, payload |
 * | `tail`, `owner_epoch`, `records[N]` | the owner | completions, record (id - 1) % N |
 *
 * Why it is built this way (review finding B2, a mailbox that reported done a request that never
 * ran):
 *
 * - The consumer copies a request out and advances `tail` before it runs the handler, and holds
 *   no pointer into the ring across the handler. The copy is what runs; the slot is free at once.
 * - A record carries the request's id twice (`id_begin` first, `id_end` last). Poll() takes it
 *   only when both ids are the ticket's, so a reused or half-written record is never read as this
 *   request's result. Ids are never reused (within 2^32 posts), so a record with the ticket's id
 *   proves the request ran, also after an owner restart.
 * - A slot is posted again only after the request N posts back completed (or its owner restarted
 *   and skipped it), so a request still running is never reported Lost.
 * - Poll() writes nothing shared, and the caller's deadline is the caller's own (it compares its
 *   own clock): giving up frees nothing, so nothing can be reused under a request still queued.
 * - One producer context per ring (review 2 M2). Two live producers on one ring would race on
 *   the same slot word by word, and nothing in a plain-word ring can detect that; a composition
 *   gives each producer context its own ring, and the endpoints cannot be copied, so one
 *   RingProducer object is the one producer. The producer epoch covers a restart of that context:
 *   the new run's Attach() moves `producer_epoch`, the old run's object is refused and its tickets
 *   read `Lost`, and the consumer drops the slots it left queued.
 * - An owner restart (RingConsumer::Attach) moves `owner_epoch` and skips what was queued; those
 *   tickets read `Lost` (effect unknown, never claimed).
 *
 * Ids are the post count plus one and are compared wrap-safely; once every 2^32 posts an id is 0,
 * a valid ticket like any other (an Outcome's kind, not its ticket, says Pending). A record lives
 * until the request N posts later completes; a ticket polled after that reads `Lost`. A ring
 * starts from a zeroed cell (head 0), so by the time id 0 is posted its record holds an earlier
 * id and a zeroed record is never read as request 0's.
 *
 * Cost, all inline: Post() is R + 4 word stores and 5 loads (R = request words); Drain() per
 * request is R + 3 loads, one store, the handler (a template argument, inlined) and P + 5 stores
 * (P = reply words); Poll() is P + 6 loads and one fence. No lock, no call through a pointer; a
 * ring is never on a real-time path (its latency is at least one owner step).
 *
 * @code
 * kb::runtime::RingCell<Cmd, Reply, 8U> cell;                      // zeroed, never constructed
 * kb::runtime::RingConsumer<Cmd, Reply, 8U> owner{cell};            // owner context
 * owner.Attach();
 * kb::runtime::RingProducer<Cmd, Reply, 8U> app{cell};              // the one producer context
 * app.Attach();
 * const kb::Outcome o = app.Post(cmd);                              // Pending{id} or Refused
 * owner.Drain([](const Cmd& c) noexcept { return Apply(c); }, 1U);  // owner step
 * const kb::Completion c = app.Poll(o.Ticket(), &reply);
 * @endcode
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_REQUEST_RING_HPP
#define KB_RUNTIME_REQUEST_RING_HPP

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/outcome.hpp"
#include "kb/utils/result.hpp"
#include "kb/utils/status.hpp"

namespace kb::runtime {

/** @brief One request slot: written by the producer only. */
template <CellValue Req>
struct RingSlot {
  SharedWord id;                                 ///< The request's id.
  SharedWord epoch;                              ///< The producer epoch it was posted under.
  std::array<SharedWord, kWordsOf<Req>> payload; ///< The request, ToWords() order.
};

/** @brief One completion record: written by the owner only, `id_begin` first and `id_end` last. */
template <CellValue Reply>
struct RingRecord {
  SharedWord id_begin; ///< The id of the request this record is about (written first).
  SharedWord status;   ///< The handler's kb::Status.
  SharedWord detail;   ///< The handler's detail code.
  std::array<SharedWord, kWordsOf<Reply>> reply; ///< The reply, ToWords() order (when Ok).
  SharedWord id_end;                             ///< The same id (written last).
};

/**
 * @brief A request ring with owner-kept completions. Plain data: zero it, never construct it.
 * @tparam N Request slots and completion records, a power of two (so ids map to slots across the
 * 2^32 wrap).
 */
template <CellValue Req, CellValue Reply, std::size_t N>
struct RingCell {
  static_assert((N != 0U) && ((N & (N - 1U)) == 0U), "N must be a power of two");

  // Producer words.
  SharedWord head;                    ///< Posts so far (the last id posted).
  SharedWord producer_epoch;          ///< Moves when a producer attaches.
  std::array<RingSlot<Req>, N> slots; ///< Requests, slot (id - 1) % N.
  // Owner words.
  SharedWord tail;                          ///< Requests taken so far.
  SharedWord owner_epoch;                   ///< Moves when the owner attaches; 0 before the first.
  std::array<RingRecord<Reply>, N> records; ///< Completions, record (id - 1) % N.
};

namespace detail {
/// The epoch after `e`, never 0: a zeroed cell has epoch 0, so 0 means "never attached".
[[nodiscard]] constexpr uint32_t NextEpoch(uint32_t e) noexcept {
  return ((e + 1U) == 0U) ? 1U : (e + 1U);
}

/// A Completion with its three fields.
[[nodiscard]] constexpr kb::Completion MakeCompletion(kb::CompletionState state, kb::Status status,
                                                      uint32_t detail) noexcept {
  kb::Completion c{};
  c.state = state;
  c.status = status;
  c.detail = detail;
  return c;
}
} // namespace detail

/**
 * @brief The one producer of a RingCell: posts requests and polls their completions. Lives in the
 * producer context and writes only the producer words. It keeps, per ticket, the owner epoch the
 * request was posted under, so it can tell an owner restart from a slow owner.
 */
template <CellValue Req, CellValue Reply, std::size_t N>
class RingProducer {
public:
  /** @brief The producer of `cell`, which must outlive it. Attach() before the first Post(). */
  explicit RingProducer(RingCell<Req, Reply, N>& cell) noexcept : cell_(&cell) {}
  RingProducer(const RingProducer&) = delete; // a copy would be a second live producer (M2)
  RingProducer& operator=(const RingProducer&) = delete;
  RingProducer(RingProducer&&) = delete;
  RingProducer& operator=(RingProducer&&) = delete;
  ~RingProducer() noexcept = default;

  /**
   * @brief Takes the producer side at the start of a run of the producer context: moves
   * `producer_epoch`, cutting off what an earlier run of the context left behind.
   */
  void Attach() noexcept {
    epoch_ = detail::NextEpoch(Load(cell_->producer_epoch, std::memory_order_relaxed));
    Store(cell_->producer_epoch, epoch_, std::memory_order_release);
    tickets_ = {};
  }

  /**
   * @brief Posts `request`.
   * @return `Pending(id)`; `Refused(Full)` when the oldest of the last N requests has not
   * completed; `Refused(NotReady)` before Attach() or before the owner attached; `Refused(Busy)`
   * when a later run of the producer context attached since (this object is cut off).
   */
  [[nodiscard]] kb::Outcome Post(const Req& request) noexcept {
    kb::Outcome result = kb::Outcome::Refused(kb::Status::NotReady);
    const uint32_t owner = Load(cell_->owner_epoch, std::memory_order_acquire);
    const uint32_t head = Load(cell_->head, std::memory_order_relaxed); // its own word
    const uint32_t tail = Load(cell_->tail, std::memory_order_acquire);
    if ((epoch_ == 0U) || (owner == 0U)) {
      // Not attached, or the owner never started: nothing would take the request.
    } else if (Load(cell_->producer_epoch, std::memory_order_relaxed) != epoch_) {
      result = kb::Outcome::Refused(kb::Status::Busy);
    } else if (((head - tail) >= static_cast<uint32_t>(N)) || unfinished(head % N, owner)) {
      result = kb::Outcome::Refused(kb::Status::Full);
    } else {
      const uint32_t id = head + 1U;
      RingSlot<Req>& slot = cell_->slots[head % N];
      Store(slot.id, id, std::memory_order_relaxed);
      Store(slot.epoch, epoch_, std::memory_order_relaxed);
      StoreWords(slot.payload, ToWords(request), std::memory_order_relaxed);
      tickets_[head % N] = Ticket{id, owner, true};
      Store(cell_->head, id, std::memory_order_release); // publishes the slot
      result = kb::Outcome::Pending(id);
    }
    return result;
  }

  /**
   * @brief Where request `id` is: Pending, Done with the owner's status, or Lost. Reads only;
   * writes nothing shared. A caller with a deadline compares its own clock and stops polling.
   * @param reply Receives the reply when the answer is Done with Ok (may be null).
   */
  [[nodiscard]] kb::Completion Poll(uint32_t id, Reply* reply = nullptr) const noexcept {
    kb::Completion result{};
    const Ticket& t = tickets_[(id - 1U) % N];
    const RingRecord<Reply>& rec = cell_->records[(id - 1U) % N];
    // Seqlock order: the end marker first, the body, a fence, then the begin marker.
    const uint32_t end = Load(rec.id_end, std::memory_order_acquire);
    const uint32_t status = Load(rec.status, std::memory_order_relaxed);
    const uint32_t detail = Load(rec.detail, std::memory_order_relaxed);
    const Words<Reply> words = LoadWords(rec.reply, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    const bool clean = Load(rec.id_begin, std::memory_order_relaxed) == end;
    const bool owner_moved = Load(cell_->owner_epoch, std::memory_order_acquire) != t.owner_epoch;
    const bool producer_moved = Load(cell_->producer_epoch, std::memory_order_relaxed) != epoch_;
    if ((epoch_ != 0U) && clean && (end == id)) {
      result = detail::MakeCompletion(kb::CompletionState::Done, static_cast<kb::Status>(status),
                                      detail);
      if ((reply != nullptr) && (result.status == kb::Status::Ok)) {
        *reply = FromWords<Reply>(words);
      }
    } else if ((epoch_ == 0U) || (!t.valid) || (t.id != id)) {
      // Not this producer's ticket, or one older than its last N posts.
      result = detail::MakeCompletion(kb::CompletionState::Lost, kb::Status::InvalidArgument, id);
    } else if (owner_moved || producer_moved) {
      // The owner restarted, or a later run of the producer context took over. (A record reused
      // by a later post cannot be seen here: that post replaced this ticket first.)
      result = detail::MakeCompletion(kb::CompletionState::Lost, kb::Status::NotReady, end);
    } else {
      result = detail::MakeCompletion(kb::CompletionState::Pending, kb::Status::NotReady, 0U);
    }
    return result;
  }

private:
  struct Ticket {
    uint32_t id{0U};          ///< The request's id (0 is a real id once every 2^32 posts).
    uint32_t owner_epoch{0U}; ///< The owner epoch it was posted under.
    bool valid{false};        ///< A post filled this ticket (review 2 m1: not `id != 0`).
  };

  /// True while the request whose ticket and record sit at `index` may still complete: taken or
  /// queued under the current owner, and its record not yet written. Its ticket and record are
  /// then kept, so a request that ran is never reported Lost because a newer one took its place.
  [[nodiscard]] bool unfinished(std::size_t index, uint32_t owner) const noexcept {
    const Ticket& t = tickets_[index];
    const uint32_t end = Load(cell_->records[index].id_end, std::memory_order_acquire);
    return t.valid && (t.owner_epoch == owner) && (WrapDiff(end, t.id) < 0);
  }

  RingCell<Req, Reply, N>* cell_;
  uint32_t epoch_{0U};
  std::array<Ticket, N> tickets_{};
};

/** @brief What the consumer runs on each request copy: `kb::Result<Reply>(const Req&) noexcept`. */
template <typename H, typename Req, typename Reply>
concept RingHandler = requires(H& h, const Req& r) {
  { h(r) } noexcept -> std::same_as<kb::Result<Reply>>;
};

/**
 * @brief The owner side of a RingCell: takes requests in order and writes their completions. Lives
 * in the owner context and writes only the owner words.
 */
template <CellValue Req, CellValue Reply, std::size_t N>
class RingConsumer {
public:
  /** @brief The consumer of `cell`, which must outlive it. Attach() before the first Drain(). */
  explicit RingConsumer(RingCell<Req, Reply, N>& cell) noexcept : cell_(&cell) {}
  RingConsumer(const RingConsumer&) = delete; // a copy would be a second live owner
  RingConsumer& operator=(const RingConsumer&) = delete;
  RingConsumer(RingConsumer&&) = delete;
  RingConsumer& operator=(RingConsumer&&) = delete;
  ~RingConsumer() noexcept = default;

  /**
   * @brief Takes the owner side: skips every request still queued (this run cannot know whether an
   * earlier run started them) and moves `owner_epoch`, so their tickets read `Lost`.
   */
  void Attach() noexcept {
    Store(cell_->tail, Load(cell_->head, std::memory_order_acquire), std::memory_order_release);
    epoch_ = detail::NextEpoch(Load(cell_->owner_epoch, std::memory_order_relaxed));
    Store(cell_->owner_epoch, epoch_, std::memory_order_release);
  }

  /**
   * @brief Runs up to `max` queued requests in order: copy the slot, advance `tail`, then run
   * `handler(copy)` and write the record. A slot from an older producer epoch is dropped.
   * @return How many requests were taken (run or dropped).
   */
  template <typename Handler>
    requires RingHandler<Handler, Req, Reply>
  std::size_t Drain(Handler&& handler, std::size_t max) noexcept {
    std::size_t taken = 0U;
    const uint32_t head = Load(cell_->head, std::memory_order_acquire);
    const uint32_t producer = Load(cell_->producer_epoch, std::memory_order_acquire);
    uint32_t tail = Load(cell_->tail, std::memory_order_relaxed); // its own word
    while ((epoch_ != 0U) && (tail != head) && (taken < max)) {
      const RingSlot<Req>& slot = cell_->slots[tail % N];
      const uint32_t id = Load(slot.id, std::memory_order_relaxed);
      const uint32_t slot_epoch = Load(slot.epoch, std::memory_order_relaxed);
      const Req copy = FromWords<Req>(LoadWords(slot.payload, std::memory_order_relaxed));
      tail += 1U;
      Store(cell_->tail, tail, std::memory_order_release); // the slot is free from here
      if ((slot_epoch == producer) && (id == tail)) {
        writeRecord(id, handler(copy));
      }
      ++taken;
    }
    return taken;
  }

private:
  void writeRecord(uint32_t id, const kb::Result<Reply>& r) noexcept {
    RingRecord<Reply>& rec = cell_->records[(id - 1U) % N];
    Store(rec.id_begin, id, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    Store(rec.status, static_cast<uint32_t>(r.Error()), std::memory_order_relaxed);
    Store(rec.detail, r.Detail(), std::memory_order_relaxed);
    StoreWords(rec.reply, ToWords(r.Value()), std::memory_order_relaxed); // zero on failure
    Store(rec.id_end, id, std::memory_order_release);
  }

  RingCell<Req, Reply, N>* cell_;
  uint32_t epoch_{0U};
};

} // namespace kb::runtime

#endif // KB_RUNTIME_REQUEST_RING_HPP
