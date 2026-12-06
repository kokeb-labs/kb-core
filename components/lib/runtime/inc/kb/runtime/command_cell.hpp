/**
 * @file command_cell.hpp
 * @brief kb::runtime::CommandCell<T>, CommandSender<T>, CommandReceiver<T>,
 * CommandAck: a latest-wins command from one context to another, confirmed
 * against the receiver's own observation (ADR-0041 point 5, G10 and Q45).
 *
 * A command cell is a SnapshotCell of `Command<T>`: a sequence and the payload.
 * The sender is the cell's one writer and the receiver (the owner context) its
 * one reader. The receiver applies a command and writes a `CommandAck` (the
 * sequence it applied and the result) as a field of its own observation cell;
 * the sender reads that observation and calls Poll() with its ticket.
 *
 * | `Poll(ticket, ack)`                                    | Completion | |
 * ------------------------------------------------------ |
 * ----------------------------------- | | `ack.applied_seq == ticket` |
 * `Done(ack.status)`                  | | `ack.applied_seq` after `ticket`
 * (`WrapDiff > 0`)      | `Lost(Busy)`: superseded (Q45)      | | otherwise
 * (also `applied_seq == 0`, "nothing applied") | `Pending` |
 *
 * `Lost(Busy)` is the answer to Q45: once a newer command has been applied, the
 * sender cannot prove whether the older one ran, and ADR-0037 point 3 never
 * reports an effect the caller cannot prove. Sequence 0 means "no command" in a
 * zeroed cell, so Submit() skips it on wrap. Take() reports a sequence that
 * differs from the last one taken, not a greater one, so a restarted sender
 * (which may start again at a lower number) is still heard. A restarted
 * receiver calls Attach() and skips the command waiting in the cell (as an
 * owner restart skips a ring queue): its sender stays `Pending` until its own
 * deadline, which the sender's caller keeps on its own clock. An authority
 * epoch, if needed, is a field of `T`; the epoch rule of ADR-0037 point 6 is
 * unchanged. A command that was overwritten before the receiver took it is
 * never seen: latest wins.
 *
 * T must be a CellValue and `Command<T>` must be one too: a T that makes the
 * sequence word leave padding (an 8-byte-aligned T) does not compile; add
 * explicit reserved fields to T.
 *
 * Cost per call: the cell is `4 + sizeof(T)` bytes; 4 bytes of state in each
 * endpoint; Submit() is one SnapshotCell::Publish(); Take() is one cell read (a
 * handful of word loads, no lock, no loop of its own); Poll() is O(1) and reads
 * no cell.
 *
 * @code
 * kb::runtime::CommandCell<Setpoint> cell;                 // zeroed, never
 * constructed kb::runtime::CommandSender<Setpoint> out{cell};          // the
 * commanding context kb::runtime::CommandReceiver<Setpoint> in{cell}; // the
 * owner context out.Attach(); in.Attach(); const kb::Outcome o =
 * out.Submit(Setpoint{1.5F});        // Pending{ticket} Setpoint v{}; uint32_t
 * seq = 0U; if (in.Take(v, seq)) { apply(v); obs.ack = {seq, kb::Status::Ok};
 * obs_cell.Publish(obs); } const kb::Completion c = out.Poll(o.Ticket(),
 * observed.ack);
 * @endcode
 *
 * Experimental, like kb::runtime (components/lib/runtime/README.md,
 * docs/versioning.md).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_COMMAND_CELL_HPP
#define KB_RUNTIME_COMMAND_CELL_HPP

#include <array>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/outcome.hpp"
#include "kb/utils/status.hpp"

namespace kb::runtime {

/** @brief A command as the cell carries it: its sequence (never 0 once sent)
 * and the payload. */
template <typename T>
struct Command {
  uint32_t seq; ///< 1 and up, skipping 0 on wrap; 0 means "no command".
  T payload;    ///< The command's value.
};

/**
 * @brief True when T can be a command payload: a CellValue that keeps
 * Command<T> a CellValue (no padding between the sequence word and the
 * payload).
 */
template <typename T>
concept CommandValue = CellValue<T> && CellValue<Command<T>>;

/** @brief The cell a sender writes and a receiver reads. Zeroed, never
 * constructed. */
template <CommandValue T>
using CommandCell = SnapshotCell<Command<T>>;

/**
 * @brief What a receiver says about the commands it applied: a field of its
 * observation cell. The zero value means "nothing applied yet".
 */
