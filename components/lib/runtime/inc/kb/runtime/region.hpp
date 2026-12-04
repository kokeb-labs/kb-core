/**
 * @file region.hpp
 * @brief kb::runtime::RegionHeader: the first member of a region two images share, written by the
 * region owner and checked by the other image before it uses any cell (ADR-0037 point 5, M9).
 *
 * Two separately linked images can only share a struct if both lay it out the same way. The start
 * check compares a magic (this HAL's region), a version (its channel protocol) and the size of the
 * region struct as each image was built. A field moved inside the same size is not caught here: a
 * post-build tool that compares the region symbol's layout in both ELF files is a later work
 * package (ADR-0037 point 5), so until it lands a HAL bumps the version on every layout change.
 *
 * The region owner zeroes the region, writes the header with PublishRegionHeader() (the ready word
 * last) and then starts the other image; the other image calls CheckRegionHeader() once at start,
 * as a fatal part of its table.
 *
 * Cost: once at start, four word stores or four word loads.
 *
 * @code
 * struct Region { kb::runtime::RegionHeader header; SnapshotCell<Obs> obs; RingCell<...> ring; };
 * kb::runtime::PublishRegionHeader(region.header, kMagic, kVersion, sizeof(Region));  // owner
 * const kb::Result<void> ok =
 *     kb::runtime::CheckRegionHeader(region.header, kMagic, kVersion, sizeof(Region));  // other
 * @endcode
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_RUNTIME_REGION_HPP
#define KB_RUNTIME_REGION_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/snapshot_cell.hpp"
#include "kb/utils/result.hpp"
#include "kb/utils/status.hpp"

namespace kb::runtime {

/** @brief The value of RegionHeader::ready once the owner has written the header ("REDY"). */
inline constexpr uint32_t kRegionReady = 0x52454459U;

/** @brief The first member of a shared region. */
struct RegionHeader {
  SharedWord magic;      ///< The HAL's region magic.
  SharedWord version;    ///< The HAL's channel protocol version.
  SharedWord size_bytes; ///< sizeof the region struct, as the owner was built.
  SharedWord ready;      ///< kRegionReady once the three above are written; 0 in a zeroed region.
};

/** @brief Writes the header of a zeroed region (the region owner, once, before it starts the other
 * image). */
inline void PublishRegionHeader(RegionHeader& header, uint32_t magic, uint32_t version,
                                std::size_t size_bytes) noexcept {
  Store(header.magic, magic, std::memory_order_relaxed);
  Store(header.version, version, std::memory_order_relaxed);
  Store(header.size_bytes, static_cast<uint32_t>(size_bytes), std::memory_order_relaxed);
  Store(header.ready, kRegionReady, std::memory_order_release);
}

/**
 * @brief Checks the header the region owner wrote against what this image was built with.
 * @return Success; `NotReady` before the owner wrote it; `NoDevice` for a wrong magic (not this
 * HAL's region); `Unsupported` for another protocol version; `CrcMismatch` for another region
 * size (the two images disagree on the layout). The detail of a mismatch is the value found.
 */
[[nodiscard]] inline kb::Result<void> CheckRegionHeader(const RegionHeader& header, uint32_t magic,
                                                        uint32_t version,
                                                        std::size_t size_bytes) noexcept {
  kb::Result<void> result = kb::Result<void>::Success();
  const uint32_t ready = Load(header.ready, std::memory_order_acquire);
  const uint32_t found_magic = Load(header.magic, std::memory_order_relaxed);
  const uint32_t found_version = Load(header.version, std::memory_order_relaxed);
  const uint32_t found_size = Load(header.size_bytes, std::memory_order_relaxed);
  if (ready != kRegionReady) {
    result = kb::Result<void>::Failure(kb::Status::NotReady, ready);
  } else if (found_magic != magic) {
    result = kb::Result<void>::Failure(kb::Status::NoDevice, found_magic);
  } else if (found_version != version) {
    result = kb::Result<void>::Failure(kb::Status::Unsupported, found_version);
  } else if (found_size != static_cast<uint32_t>(size_bytes)) {
    result = kb::Result<void>::Failure(kb::Status::CrcMismatch, found_size);
  } else {
    // This HAL's region, the same protocol, the same size.
  }
  return result;
}

} // namespace kb::runtime

#endif // KB_RUNTIME_REGION_HPP
