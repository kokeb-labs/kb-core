// clang-format off
/**
 * @file command_cell.hpp
 * @brief kb::runtime::CommandCell<T>, CommandSender<T>, CommandReceiver<T>, CommandAck: a
 * latest-wins command from one context to another, confirmed against the receiver's own
 * observation (ADR-0041 point 5, G10 and Q45).
 *
 * A command cell is a SnapshotCell of `Command<T>`: a sequence, the sender's epoch and the
 * payload. The sender is the cell's one writer and the receiver (the owner context) its one
 * reader. The receiver applies a command and writes a `CommandAck` (the sequence and epoch it
 * applied, and the result) as a field of its own observation cell; the sender reads that
 * observation and calls Poll() with its ticket.
 *
 * Epoch: the sender's incarnation number. Attach(epoch, ack) takes the epoch the caller supplies and
 * moves it up (by one, until it differs) when it equals the epoch in the cell or in the receiver's
 * latest ack, and returns the epoch it used, for the log. A new epoch is a new sender: its sequence
 * starts again at 1 and the receiver takes its first command although the sequence may equal or lie
 * below the last one it took; Poll() never reads an ack of another epoch as `Done` or `Lost`, so an
 * ack of the old sender is not taken for the new one's.
 *
 * What the cell cannot detect: when the cell and the ack are both wiped (the sender's whole
 * region is zeroed on its cold boot) while the receiver keeps running with its remembered last
 * (sequence, epoch), and the caller supplies that same epoch again, nothing in the cell shows a new
 * sender. The receiver then does not take the first command whose sequence equals its remembered
 * one (only that one); its ticket reads `Pending` until the sender's own deadline, never `Done` or
 * `Lost`. So the epoch source must survive the sender's cold boot or be unique per boot: a counter
 * kept in retained or backup-domain memory, or a boot-time random (TRNG) word. The runtime or HAL
 * that composes the images supplies it, once per sender start; a counter in plain RAM zeroed at
 * boot is not enough.
 *
 * | `Poll(ticket, ack)`                                  | Completion                          |
 * | ---------------------------------------------------- | ----------------------------------- |
 * | `ack.epoch` is not the sender's epoch                | `Pending`                           |
 * | `ack.applied_seq == ticket` and `ack.applied`         | `Done(ack.status)`                  |
 * | `ack.applied_seq == ticket`, not yet `applied`       | `Pending` (taken, not complete)     |
 * | `ack.applied_seq` after `ticket` (`WrapDiff > 0`)    | `Lost(Busy)`: superseded (Q45)      |
 * | otherwise (also `applied_seq == 0`: nothing applied) | `Pending`                           |
 *
 * `Lost(Busy)` is the answer to Q45: once a newer command has been applied, the sender cannot
 * prove whether the older one ran, and ADR-0037 point 3 never reports an effect the caller cannot
 * prove. Sequence 0 means "no command" in a zeroed cell, so Submit() skips it on wrap. Take()
 * reports a command whose sequence or epoch differs from the last one taken. A restarted receiver
 * calls Attach() and skips the command waiting in the cell (as an owner restart skips a ring
 * queue): its sender stays `Pending` until its own deadline, which the sender's caller keeps on
 * its own clock; an Attach() that overlaps a write may also skip the command being written, with
 * the same result. A command overwritten before the receiver took it is never seen: latest wins.
 * Submit() before Attach() is refused (`NotReady`). An authority epoch, if needed, is a field of
 * `T`; the epoch rule of ADR-0037 point 6 is unchanged.
 *
 * T must be a CellValue and `Command<T>` must be one too: a T that leaves padding after the two
 * header words (an 8-byte-aligned T is fine, a 3-byte one is not) does not compile; add explicit
 * reserved fields to T. The fallback that reads the header words of a cell left in the middle of
 * a write assumes a little-endian core (static_assert).
 *
 * Cost per call: the cell is `8 + sizeof(T)` bytes; 8 bytes of state in each endpoint; Submit()
 * is one SnapshotCell::Publish(); Take() is one cell read (a handful of word loads, no lock, no
 * loop of its own); Poll() is O(1) and reads no cell.
 *
 * @code
 * kb::runtime::CommandCell<Setpoint> cell;                  // zeroed, never constructed
 * kb::runtime::CommandSender<Setpoint> out{cell};           // the commanding context
 * kb::runtime::CommandReceiver<Setpoint> in{cell};          // the owner context
 * out.Attach(boot_unique_word, observed.ack);               // survives the sender's cold boot
 * in.Attach();
 * const kb::Outcome o = out.Submit(Setpoint{1.5F});         // Pending{ticket}
 * Setpoint v{};
 * kb::runtime::CommandAck ack{};
 * if (in.Take(v, ack)) {
 *   apply(v);
 *   ack.Complete(kb::Status::Ok);                           // only now it reads Done
 *   obs.ack = ack;
 *   obs_cell.Publish(obs);
 * }
 * const kb::Completion c = out.Poll(o.Ticket(), observed.ack);
 * @endcode
 *
 * Experimental, like kb::runtime (components/lib/runtime/README.md, docs/versioning.md).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
// clang-format on
#ifndef KB_RUNTIME_COMMAND_CELL_HPP
#define KB_RUNTIME_COMMAND_CELL_HPP

#include <array>
#include <bit>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/outcome.hpp"
#include "kb/utils/status.hpp"

namespace kb::runtime {

/** @brief A command as the cell carries it. */
template <typename T>
struct Command {
  uint32_t seq;   ///< 1 and up, skipping 0 on wrap; 0 means "no command".
  uint32_t epoch; ///< The sender's incarnation (CommandSender::Attach()).
  T payload;      ///< The command's value.
};

