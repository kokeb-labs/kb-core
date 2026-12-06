/**
 * @file reading_cell.hpp
 * @brief kb::runtime::ReadingCell<T>: a producer's kb::Reading<T> as plain words, so its quality
 * reason and its sample identity cross a SnapshotCell (ADR-0041 point 3, G3).
 *
 * A `kb::Reading<T>` has padding and a one-byte enum, so it is not a CellValue. ToCell() copies
 * the producer's reading into explicit 32-bit words; the reader publishes the cell through a
 * SnapshotCell and reads it with a SnapshotReader, which gives a `kb::Reading<ReadingCell<T>>`
 * whose quality is the reader's own freshness verdict (age on the reader's clock). FromCell()
 * merges the two: the reader's freshness and the producer's reason.
 *
 * | Reader's verdict (seen.quality) | Producer's quality | Result                    |
 * | ------------------------------- | ------------------ | ------------------------- |
 * | any                             | a word outside Quality | Failed (never trusted) |
 * | NotYet or Failed                | any                | the reader's verdict      |
 * | Stale                           | Ok                 | Stale                     |
 * | Stale or Ok                     | not Ok             | the producer's quality    |
 * | Ok                              | Ok                 | Ok                        |
 * | any other (never from a SnapshotReader) | any        | the reader's verdict      |
 *
 * The first row is checked first: a corrupt word is never trusted, whatever the reader saw.
 * `sample_seq` and `sampled_at_us` are the producer's, never re-stamped (M8): a reader's own copy
 * time stays in `seen.sampled_at_us`, which FromCell() does not use.
 *
 * T must be a CellValue whose size is a multiple of four bytes, so the four words after it add no
 * padding and ReadingCell<T> is itself a CellValue; a T of another size adds its own reserved
 * field. A padded T does not compile.
 *
 * Cost per call: 16 bytes per cell over sizeof(T); ToCell() and FromCell() are one copy of T and a
 * few word moves, constexpr, no loop, no lock.
 *
 * @code
 * using Cell = kb::runtime::ReadingCell<Pressure>;
 * kb::runtime::SnapshotCell<Cell> cell;                         // zeroed, never constructed
 * cell.Publish(kb::runtime::ToCell(producer_reading));          // the producer's context
 * kb::runtime::SnapshotReader<Cell> in{cell};                   // one per reader
 * const kb::Reading<Pressure> r = kb::runtime::FromCell(in.Read(now, kPolicy));
 * @endcode
 *
 * Experimental, like kb::runtime (components/lib/runtime/README.md, docs/versioning.md).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_READING_CELL_HPP
#define KB_RUNTIME_READING_CELL_HPP

#include <cstddef>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/reading.hpp"

namespace kb::runtime {

/**
 * @brief True when T can sit in a ReadingCell: a CellValue whose size is a whole number of words,
 * so the words that follow it add no padding.
 */
template <typename T>
concept ReadingCellValue = CellValue<T> && ((sizeof(T) % sizeof(uint32_t)) == 0U);

/** @brief A kb::Reading<T> as plain, padding-free words (ADR-0041 point 3). */
template <ReadingCellValue T>
struct ReadingCell {
  T value;             ///< The producer's value.
  uint32_t quality;    ///< The producer's kb::Quality, as a word.
  uint32_t sample_seq; ///< The producer's sample_seq, unchanged.
  uint32_t at_lo;      ///< The low 32 bits of the producer's sampled_at_us.
  uint32_t at_hi;      ///< The high 32 bits of the producer's sampled_at_us.
};

namespace detail {

/// True when `word` is a kb::Quality value.
[[nodiscard]] constexpr bool IsQualityWord(uint32_t word) noexcept {
  return word < static_cast<uint32_t>(kb::kQualityCount);
}

/// The result quality: the reader's freshness merged with the producer's reason (the table above).
[[nodiscard]] constexpr kb::Quality MergeQuality(kb::Quality reader,
                                                 uint32_t producer_word) noexcept {
  kb::Quality result = reader;
  if (!IsQualityWord(producer_word)) {
    result = kb::Quality::Failed; // a corrupt word is never trusted
  } else if ((reader == kb::Quality::Stale) || (reader == kb::Quality::Ok)) {
    const auto producer = static_cast<kb::Quality>(producer_word);
    if (producer != kb::Quality::Ok) {
      result = producer; // its reason is more specific
    }
    // Ok with Ok stays Ok; Stale with Ok stays Stale: both are `reader`.
  } else {
    // NotYet, Failed (and any other verdict): the reader's own.
  }
  return result;
}

} // namespace detail

/** @brief The cell form of the producer's reading: every field copied, the 64-bit time split. */
template <ReadingCellValue T>
[[nodiscard]] constexpr ReadingCell<T> ToCell(const kb::Reading<T>& r) noexcept {
  ReadingCell<T> cell{};
  cell.value = r.value;
  cell.quality = static_cast<uint32_t>(r.quality);
  cell.sample_seq = r.sample_seq;
  cell.at_lo = static_cast<uint32_t>(r.sampled_at_us & 0xFFFFFFFFU);
  cell.at_hi = static_cast<uint32_t>(r.sampled_at_us >> 32U);
  return cell;
}

/**
 * @brief The reading a reader gives its consumer: the producer's value, `sample_seq` and time, and
 * the quality merged from the reader's freshness verdict (`seen.quality`) and the producer's reason
 * (see the table in the file comment).
 */
template <ReadingCellValue T>
[[nodiscard]] constexpr kb::Reading<T> FromCell(const kb::Reading<ReadingCell<T>>& seen) noexcept {
  kb::Reading<T> out{};
  out.value = seen.value.value;
  out.quality = detail::MergeQuality(seen.quality, seen.value.quality);
  out.sample_seq = seen.value.sample_seq;
  out.sampled_at_us = (static_cast<uint64_t>(seen.value.at_hi) << 32U) | seen.value.at_lo;
  return out;
}

} // namespace kb::runtime

#endif // KB_RUNTIME_READING_CELL_HPP
