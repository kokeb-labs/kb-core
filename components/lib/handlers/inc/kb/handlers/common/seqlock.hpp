/**
 * @file seqlock.hpp
 * @brief kb::handlers::Seqlock<T>: one writer publishes a value, any number of readers on other
 * tasks copy it without a lock (ADR-0009: `Latest()` and `Health()`).
 *
 * A kb::utils::PaddingFree value is kept as `std::atomic<uint32_t>` words (kb::utils::ToWords:
 * bit_cast and shifts, no memcpy). A value with padding (many driver types have some) is kept as
 * `std::atomic<std::byte>` bytes instead: a padding byte holds an indeterminate value, which C++20
 * lets a program copy as a std::byte but not turn into a number, so the byte path never does. Both
 * paths use plain loads and stores only, lock-free on every supported core (Cortex-M0 included).
 * A reader that races the writer reads torn words or bytes, never undefined data, and the even/odd
 * sequence tells it to try again. A read is bounded: after `kReadAttempts` torn copies it gives
 * `Busy` instead of spinning (a reader of higher priority than a preempted writer would otherwise
 * spin for ever).
 *
 * Exactly one context writes at a time: the owner task (model O) or the holder of the handler
 * mutex (model G), which also gives the happens-before between successive writers.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_HANDLERS_COMMON_SEQLOCK_HPP
#define KB_HANDLERS_COMMON_SEQLOCK_HPP

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "kb/utils/result.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/words.hpp"

namespace kb::handlers {

/** @brief What a Seqlock may carry: a trivially copyable value with a default. */
template <typename T>
concept SnapshotValue = std::is_trivially_copyable_v<T> && std::is_default_constructible_v<T> &&
                        std::is_nothrow_copy_constructible_v<T>;

/** @brief The bytes of a T, as a Seqlock packs them into words. */
template <typename T>
using ObjectBytes = std::array<std::byte, sizeof(T)>;

/** @brief Torn copies a reader accepts before it gives up with `Busy`. */
inline constexpr uint32_t kReadAttempts = 4U;

/**
 * @brief A single-writer, multi-reader lock-free cell of T.
 * @tparam T The value (SnapshotValue).
 */
template <SnapshotValue T>
class Seqlock {
public:
  constexpr Seqlock() noexcept = default;
  Seqlock(const Seqlock&) = delete;
  Seqlock& operator=(const Seqlock&) = delete;
  Seqlock(Seqlock&&) = delete;
  Seqlock& operator=(Seqlock&&) = delete;
  ~Seqlock() = default;

  /** @brief Publishes `value`. Only the one writing context may call this. */
  void Publish(const T& value) noexcept {
    const uint32_t begin = seq_.load(std::memory_order_relaxed) + 1U;
    seq_.store(begin, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    store(value);
    seq_.store(begin + 1U, std::memory_order_release);
  }

  /**
   * @brief One read attempt: copies the value and its publish count when no write overlapped it.
   * @return False when a write was in progress or overlapped (try again).
   */
  [[nodiscard]] bool TryRead(T& out, uint32_t& publishes) const noexcept {
    const uint32_t before = seq_.load(std::memory_order_acquire);
    const T copy = load();
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint32_t after = seq_.load(std::memory_order_relaxed);
    const bool clean = Clean(before, after);
    if (clean) {
      out = copy;
      publishes = before / 2U;
    }
    return clean;
  }

  /**
   * @brief True when a copy taken between the counts `before` and `after` is whole: no write was in
   *        progress when it started (even count) and none started or finished during it (same count).
   */
  [[nodiscard]] static constexpr bool Clean(uint32_t before, uint32_t after) noexcept {
    return ((before & 1U) == 0U) && (before == after);
  }

  /** @brief The value, after at most kReadAttempts attempts; `Busy` when every copy was torn. */
  [[nodiscard]] kb::Result<T> Read() const noexcept {
    T value{};
    uint32_t publishes = 0U;
    bool clean = false;
    for (uint32_t attempt = 0U; attempt < kReadAttempts; ++attempt) {
      if (!clean) {
        clean = TryRead(value, publishes);
      }
    }
    return clean ? kb::Result<T>::Success(value) : kb::Result<T>::Failure(kb::Status::Busy);
  }

  /** @brief How many times the value was published (wraps after 2^31). */
  [[nodiscard]] uint32_t Publishes() const noexcept {
    return seq_.load(std::memory_order_acquire) / 2U;
  }

  /** @brief True when the value travels as words (padding-free), false when as bytes. */
  static constexpr bool kPacked = kb::utils::PaddingFree<T>;

private:
  using Cell = std::conditional_t<kPacked, uint32_t, std::byte>;
  static constexpr std::size_t kCells = kPacked ? kb::utils::kWordsOf<T> : sizeof(T);

  void store(const T& value) noexcept {
    if constexpr (kPacked) {
      const kb::utils::Words<T> words = kb::utils::ToWords(value);
      for (std::size_t i = 0U; i < kCells; ++i) {
        cells_[i].store(words[i], std::memory_order_relaxed);
      }
    } else {
      const auto bytes = std::bit_cast<ObjectBytes<T>>(value);
      for (std::size_t i = 0U; i < kCells; ++i) {
        cells_[i].store(bytes[i], std::memory_order_relaxed);
      }
    }
  }

  [[nodiscard]] T load() const noexcept {
    std::array<Cell, kCells> copy{};
    for (std::size_t i = 0U; i < kCells; ++i) {
      copy[i] = cells_[i].load(std::memory_order_relaxed);
    }
    T value{};
    if constexpr (kPacked) {
      value = kb::utils::FromWords<T>(copy);
    } else {
      value = std::bit_cast<T>(copy);
    }
    return value;
  }

  std::array<std::atomic<Cell>, kCells> cells_{};
  std::atomic<uint32_t> seq_{0U};
};

/**
 * @brief A copy of a published value with its publish count and age, as `Latest()` returns it.
 * @tparam T The value.
 */
template <typename T>
struct Snapshot {
  T value{};             ///< The value as published.
  uint32_t sequence{0U}; ///< Publishes so far, this one included: grows by one per publish.
  uint64_t age_us{0U};   ///< Microseconds between the publish and the read.
};

/**
 * @brief A value with the instant it was published, the payload a snapshot Seqlock carries. The
 * instant comes first, as two 32-bit words, so Stamped<T> has no padding whenever T has none and
 * its size is a multiple of four bytes; the Seqlock then moves it as words, otherwise as bytes.
 * Whether a value was ever published is the Seqlock's publish count, not a field.
 */
template <typename T>
struct Stamped {
  uint32_t at_lo{0U}; ///< kb::rtos::Now() at the publish, low 32 bits.
  uint32_t at_hi{0U}; ///< kb::rtos::Now() at the publish, high 32 bits.
  T value{};          ///< The value.

  /** @brief `value` stamped with `at_us`. */
  [[nodiscard]] static constexpr Stamped Make(const T& value, uint64_t at_us) noexcept {
    Stamped s{};
    s.at_lo = static_cast<uint32_t>(at_us & 0xFFFFFFFFU);
    s.at_hi = static_cast<uint32_t>(at_us >> 32U);
    s.value = value;
    return s;
  }

  /** @brief The publish instant in microseconds. */
  [[nodiscard]] constexpr uint64_t AtUs() const noexcept {
    return (static_cast<uint64_t>(at_hi) << 32U) | static_cast<uint64_t>(at_lo);
  }
};

} // namespace kb::handlers

#endif // KB_HANDLERS_COMMON_SEQLOCK_HPP