/**
 * @brief True when T can be a command payload: a CellValue that keeps Command<T> a CellValue (no
 * padding after the header words). The size test states the no-padding rule outright, so it holds
 * for a checker whose constant evaluation does not see padding bytes (the CodeQL extractor).
 */
template <typename T>
concept CommandValue =
    CellValue<T> && (sizeof(Command<T>) == (sizeof(T) + (2U * sizeof(uint32_t)))) &&
    CellValue<Command<T>>;

/** @brief The cell a sender writes and a receiver reads. Zeroed, never constructed. */
template <CommandValue T>
using CommandCell = SnapshotCell<Command<T>>;

/**
 * @brief What a receiver says about the commands it took: a field of its observation cell. The
 * zero value means "nothing applied yet". Take() fills the sequence and epoch and leaves `applied`
 * 0, so a receiver that publishes before it has applied the command reads `Pending`; Complete()
 * sets the result and `applied`.
 */
struct CommandAck {
  uint32_t applied_seq{0U};                ///< The last command the receiver took.
  uint32_t epoch{0U};                      ///< The epoch of the sender of that command.
  kb::Status status{kb::Status::NotReady}; ///< The result of that command; valid when `applied`.
  uint8_t applied{0U};                     ///< 1 once the receiver applied it and set `status`.
  std::array<uint8_t, 2U> reserved{};      ///< Explicit padding; keep zero.

  /** @brief Records the command's result: from now on its sender reads `Done(status)`. */
  constexpr void Complete(kb::Status result) noexcept {
    status = result;
    applied = 1U;
  }
};

namespace detail {

/// The sequence and epoch a cell holds.
struct CellHeader {
  uint32_t seq;
  uint32_t epoch;
};

/// The header the cell holds (zeros for a zeroed cell): a clean copy if one is available, else the
/// first two words, which are the sequence and the epoch (little-endian core) and are each one
/// atomic load even while a write is open.
template <typename T>
[[nodiscard]] inline CellHeader CellHeaderOf(const CommandCell<T>& cell) noexcept {
  static_assert(std::endian::native == std::endian::little,
                "the words of a Command are read as its header fields");
  Command<T> value{};
  uint32_t publishes{};
  const bool clean = cell.TryRead(value, publishes);
  CellHeader header{};
  if (clean) {
    header = CellHeader{value.seq, value.epoch};
  } else {
    header = CellHeader{Load(cell.words[0], std::memory_order_relaxed),
                        Load(cell.words[1], std::memory_order_relaxed)};
  }
  return header;
}

} // namespace detail

/**
 * @brief The commanding side: the cell's one writer, in one context. Not copyable.
 */
template <CommandValue T>
class CommandSender {
public:
  /** @brief A sender of `cell`, which must outlive it. Call Attach() before the first Submit(). */
  explicit CommandSender(CommandCell<T>& cell) noexcept : cell_(&cell) {}

  CommandSender(const CommandSender&) = delete;
  CommandSender& operator=(const CommandSender&) = delete;
  ~CommandSender() = default;

  /**
   * @brief Starts this incarnation.
   * @param epoch The caller's incarnation number (see the file comment: it must survive the
   * sender's cold boot or be unique per boot). Any value; a zeroed cell and an empty ack both hold
   * epoch 0, so 0 is moved up on a first start.
   * @param ack The receiver's latest ack, as the sender reads it from the observation.
   * @return The epoch used: `epoch`, moved up by one at a time until it differs from the epoch
   * in the cell and from `ack.epoch`. The first sequence is 1.
   */
  uint32_t Attach(uint32_t epoch, const CommandAck& ack) noexcept {
    next_ = 1U;
    return start(epoch, ack);
  }

