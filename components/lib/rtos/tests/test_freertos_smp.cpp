// The FreeRTOS boundary built for a vanilla SMP kernel (configNUMBER_OF_CORES > 1, no portMUX): the
// boundary does not map affinity, so a pinned request is refused instead of ignored; "no affinity"
// (-1) is accepted. SPDX-License-Identifier: MIT Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>

#include "counting_thread.hpp"
#include "fake_freertos.hpp"
#include "kb/rtos/rtos.hpp"
#include "kb_test.hpp"

using kb::Status;
namespace r = kb::rtos;
namespace f = kb_fake_freertos;

KB_TEST("freertos smp: only an unpinned thread is created") {
  f::Reset();
  KB_CHECK_EQ(r::backend::CoreCount(), 0);
  kb::rtos::detail::ThreadStorage storage{};
  kb::rtos::detail::ThreadCore runs{};
  runs.run = [](kb::rtos::detail::ThreadCore&) noexcept {};
  static std::array<std::byte, 64> stack{};
  kb::rtos::detail::ThreadParams p{}; // pin_core defaults to -1
  p.core = &runs;
  p.stack = stack.data();
  p.stack_bytes = stack.size();
  KB_CHECK_EQ(r::backend::ThreadCreate(storage, p), Status::Ok);
  KB_CHECK_EQ(f::TaskCount(), 1U);
  p.pin_core = 0;
  KB_CHECK_EQ(r::backend::ThreadCreate(storage, p), Status::InvalidArgument);
  p.pin_core = 1;
  KB_CHECK_EQ(r::backend::ThreadCreate(storage, p), Status::InvalidArgument);
  KB_CHECK_EQ(f::TaskCount(), 1U);
  static CountingThread pinned{};
  r::ThreadConfig cfg{};
  cfg.core = 0;
  KB_CHECK_EQ(pinned.Start(cfg).Error(), Status::InvalidArgument);
  KB_CHECK(pinned.State() == r::ThreadState::Idle);
  cfg.core = -1;
  KB_CHECK(pinned.Start(cfg).IsOk());
}
