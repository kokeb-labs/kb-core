/**
 * @file device_node.hpp
 * @brief `kb::canopen::DeviceNode`: a CANopen device (NMT slave with heartbeat, SDO server, EMCY,
 * SYNC, PDO and a heartbeat consumer for the master) on a `kb::iface::CanController`, run by one
 * owner context (ADR-0038 points 3 and 4). CANopenNode is behind it as SOUP; no stack type is in
 * this header.
 *
 * | Member | Meaning |
 * | --- | --- |
 * | `DeviceNode(config, can, rx_ring, od)` | Refers to the controller, the caller-owned receive
 * ring and the binding; touches nothing | | `Start(now)` | Configures and starts the controller
 * (the ring becomes its receive sink), builds the stack, queues the boot-up message | | `Step(now)`
 * | One owner-context round: sends what waits, takes the frames of the ring, runs the stack's
 * timers, SYNC and PDO | | `Stop()` | Leaves the bus; the node can be started again | |
 * `Snapshot()` | NMT state, error register, bus state, losses and the next time `Step` is due | |
 * `TakeApplicationReset()` | True once after the master asked for "reset node" |
 *
 * | Result | Member | Meaning |
 * | --- | --- | --- |
 * | `Ok` | Start, Step, Stop | done |
 * | `InvalidArgument` | Start | node id outside 1 to 127, or a bit rate or filter the controller
 * refuses | | `AlreadyStarted` | Start | this node is started | | `Busy` | Start, Step | another
 * node of this image holds the stack, or Step ran inside another call (two owner contexts) | |
 * `NotReady` | Step | not started | | any other | Start | the controller's own answer |
 *
 * Rules:
 *
 * - **One node per image.** The stack keeps its objects as global statics (no heap), so one
 * `DeviceNode` can be started at a time; a second `Start` answers `Busy`.
 * - **One owner context calls every member** (the role `Service` or `Realtime` of the HAL's context
 * table). The controller's interrupt only pushes into the ring; the stack never runs there. A debug
 * build counts a stack call made outside `Start` and `Step` in `owner_violations`.
 * - **Nothing blocks or allocates after the constructor.** A send the controller has no slot for
 * stays queued in the stack and goes out in a later `Step`; a full receive ring is counted by the
 * controller in `rx_lost`.
 * - **Time** is the caller's clock: `Step(now)` runs the stack for the microseconds since the last
 * call. The owner sleeps until `Snapshot().next_wake_us` after that call or until the ring's
 * doorbell, whichever is first.
 * - A reset of communication ("reset communication" by the master) is done inside `Step`: the stack
 * is built again and the boot-up message goes out again. A reset of the application is only
 * reported (`TakeApplicationReset`).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_CANOPEN_DEVICE_NODE_HPP
#define KB_CANOPEN_DEVICE_NODE_HPP

#include <concepts>
#include <cstdint>

#include "kb/canopen/od_binding.hpp"
#include "kb/interfaces/can_controller.hpp"
#include "kb/interfaces/refs.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"
#include "kb/utils/type_erasure.hpp"

namespace kb::canopen {

/** @brief The NMT state of the node, with the values of the heartbeat message (CiA 301). */
enum class NmtState : uint8_t {
  Initializing = 0,     ///< Boot-up not yet sent.
  Stopped = 4,          ///< Only NMT and heartbeat.
  Operational = 5,      ///< Everything on.
  PreOperational = 127, ///< SDO on, PDO off.
};

/** @brief What a product decides about the node. */
struct NodeConfig {
  uint8_t node_id{0U};   ///< 1 to 127 (the tree property `kb,canopen-node-id`).
  uint32_t bit_rate{0U}; ///< Bits per second (the tree property `kb,bitrate`).
};

/** @brief What `Snapshot()` reports (the HAL publishes it in a snapshot cell for the other
 * contexts). */
struct NodeStatus {
  NmtState nmt{NmtState::Initializing};                        ///< NMT state.
  uint8_t error_register{0U};                                  ///< Object 0x1001.
  kb::iface::CanBusState bus{kb::iface::CanBusState::Stopped}; ///< Bus state of the controller.
  uint32_t rx_lost{
      0U}; ///< Frames the ring refused or the hardware lost (counted by the controller).
  uint32_t tx_refused{0U}; ///< Sends the controller answered `Full` or an error; each went back to
                           ///< the stack's queue.
  uint32_t tx_waiting{0U}; ///< Frames waiting in the stack for a transmit slot now.
  uint32_t owner_violations{0U}; ///< Stack calls outside Start and Step (debug builds).
  uint32_t next_wake_us{
      0U}; ///< Microseconds after the last `Step` when the next one is due (0xFFFFFFFF: no timer).
};

/** @brief A caller-owned receive ring: the controller pushes (interrupt), the node pops (owner
 * context). */
template <typename R>
concept CanRxRingLike = kb::iface::CanRxSink<R> && requires(R& ring, kb::iface::CanRxFrame& out) {
  { ring.Pop(out) } noexcept -> std::same_as<bool>;
};

/** @brief The CANopen device node (see the file note). Not copyable, not movable. */
class DeviceNode {
public:
  /**
   * @brief Refers to `can`, `rx_ring` and `od`, which must outlive the node; configures nothing.
   * @tparam R `kb::iface::CanRxRing<N>` or any type with `Push` and `Pop`.
   */
  template <CanRxRingLike R>
  DeviceNode(const NodeConfig& config, kb::iface::CanControllerRef can, R& rx_ring,
             const OdBinding& od) noexcept
      : config_(config), can_(can), sink_(rx_ring), rx_self_(&rx_ring),
        rx_pop_([](void* self, kb::iface::CanRxFrame& out) noexcept {
          return kb::detail::ContextAs<R>(self).Pop(out);
        }),
        od_(&od) {}
  DeviceNode(const DeviceNode&) = delete;
  DeviceNode& operator=(const DeviceNode&) = delete;
  DeviceNode(DeviceNode&&) = delete;
  DeviceNode& operator=(DeviceNode&&) = delete;
  ~DeviceNode();

  /** @brief Starts the node (see the file note); `now` is the caller's clock. */
  [[nodiscard]] kb::Status Start(kb::Instant now) noexcept;
  /** @brief One owner-context round (see the file note). */
  [[nodiscard]] kb::Status Step(kb::Instant now) noexcept;
  /** @brief Leaves the bus and frees the stack for another start. Idempotent. */
  [[nodiscard]] kb::Status Stop() noexcept;
  /** @brief The node's state as of the last Start or Step. */
  [[nodiscard]] NodeStatus Snapshot() const noexcept;
  /** @brief True once after the master asked "reset node"; the HAL then restarts the application.
   */
  [[nodiscard]] bool TakeApplicationReset() noexcept;

private:
  NodeConfig config_;
  kb::iface::CanControllerRef can_;
  kb::iface::CanRxSinkRef sink_;
  void* rx_self_;
  bool (*rx_pop_)(void* self, kb::iface::CanRxFrame& out) noexcept;
  const OdBinding* od_;
  bool started_{false};
  bool application_reset_{false};
  kb::Instant last_{};
  NodeStatus status_{};
};

} // namespace kb::canopen

#endif // KB_CANOPEN_DEVICE_NODE_HPP
