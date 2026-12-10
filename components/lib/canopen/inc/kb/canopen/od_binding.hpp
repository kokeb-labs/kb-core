/**
 * @file od_binding.hpp
 * @brief The constant binding of a product to the device node's object dictionary (ADR-0038 point 5): the identity
 * values, the producer heartbeat default and the one object the node proves the binding with, a 32-bit
 * manufacturer object at index 0x2000.
 *
 * The binding is data and one function table; it holds no stack type. The object dictionary itself is generated
 * constant storage (the generator is a later work package); the node copies these values into it at start and
 * routes SDO access to 0x2000 to the object behind `manufacturer`.
 *
 * | Result | Read | Write | SDO abort |
 * | --- | --- | --- | --- |
 * | `Ok` | value given | value taken | none |
 * | `NoData` | no value to give (a failed or missing reading) | no | 0x08000024 no data available |
 * | `Refused` | no | the object does not take it now | 0x08000022 not in the present device state |
 * | `InvalidValue` | no | the value is not allowed | 0x06090030 invalid value for parameter |
 *
 * `Read` and `Write` run in the node's owner context, inside `DeviceNode::Step()`; they never block and never call a
 * manager (the HAL's object keeps a snapshot or posts a request, ADR-0038 point 5).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_CANOPEN_OD_BINDING_HPP
#define KB_CANOPEN_OD_BINDING_HPP

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "kb/utils/type_erasure.hpp"

namespace kb::canopen {

/** @brief What an object behind the binding answers an SDO access (see the file note). */
enum class OdAccess : uint8_t {
  Ok = 0,           ///< Done.
  NoData = 1,       ///< No value available (reads).
  Refused = 2,      ///< Not allowed in the present device state (writes).
  InvalidValue = 3, ///< The value is not allowed (writes).
};

/** @brief A 32-bit object the product owns: read gives its value, write takes one. */
template <typename T>
concept OdU32Object = requires(T& object, uint32_t& value, uint32_t input) {
  { object.Read(value) } noexcept -> std::same_as<OdAccess>;
  { object.Write(input) } noexcept -> std::same_as<OdAccess>;
};

/** @brief The function table behind an OdU32Ref. */
struct OdU32Ops {
  OdAccess (*read)(void* self, uint32_t& value) noexcept; ///< Read.
  OdAccess (*write)(void* self, uint32_t value) noexcept; ///< Write.
};

namespace detail {
/// The OdU32Ops of an implementation type T.
template <OdU32Object T>
inline constexpr OdU32Ops kOdU32Ops{
    .read = [](void* self,
               uint32_t& value) noexcept { return kb::detail::ContextAs<T>(self).Read(value); },
    .write = [](void* self,
                uint32_t value) noexcept { return kb::detail::ContextAs<T>(self).Write(value); },
};
} // namespace detail

/** @brief A non-owning reference to any OdU32Object (the object must outlive the node it is bound to). */
class OdU32Ref {
public:
  /** @brief Refers to `object`. */
  template <OdU32Object T>
    requires(!std::same_as<std::remove_cvref_t<T>, OdU32Ref>)
  constexpr explicit OdU32Ref(T& object) noexcept
      : self_(&object), ops_(&detail::kOdU32Ops<T>) {
    static_assert(OdU32Object<T>, "the table and the context are made for the same type");
  }
  /** @brief OdU32Object::Read. */
  [[nodiscard]] OdAccess Read(uint32_t& value) const noexcept {
    return ops_->read(self_, value);
  }
  /** @brief OdU32Object::Write. */
  [[nodiscard]] OdAccess Write(uint32_t value) const noexcept {
    return ops_->write(self_, value);
  }

private:
  void* self_;
  const OdU32Ops* ops_;
};

/** @brief The identity objects 0x1000 and 0x1018. */
struct OdIdentity {
  uint32_t device_type{0U};  ///< 0x1000, for example 0x00020192 for a CiA 402 servo drive.
  uint32_t vendor_id{0U};    ///< 0x1018 sub 1.
  uint32_t product_code{0U}; ///< 0x1018 sub 2.
  uint32_t revision{0U};     ///< 0x1018 sub 3.
  uint32_t serial{0U};       ///< 0x1018 sub 4.
};

/** @brief What a product binds to the node's object dictionary (see the file note). */
struct OdBinding {
  OdIdentity identity;            ///< Values of 0x1000 and 0x1018.
  uint16_t heartbeat_ms;          ///< Default of 0x1017 (0: no heartbeat until a master writes it).
  OdU32Ref manufacturer;          ///< The object behind 0x2000, sub-index 0.
};

} // namespace kb::canopen

#endif // KB_CANOPEN_OD_BINDING_HPP
