/**
 * @file read_back.hpp
 * @brief Proof-of-life read-backs: a value a binding read from a chip together with the proof, from
 * the same transaction, that the chip itself answered (ADR-0037 section 6, proof of life).
 *
 * A read-back that returns 0 proves nothing on its own: a dead chip, a missing supply or a MISO
 * line stuck low reads "every output off" too. A binding therefore returns a read-back only with
 * what in the same bus transaction shows the chip answered: an identity or status register with its
 * expected non-zero pattern (`StatusBits`, `Identity`), an enable bit read back set as written
 * (`EnableBit`), or a fresh measurement (`Measurement`). Without one the reading is `Unconfirmed`,
 * never "off": a stop line or a safe worker may not count it as safe. Each binding states which
 * proof its chip offers (docs/handlers/<chip>.md, "Safe stop").
 *
 * `kb::runtime` (above handlers, ADR-0037) uses these types for its stage-2 targets; nothing here
 * depends on it.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_HANDLERS_COMMON_READ_BACK_HPP
#define KB_HANDLERS_COMMON_READ_BACK_HPP

#include <cstdint>

#include "kb/utils/result.hpp"
#include "kb/utils/status.hpp"

namespace kb::handlers {

/** @brief Why a read-back may be believed (ADR-0037 `ReadBackProof`, same enumerators). */
enum class ReadBackProof : uint8_t {
  None = 0,       ///< No proof: the value may be what a dead line reads.
  Identity = 1,   ///< An identity register read its expected value in the same transaction.
  StatusBits = 2, ///< A status register read its expected non-zero pattern in the same transaction.
  EnableBit = 3,  ///< An enable or configuration bit read back as it was written.
  Measurement = 4, ///< A fresh, plausible measurement (the chip produced it in this period).
};

/** @brief Whether a read-back may be used. */
enum class ReadBackState : uint8_t {
  Unconfirmed = 0, ///< Failed, or read without proof: never "off", never "safe".
  Confirmed = 1,   ///< Read without error and with a proof.
};

/**
 * @brief A value read back with its proof.
 * @tparam T The value (default-constructible, trivially copyable).
 */
template <typename T>
struct ProvedRead {
  T value{};                                ///< What was read; meaningless while Unconfirmed.
  ReadBackProof proof{ReadBackProof::None}; ///< Why it may be believed.
  kb::Status status{kb::Status::NotReady};  ///< The read's result (`Ok` when the bus worked).
  uint32_t detail{0U};                      ///< The driver's error code when `status` is not Ok.

  /** @return Confirmed only when the read worked and carried a proof. */
  [[nodiscard]] constexpr ReadBackState State() const noexcept {
    return ((status == kb::Status::Ok) && (proof != ReadBackProof::None))
               ? ReadBackState::Confirmed
               : ReadBackState::Unconfirmed;
  }
  /** @return `State() == Confirmed`. */
  [[nodiscard]] constexpr bool IsConfirmed() const noexcept {
    return State() == ReadBackState::Confirmed;
  }
};

/**
 * @brief What a stop primitive found when it read its target back: `safe` with a proof is the only
 * outcome that confirms the stop.
 */
struct StopReadBack {
  bool safe{false};                         ///< The read-back shows the stop state.
  ReadBackProof proof{ReadBackProof::None}; ///< Why the read-back may be believed.
  kb::Status status{kb::Status::NotReady};  ///< The first failure of the call, `Ok` otherwise.
  uint32_t detail{0U};                      ///< The driver's error code when `status` is not Ok.

  /** @return Confirmed (safe, read without error, with a proof) or Unconfirmed. */
  [[nodiscard]] constexpr ReadBackState State() const noexcept {
    return (safe && (status == kb::Status::Ok) && (proof != ReadBackProof::None))
               ? ReadBackState::Confirmed
               : ReadBackState::Unconfirmed;
  }
  /** @return `State() == Confirmed`. */
  [[nodiscard]] constexpr bool IsConfirmed() const noexcept {
    return State() == ReadBackState::Confirmed;
  }
};

/** @brief A read that failed: `Unconfirmed`, with the failure's status and detail. */
template <typename T, typename From>
[[nodiscard]] constexpr ProvedRead<T> Unproved(const kb::Result<From>& failed) noexcept {
  ProvedRead<T> p{};
  p.status = failed.Error();
  p.detail = failed.Detail();
  return p;
}

/** @brief A stop whose call failed: `Unconfirmed`, with the failure's status and detail. */
template <typename From>
[[nodiscard]] constexpr StopReadBack UnprovedStop(const kb::Result<From>& failed) noexcept {
  StopReadBack s{};
  s.status = failed.Error();
  s.detail = failed.Detail();
  return s;
}

/**
 * @name Carrying a read-back through a handler command
 * A binding's `Reply` that carries read-backs has the fields `proof` (`ReadBackProof`),
 * `read_status` (`kb::Status`) and `read_detail` (`uint32_t`), and `safe` (`bool`) for stops.
 * `Run()` turns a read-back into a reply with `ProvedReply()`: a failed call is a failure (it
 * counts in the health record), a call that worked is a reply even without a proof. The app calls
 * turn the facade's result back with `ToProvedRead()` and `ToStopReadBack()`: a refused or failed
 * request (handler not running, bus timeout, lock timeout) is Unconfirmed with its status.
 * @{
 */

/**
 * @brief The command result of a read-back: `reply` with the proof when `status` is Ok, or when
 * `as_reply` says this failure is no fault of the chip or the bus (a "no new values"); a failure
 * with `status` and `detail` otherwise.
 */
template <typename Reply>
[[nodiscard]] constexpr kb::Result<Reply> ProvedReply(Reply reply, ReadBackProof proof,
                                                      kb::Status status, uint32_t detail,
                                                      bool as_reply) noexcept {
  const bool ok = status == kb::Status::Ok;
  reply.proof = ok ? proof : ReadBackProof::None;
  reply.read_status = status;
  reply.read_detail = detail;
  return (ok || as_reply) ? kb::Result<Reply>::Success(reply)
                          : kb::Result<Reply>::Failure(status, detail);
}

/** @brief The read-back a command returned; `value_of(reply)` extracts the value. */
template <typename T, typename Reply, typename ValueOf>
[[nodiscard]] constexpr ProvedRead<T> ToProvedRead(const kb::Result<Reply>& r,
                                                   ValueOf value_of) noexcept {
  ProvedRead<T> p = Unproved<T>(r);
  if (r.IsOk()) {
    p.value = value_of(r.Value());
    p.proof = r.Value().proof;
    p.status = r.Value().read_status;
    p.detail = r.Value().read_detail;
  }
  return p;
}

/** @brief The stop read-back a command returned. */
template <typename Reply>
[[nodiscard]] constexpr StopReadBack ToStopReadBack(const kb::Result<Reply>& r) noexcept {
  StopReadBack s = UnprovedStop(r);
  if (r.IsOk()) {
    s.safe = r.Value().safe;
    s.proof = r.Value().proof;
    s.status = r.Value().read_status;
    s.detail = r.Value().read_detail;
  }
  return s;
}

/** @} */

} // namespace kb::handlers

#endif // KB_HANDLERS_COMMON_READ_BACK_HPP