  /**
   * @brief Attach() with the first sequence positioned (a test of the sequence wrap).
   * @param first_seq The first sequence; 0 reads as 1, because 0 is never sent.
   */
  uint32_t Attach(uint32_t epoch, const CommandAck& ack, uint32_t first_seq) noexcept {
    next_ = (first_seq == 0U) ? 1U : first_seq;
    return start(epoch, ack);
  }

  /**
   * @brief Publishes `value` as the latest command. A command still waiting is replaced (latest
   * wins).
   * @return `Pending` with the command's sequence as the ticket; `Refused(NotReady)` before
   * Attach().
   */
  [[nodiscard]] kb::Outcome Submit(const T& value) noexcept {
    kb::Outcome result = kb::Outcome::Refused(kb::Status::NotReady);
    if (next_ != 0U) { // 0 is the unattached state: Attach() always sets a sequence above 0
      const uint32_t seq = next_;
      cell_->Publish(Command<T>{seq, epoch_, value});
      next_ = nextAfter(seq);
      result = kb::Outcome::Pending(seq);
    }
    return result;
  }

  /**
   * @brief Where the command `ticket` is, against the receiver's latest `ack` (the table in the
   * file comment). Reads no cell.
   */
  [[nodiscard]] kb::Completion Poll(uint32_t ticket, const CommandAck& ack) const noexcept {
    kb::Completion c{};
    if (ack.epoch != epoch_) {
      // Pending (the default): the ack is of another sender incarnation.
    } else if ((ack.applied_seq == ticket) && (ack.applied != 0U)) {
      c.state = kb::CompletionState::Done;
      c.status = ack.status;
    } else if ((ack.applied_seq != 0U) && (WrapDiff(ack.applied_seq, ticket) > 0)) {
      c.state = kb::CompletionState::Lost;
      c.status = kb::Status::Busy;
    } else {
      // Pending (the default): taken but not completed, not reached yet, or nothing applied yet.
    }
    return c;
  }

private:
  /// Picks the epoch (see Attach()); the caller has set next_.
  uint32_t start(uint32_t epoch, const CommandAck& ack) noexcept {
    const detail::CellHeader header = detail::CellHeaderOf<T>(*cell_);
    uint32_t used = epoch;
    while ((used == header.epoch) || (used == ack.epoch)) {
      ++used; // at most two steps: only two values are excluded
    }
    epoch_ = used;
    return epoch_;
  }

  /// The sequence after `seq`, never 0.
  [[nodiscard]] static constexpr uint32_t nextAfter(uint32_t seq) noexcept {
    const uint32_t next = seq + 1U;
    return (next == 0U) ? 1U : next;
  }

  CommandCell<T>* cell_;
  uint32_t epoch_{0U};
  uint32_t next_{0U}; ///< The next sequence; 0 until Attach().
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

  /** @brief Skips the command the cell holds now: only a command sent after this is taken. */
  void Attach() noexcept {
    const detail::CellHeader header = detail::CellHeaderOf<T>(*cell_);
    last_ = header;
  }

  /**
   * @brief Takes the latest command if it is new and the copy is clean.
   * @param out The payload (written only when true is returned).
   * @param ack Its `applied_seq` and `epoch`, for the receiver's observation (written only when
   * true is returned; `applied` is 0 until the receiver calls ack.Complete(status)).
   * @return True for a command whose sequence or epoch differs from the last one taken. A torn
   * read, an empty cell or the command already taken return false and keep the last one.
   */
  [[nodiscard]] bool Take(T& out, CommandAck& ack) noexcept {
    Command<T> value{};
    uint32_t publishes{};
    const bool clean = cell_->TryRead(value, publishes);
    const bool fresh =
        clean && (value.seq != 0U) && ((value.seq != last_.seq) || (value.epoch != last_.epoch));
    if (fresh) {
      out = value.payload;
      ack = CommandAck{};
      ack.applied_seq = value.seq;
      ack.epoch = value.epoch;
      last_ = detail::CellHeader{value.seq, value.epoch};
    }
    return fresh;
  }

private:
  const CommandCell<T>* cell_;
  detail::CellHeader last_{}; ///< The sequence and epoch last taken; zeros before the first.
};

} // namespace kb::runtime

#endif // KB_RUNTIME_COMMAND_CELL_HPP
