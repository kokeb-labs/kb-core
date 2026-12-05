/**
 * @file snapshot_cell.hpp
 * @brief kb::runtime::SnapshotCell<T> and SnapshotReader<T>: the latest value of T from one
 * writer, readable by any context in the same image or in another one, aged by the reader on its
 * own clock (ADR-0037 point 5).
 *
 * Why plain words (review finding M9): a C++ object with `std::atomic` members is not guaranteed
 * to be laid out the same way, or to have begun its lifetime, in two separately linked images. A
 * cell is a plain struct of 32-bit words (standard layout, trivially default constructible, no
 * pointer), placed as a static object in one image or in the shared region between two, zeroed by
 * the region owner and never constructed. Each word is read and written only through
 * `std::atomic_ref<uint32_t>`. The word is `mutable` because C++20 has no
 * `std::atomic_ref<const T>`: a reader holds the cell `const` and still makes the reference.
 *
 * The algorithm is kb::handlers::Seqlock's: a sequence word that is odd while a write is in
 * progress, then the value's words. A torn copy is detected, never used. A 64-bit field is two
 * words under the one sequence, so no 64-bit atomic is needed on a 32-bit core.
 *
 * Rules (review findings M7, M8): one writer per cell; readers hold it `const` and never write it;
 * nobody invents a sequence. A SnapshotReader keeps its own last good copy and ages it from when
 * it took that copy, on the reader's clock, so a silent writer (or one stopped in the middle of a
 * write) reads Stale, then Failed, never fresh. Publish when there is something new (a
 * new sample, a failed one, a changed state); a status cell published every step is a heartbeat by
 * design.
 *
 * Cost per call, all inline, no lock: Publish() packs the value into W words (kb::utils::ToWords,
 * shifts, no memcpy), W + 2 word stores and one release fence; a clean read is W + 2 word loads,
 * one acquire fence and one unpack, retried at most kb::handlers::kReadAttempts times while a write
 * overlaps. A SnapshotReader adds one copy of the value when it takes a new publish.
 *
 * @code
 * kb::runtime::SnapshotCell<Observation> obs_cell;          // zeroed, never constructed
 * obs_cell.Publish(observation);                            // the owner context only
 * kb::runtime::SnapshotReader<Observation> in{obs_cell};    // one per reader
 * const kb::Reading<Observation>& r = in.Read(now, kPolicy);
 * if (r.IsOk()) { use(r.value); }
 * @endcode
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_SNAPSHOT_CELL_HPP
#define KB_RUNTIME_SNAPSHOT_CELL_HPP

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "kb/handlers/common/seqlock.hpp"
#include "kb/utils/reading.hpp"
#include "kb/utils/result.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"
#include "kb/utils/words.hpp"

namespace kb::runtime {

// A channel word is one load or one store of an aligned 32-bit word on every target: no hidden lock
// across cores. The atomics gate (ADR-0039 point 4) proves it on each cross-built core;
// is_always_lock_free cannot (false on Armv6-M).

/** @brief One 32-bit channel word with one writer. Zero when its cell is zeroed. */
struct alignas(std::atomic_ref<uint32_t>::required_alignment) SharedWord {
  mutable uint32_t raw; ///< Never accessed directly: use Load() and Store().
};

static_assert(std::is_standard_layout_v<SharedWord> &&
                  std::is_trivially_default_constructible_v<SharedWord> &&
                  std::is_trivially_copyable_v<SharedWord> && (sizeof(SharedWord) == 4U),
              "a SharedWord is a plain, implicit-lifetime 32-bit word");

/** @brief Reads `w` with memory order `order` (any context). */
[[nodiscard]] inline uint32_t Load(const SharedWord& w, std::memory_order order) noexcept {
  return std::atomic_ref<uint32_t>(w.raw).load(order);
}

/** @brief Writes `value` into `w` with memory order `order` (the word's one writer only). */
inline void Store(SharedWord& w, uint32_t value, std::memory_order order) noexcept {
  std::atomic_ref<uint32_t>(w.raw).store(value, order);
}

/** @brief `a - b` as a signed distance on a wrapping counter: > 0 when `a` is after `b`. */
[[nodiscard]] constexpr int32_t WrapDiff(uint32_t a, uint32_t b) noexcept {
  return std::bit_cast<int32_t>(a - b);
}