struct CommandAck {
  uint32_t applied_seq{0U};           ///< The last command the receiver applied.
  kb::Status status{kb::Status::Ok};  ///< The result of that command.
  std::array<uint8_t, 3U> reserved{}; ///< Explicit padding; keep zero.
};

namespace detail {

/// The sequence word the cell holds (0 for a zeroed cell): a clean copy if one
/// is available, else the first word, which is the sequence and is one atomic
/// load even while a write is open.
template <typename T>
[[nodiscard]] inline uint32_t CellSeq(const CommandCell<T>& cell) noexcept {
  Command<T> value{};
  uint32_t publishes = 0U;
  const bool clean = cell.TryRead(value, publishes);
  return clean ? value.seq : Load(cell.words[0], std::memory_order_relaxed);
}

} // namespace detail

/**
 * @brief The commanding side: the cell's one writer, in one context. Not
 * copyable.
 */
template <CommandValue T>
class CommandSender {
public:
  /** @brief A sender of `cell`, which must outlive it. Call Attach() before the
   * first Submit(). */
  explicit CommandSender(CommandCell<T>& cell) noexcept : cell_(&cell) {}

  CommandSender(const CommandSender&) = delete;
  CommandSender& operator=(const CommandSender&) = delete;
  ~CommandSender() = default;

  /** @brief The next sequence continues the cell's (a restarted sender does not
   * repeat one). */
  void Attach() noexcept {
    next_ = nextAfter(detail::CellSeq<T>(*cell_));
  }

  /**
   * @brief Publishes `value` as the latest command. Never refused: a command
   * still waiting is replaced (latest wins).
   * @return `Pending` with the command's sequence as the ticket.
   */
  [[nodiscard]] kb::Outcome Submit(const T& value) noexcept {
    const uint32_t seq = next_;
    cell_->Publish(Command<T>{seq, value});
    next_ = nextAfter(seq);
    return kb::Outcome::Pending(seq);
  }

  /**
   * @brief Where the command `ticket` is, against the receiver's latest `ack`
   * (the table in the file comment). Reads no cell.
   */
  [[nodiscard]] kb::Completion Poll(uint32_t ticket, const CommandAck& ack) const noexcept {
    kb::Completion c{};
    if (ack.applied_seq == ticket) {
      c.state = kb::CompletionState::Done;
      c.status = ack.status;
    } else if ((ack.applied_seq != 0U) && (WrapDiff(ack.applied_seq, ticket) > 0)) {
      c.state = kb::CompletionState::Lost;
      c.status = kb::Status::Busy;
    } else {
      // Pending (the default): the receiver has not reached it, or applied
      // nothing yet.
    }
    return c;
  }

private:
  /// The sequence after `seq`, never 0.
  [[nodiscard]] static constexpr uint32_t nextAfter(uint32_t seq) noexcept {
    const uint32_t next = seq + 1U;
    return (next == 0U) ? 1U : next;
  }

  CommandCell<T>* cell_;
  uint32_t next_{1U};
};

/**
 * @brief The owner context's side: the cell's one reader. Not copyable.
 */
template <CommandValue T>
class CommandReceiver {
public:
  /** @brief A receiver of `cell`, which must outlive it. */
  explicit CommandReceiver(const CommandCell<T>& cell) noexcept : cell_(&cell) {}

  CommandReceiver(const CommandReceiver&) = delete;
  CommandReceiver& operator=(const CommandReceiver&) = delete;
  ~CommandReceiver() = default;

  /** @brief Skips the command the cell holds now: only a command sent after
   * this is taken. */
  void Attach() noexcept {
    last_ = detail::CellSeq<T>(*cell_);
  }

  /**
   * @brief Takes the latest command if it is new and the copy is clean.
   * @param out The payload (written only when true is returned).
   * @param seq Its sequence, for the CommandAck (written only when true is
   * returned).
   * @return True for a command whose sequence differs from the last one taken.
   * A torn read, an empty cell or the command already taken return false and
   * keep the last one.
   */
  [[nodiscard]] bool Take(T& out, uint32_t& seq) noexcept {
    Command<T> value{};
    uint32_t publishes = 0U;
    const bool clean = cell_->TryRead(value, publishes);
    const bool fresh = clean && (value.seq != 0U) && (value.seq != last_);
    if (fresh) {
      out = value.payload;
      seq = value.seq;
      last_ = value.seq;
    }
    return fresh;
  }

private:
  const CommandCell<T>* cell_;
  uint32_t last_{0U};
};

} // namespace kb::runtime

#endif // KB_RUNTIME_COMMAND_CELL_HPP
