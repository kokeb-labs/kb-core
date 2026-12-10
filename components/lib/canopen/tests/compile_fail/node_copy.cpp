// The node owns the stack's global objects: it cannot be copied (a copy would be a second owner).
//
// EXPECT: (deleted|call to implicitly-deleted|use of deleted)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/canopen/device_node.hpp"

void Copy(const kb::canopen::DeviceNode& node) {
  const kb::canopen::DeviceNode copy{node};
  static_cast<void>(copy);
}