/**
 * @brief The largest value a cell carries. Every read and write copies the whole value, so a cell
 * carries what a consumer needs per step (block sums, applied state, presence rows), never a
 * buffer; large data stays with its owner.
 */
inline constexpr std::size_t kMaxCellBytes = 1024U;

/**
 * @brief True when T may sit in a cell: a kb::handlers::SnapshotValue (trivially copyable, default
 * constructible) of at most kMaxCellBytes that is not a pointer (a pointer is valid in one image
 * only, M9) and is kb::utils::PaddingFree: every byte holds a value, so the word copy is defined
 * and the layout two images share is explicit. A padded type does not compile; it adds explicit
 * reserved fields where the padding was. PaddingFree comes last: it is evaluated only for a type
 * that passed the cheaper checks.
 */
template <typename T>
concept CellValue =
    kb::handlers::SnapshotValue<T> && (sizeof(T) <= kMaxCellBytes) && (!std::is_pointer_v<T>) &&
    (!std::is_member_pointer_v<T>) && kb::utils::PaddingFree<T>;

/** @brief The number of 32-bit words a T occupies in a cell. */
template <typename T>
inline constexpr std::size_t kWordsOf = kb::utils::kWordsOf<T>;

/** @brief The words of a T, as a cell carries them (kb::utils::ToWords order). */
template <typename T>
using Words = kb::utils::Words<T>;

using kb::utils::FromWords;
using kb::utils::ToWords;

/** @brief Stores `words` into `cell_words` (the cell's writer only). */
template <std::size_t N>
inline void StoreWords(std::array<SharedWord, N>& cell_words, const std::array<uint32_t, N>& words,
                       std::memory_order order) noexcept {
  for (std::size_t i = 0U; i < N; ++i) {
    Store(cell_words[i], words[i], order);
  }
}

/** @brief Loads every word of `cell_words`. */
template <std::size_t N>
[[nodiscard]] inline std::array<uint32_t, N> LoadWords(const std::array<SharedWord, N>& cell_words,
                                                       std::memory_order order) noexcept {
  std::array<uint32_t, N> out{};
  for (std::size_t i = 0U; i < N; ++i) {
    out[i] = Load(cell_words[i], order);
  }
  return out;
}

/**
 * @brief The latest T from one writer: a sequence word and the value's words. Plain data: zero
 * it, never construct it.
 */
template <CellValue T>
struct SnapshotCell {
  SharedWord seq; ///< Odd while a write is in progress; publishes = seq / 2.
  std::array<SharedWord, kWordsOf<T>> words; ///< The value, ToWords() order.

