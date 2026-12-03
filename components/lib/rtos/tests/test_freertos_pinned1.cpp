// The FreeRTOS boundary built for a pinned kernel with one core (portNUM_PROCESSORS = 1): core 0 is
// the only valid index, and Thread::Start refuses core 1 itself, before it creates anything.
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "counting_thread.hpp"
#include "fake_freertos.hpp"
#include "kb/rtos/rtos.hpp"
#include "kb_test.hpp"

using kb::Status;
namespace r = kb::rtos;
namespace f = kb_fake_freertos;

KB_TEST(
    "freertos pinned1: core 1 is refused by Thread::Start before the wake semaphore is created") {
  f::Reset();
  KB_CHECK_EQ(r::backend::CoreCount(), 1);
  static CountingThread beyond{};
  r::ThreadConfig cfg{};
  cfg.core = 1;
  f::FailNextCreate(); // would turn into Fault if Start got as far as creating its wake semaphore
  KB_CHECK_EQ(beyond.Start(cfg).Error(), Status::InvalidArgument);
  KB_CHECK(beyond.State() == r::ThreadState::Idle);
  cfg.core = 0;
  KB_CHECK_EQ(beyond.Start(cfg).Error(),
              Status::Fault); // the pending failure hits the wake semaphore
  KB_CHECK_EQ(f::TaskCount(), 0U);
  f::Reset();
  KB_CHECK(beyond.Start(cfg).IsOk());
  KB_CHECK_EQ(f::Task(0U).core, 0L);
}
