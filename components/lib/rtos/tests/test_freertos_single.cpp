// The FreeRTOS boundary built for a single-core kernel (no KB_FREERTOS_PINNED, no
// configNUMBER_OF_CORES): no affinity, a thread's pin request is ignored, a spin lock is the global
// mask with its own count. SPDX-License-Identifier: MIT Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>

#include "counting_thread.hpp"
#include "fake_freertos.hpp"
#include "kb/rtos/rtos.hpp"
#include "kb_test.hpp"

using kb::Status;
namespace r = kb::rtos;
namespace f = kb_fake_freertos;

KB_TEST("freertos single: no affinity, a pin request is ignored and the task is created unpinned") {
  f::Reset();
  KB_CHECK_EQ(r::backend::CoreCount(), 0);
  kb::rtos::detail::ThreadStorage storage{};
  kb::rtos::detail::ThreadCore runs{};
  runs.run = [](kb::rtos::detail::ThreadCore&) noexcept {};
  static std::array<std::byte, 64> stack{};
  kb::rtos::detail::ThreadParams p{};
  p.core = &runs;
  p.stack = stack.data();
  p.stack_bytes = stack.size();
  p.pin_core = 5;
  KB_CHECK_EQ(r::backend::ThreadCreate(storage, p), Status::Ok);
  KB_CHECK_EQ(f::TaskCount(), 1U);
  KB_CHECK_EQ(f::Task(0U).core, -1L);
  static CountingThread pinned{};
  r::ThreadConfig cfg{};
  cfg.core = 1;
  KB_CHECK(pinned.Start(cfg).IsOk());
}

KB_TEST("freertos single: a SpinLock is the global mask and counts its own sections") {
  f::Reset();
  r::SpinLock lock{};
  {
    const r::CriticalSection outer{lock};
    const r::CriticalSection inner{lock};
    KB_CHECK_EQ(f::CriticalDepth(), 2);
  }
  KB_CHECK_EQ(f::CriticalDepth(), 0);
  // Directly on the seam: another section is open, so an exit the lock never entered must not close
  // it.
  r::detail::SpinStorage storage{};
  r::backend::SpinInit(storage);
  r::backend::EnterCritical();
  r::backend::SpinExit(storage);
  KB_CHECK_EQ(f::CriticalDepth(), 1);
  r::backend::SpinEnter(storage);
  r::backend::SpinEnter(storage);
  KB_CHECK_EQ(f::CriticalDepth(), 3);
  r::backend::SpinExit(storage);
  r::backend::SpinExit(storage);
  r::backend::SpinExit(storage); // one too many
  KB_CHECK_EQ(f::CriticalDepth(), 1);
  r::backend::SpinEnter(storage);
  r::backend::SpinDestroy(storage); // ends the lock: its open section is forgotten
  r::backend::SpinExit(storage);
  KB_CHECK_EQ(f::CriticalDepth(), 2);
  r::backend::SpinEnter(storage);
  r::backend::SpinInit(storage); // a fresh lock
  r::backend::SpinExit(storage);
  KB_CHECK_EQ(f::CriticalDepth(), 3);
  r::backend::ExitCritical();
  r::backend::ExitCritical();
  r::backend::ExitCritical();
  KB_CHECK_EQ(f::CriticalDepth(), 0);
}