  /**
   * @brief Publishes `value` (the cell's one writer). The sequence goes odd, the words are
   * written, the sequence goes even. A writer that restarts after it stopped in the middle of a
   * write (odd sequence) continues with the next odd value, so a reader never takes the
   * half-written value for a finished one. The publish count skips 0 when it wraps.
   */
  void Publish(const T& value) noexcept {
    const Words<T> packed = ToWords(value);
    uint32_t begin = (Load(seq, std::memory_order_relaxed) + 1U) | 1U; // its own word
    if (begin == std::numeric_limits<uint32_t>::max()) {
      begin = 1U; // the end would be 0, which means only "never published" (2^31 publishes)
    }
    Store(seq, begin, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    StoreWords(words, packed, std::memory_order_relaxed);
    Store(seq, begin + 1U, std::memory_order_release);
  }

  /**
   * @brief At most kb::handlers::kReadAttempts read attempts: copies the value and its publish
   * count from the first one no write overlapped.
   * @return False when every attempt met a write in progress (the writer is busy).
   */
  [[nodiscard]] bool TryRead(T& out, uint32_t& publishes) const noexcept {
    bool clean = false;
    for (uint32_t attempt = 0U; attempt < kb::handlers::kReadAttempts; ++attempt) {
      if (!clean) {
        clean = readOnce(out, publishes);
      }
    }
    return clean;
  }

  /**
   * @brief The value after at most kb::handlers::kReadAttempts attempts: `Busy` when every copy
   * was torn, `NotReady` before the first publish.
   */
  [[nodiscard]] kb::Result<T> Read() const noexcept {
    T value{};
    uint32_t publishes = 0U;
    const bool clean = TryRead(value, publishes);
    kb::Result<T> result = kb::Result<T>::Failure(kb::Status::Busy);
    if (!clean) {
      // Every copy was torn: the writer is busy.
    } else if (publishes == 0U) {
      result = kb::Result<T>::Failure(kb::Status::NotReady);
    } else {
      result = kb::Result<T>::Success(value);
    }
    return result;
  }

  /** @brief How many times the cell was published (wraps after 2^31, skipping 0). */
  [[nodiscard]] uint32_t Publishes() const noexcept {
    return Load(seq, std::memory_order_acquire) / 2U;
  }

private:
  /// One attempt: false when a write was in progress or overlapped it.
  [[nodiscard]] bool readOnce(T& out, uint32_t& publishes) const noexcept {
    const uint32_t before = Load(seq, std::memory_order_acquire);
    const Words<T> copy = LoadWords(words, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint32_t after = Load(seq, std::memory_order_relaxed);
    const bool clean = ((before & 1U) == 0U) && (before == after);
    if (clean) {
      out = FromWords<T>(copy);
      publishes = before / 2U;
    }
    return clean;
  }
};

/** @brief How a reader ages what it reads, from when it took the copy it returns. */
struct FreshnessPolicy {
  uint64_t stale_after_us{0U}; ///< Older than this: an `Ok` value reads `Stale`.
  uint64_t fail_after_us{0U};  ///< Older than this: the value reads `Failed`.
};

/**
 * @brief A reader's view of a SnapshotCell: its own last good copy, aged on its own clock. One per
 * reader; it holds the cell `const`.
 */
template <CellValue T>
class SnapshotReader {
public:
  /** @brief A reader of `cell`, which must outlive it. */
  explicit SnapshotReader(const SnapshotCell<T>& cell) noexcept : cell_(&cell) {}

  /** @brief A reader of `*cell`; a null cell (not reachable from this image) always reads NotYet.
   */
  explicit SnapshotReader(const SnapshotCell<T>* cell) noexcept : cell_(cell) {}

  /**
   * @brief The latest value as a kb::Reading, kept in the reader (valid until the next Read()).
   * A clean copy of a new publish replaces the reader's copy; a torn or unchanged cell keeps it.
   * The copy is aged from the moment the reader took it, on the reader's clock, so a writer that
   * stopped (even in the middle of a write) or a cell that only ever reads torn ages to `Stale`,
   * then `Failed` (review finding M1). The quality is `NotYet` before the first copy; the first
   * copy reads `Stale` until a second publish shows the writer alive (a reader that starts after
   * its writer died never reads `Ok`); then `Ok`, `Stale` and `Failed` by age. `sample_seq` is the
   * copy's publish count; `sampled_at_us` is the reader's clock when it took the copy.
   */
  [[nodiscard]] const kb::Reading<T>& Read(kb::Instant now,
                                           const FreshnessPolicy& policy) noexcept {
    if (cell_ != nullptr) {
      take(now);
      grade(now, policy);
    }
    return last_;
  }

  /** @brief What the last Read() returned. */
  [[nodiscard]] const kb::Reading<T>& Last() const noexcept {
    return last_;
  }

private:
  void take(kb::Instant now) noexcept {
    T value{};
    uint32_t publishes = 0U;
    const bool clean = cell_->TryRead(value, publishes);
    if (clean && (publishes != 0U) && (publishes != last_.sample_seq)) {
      alive_ = alive_ || (last_.sample_seq != 0U);
      last_.value = value;
      last_.sample_seq = publishes;
      last_.sampled_at_us = now.Us();
    }
  }

  void grade(kb::Instant now, const FreshnessPolicy& policy) noexcept {
    const uint64_t age_us = kb::utils::ElapsedUs(now, kb::Instant{last_.sampled_at_us});
    if (last_.sample_seq == 0U) {
      last_.quality = kb::Quality::NotYet;
    } else if (age_us >= policy.fail_after_us) {
      last_.quality = kb::Quality::Failed;
    } else if ((age_us >= policy.stale_after_us) || (!alive_)) {
      last_.quality = kb::Quality::Stale;
    } else {
      last_.quality = kb::Quality::Ok;
    }
  }

  const SnapshotCell<T>* cell_;
  kb::Reading<T> last_{};
  bool alive_{false}; ///< Two different publishes seen: the writer was alive while this reader ran.
};

} // namespace kb::runtime

#endif // KB_RUNTIME_SNAPSHOT_CELL_HPP
