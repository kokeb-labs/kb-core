// The blob store contract makes every writer pass a gate: a Write() and an Erase() without one do
// not satisfy it, so a store cannot stall the core without asking (ADR-0042).
//
// EXPECT: (static assertion failed|static_assert|constraints not satisfied)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstddef>
#include <cstdint>
#include <span>

#include "kb/interfaces/blob_store.hpp"

struct UngatedStore {
  kb::Result<std::size_t> Read(kb::iface::BlobKey key, std::span<uint8_t> out) noexcept {
    return kb::Result<std::size_t>::Success(static_cast<std::size_t>(key) + out.size());
  }
  kb::Status Write(kb::iface::BlobKey key, std::span<const uint8_t> data) noexcept {
    return ((key != 0U) && !data.empty()) ? kb::Status::Ok : kb::Status::InvalidArgument;
  }
  kb::Status Erase(kb::iface::BlobKey key) noexcept {
    return (key != 0U) ? kb::Status::Ok : kb::Status::InvalidArgument;
  }
  std::size_t Capacity(kb::iface::BlobKey key) const noexcept {
    return key;
  }
};
static_assert(kb::iface::BlobStore<UngatedStore>, "must fail: Write and Erase take no gate");
