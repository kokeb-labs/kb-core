// Tests of the application vocabulary of ADR-0037 (reading.hpp, outcome.hpp, presence.hpp,
// type_erasure.hpp): readings and their producer helpers (the producer half of the M8 regression;
// the reader half, ageing by sequence, is in components/lib/runtime/tests/channels/), outcomes and
// completions, presence and part sets, and the ContextAs conversion of DEV-KBC-004.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>
#include <string_view>
#include <type_traits>

#include "kb/utils/outcome.hpp"
#include "kb/utils/presence.hpp"
#include "kb/utils/reading.hpp"
#include "kb/utils/status.hpp"
#include "kb/utils/time.hpp"
#include "kb/utils/type_erasure.hpp"
#include "kb_test.hpp"

namespace {

enum class Part : uint8_t { A, B, C, D, E };

static_assert(std::is_trivially_copyable_v<kb::Reading<int32_t>>,
              "a reading crosses channels by copy");
static_assert(std::is_trivially_copyable_v<kb::Outcome> &&
              std::is_trivially_copyable_v<kb::Completion>);
static_assert(std::is_trivially_copyable_v<kb::PresenceEntry<Part>>);
static_assert(!kb::Reading<int>{}.IsOk(), "a default reading is NotYet, never data");
static_assert(!kb::Outcome{}.IsDoneOk(), "a default outcome is a refusal");
static_assert(kb::Outcome{}.Ticket() == 0U, "a default outcome has no ticket");

using Set5 = kb::PartSet<Part, 5U>;

// The values of Presence and CompletionState cross images (a PartRow, a ring record): they are fixed.
static_assert((static_cast<uint8_t>(kb::Presence::NotFitted) == 0U) &&
              (static_cast<uint8_t>(kb::Presence::Probing) == 1U) &&
              (static_cast<uint8_t>(kb::Presence::Ok) == 2U) &&
              (static_cast<uint8_t>(kb::Presence::Degraded) == 3U) &&
              (static_cast<uint8_t>(kb::Presence::Absent) == 4U) &&
              (static_cast<uint8_t>(kb::Presence::Faulted) == 5U) &&
              (static_cast<uint8_t>(kb::Presence::Blocked) == 6U));
static_assert((static_cast<uint8_t>(kb::CompletionState::Pending) == 0U) &&
              (static_cast<uint8_t>(kb::CompletionState::Done) == 1U) &&
              (static_cast<uint8_t>(kb::CompletionState::Lost) == 2U));
static_assert((static_cast<uint8_t>(kb::OutcomeKind::Done) == 0U) &&
              (static_cast<uint8_t>(kb::OutcomeKind::Pending) == 1U) &&
              (static_cast<uint8_t>(kb::OutcomeKind::Refused) == 2U));
static_assert((static_cast<uint8_t>(kb::Quality::NotYet) == 0U) &&
              (static_cast<uint8_t>(kb::Quality::Ok) == 1U) &&
              (static_cast<uint8_t>(kb::Quality::Stale) == 2U) &&
              (static_cast<uint8_t>(kb::Quality::Failed) == 3U) &&
              (static_cast<uint8_t>(kb::Quality::OutOfRange) == 4U) &&
              (static_cast<uint8_t>(kb::Quality::NotFitted) == 5U));
// Defaults are zero, never a made-up value.
static_assert(kb::Completion{}.detail == 0U);
static_assert((kb::Reading<int>{}.sample_seq == 0U) && (kb::Reading<int>{}.sampled_at_us == 0U));
// One bit per part: no spare word, and one part is a valid set.
static_assert(sizeof(Set5) == sizeof(uint32_t));
static_assert(sizeof(kb::PartSet<Part, 32U>) == sizeof(uint32_t));
static_assert(kb::PartSet<Part, 1U>::Capacity() == 1U);

struct Counter {
  int value{0};
};

} // namespace

KB_TEST("reading: names of every quality, and Unknown out of range") {
  for (uint8_t i = 0U; i < kb::kQualityCount; ++i) {
    KB_CHECK(std::string_view{kb::ToString(static_cast<kb::Quality>(i))} != "Unknown");
  }
  KB_CHECK(std::string_view{kb::ToString(static_cast<kb::Quality>(kb_test::Rt<uint8_t>(99U)))} ==
           "Unknown");
  KB_CHECK(std::string_view{kb::ToString(
               static_cast<kb::Quality>(kb_test::Rt<uint8_t>(kb::kQualityCount)))} == "Unknown");
  KB_CHECK(std::string_view{kb::ToString(kb::Quality::NotFitted)} == "NotFitted");
  KB_CHECK_EQ(kb::kQualityCount, 6U);
}

KB_TEST("reading: a new sample and a failed sample move sample_seq and take the producer's time") {
  kb::Reading<int32_t> r{};
  KB_CHECK(r.quality == kb::Quality::NotYet);
  r = kb::NewSample(r, int32_t{42}, kb::Quality::Ok, kb::Instant{kb_test::Rt<uint64_t>(1000U)});
  KB_CHECK(r.IsOk());
  KB_CHECK_EQ(r.sample_seq, 1U);
  KB_CHECK_EQ(r.sampled_at_us, 1000U);
  KB_CHECK_EQ(r.value, 42);
  r = kb::FailedSample(r, kb::Instant{2000U});
  KB_CHECK(r.quality == kb::Quality::Failed);
  KB_CHECK_EQ(r.sample_seq, 2U);
  KB_CHECK_EQ(r.sampled_at_us, 2000U);
  KB_CHECK_EQ(r.value, 42); // the last value is kept for diagnostics, tagged Failed
}

KB_TEST("M8: marking a frozen value Stale never moves sample_seq or sampled_at_us") {
  kb::Reading<int32_t> r =
      kb::NewSample(kb::Reading<int32_t>{}, int32_t{7}, kb::Quality::Ok, kb::Instant{50U});
  const kb::Reading<int32_t> stale = kb::MarkStale(r);
  KB_CHECK(stale.quality == kb::Quality::Stale);
  KB_CHECK_EQ(stale.sample_seq, r.sample_seq);       // the old StaleAfter bumped it
  KB_CHECK_EQ(stale.sampled_at_us, r.sampled_at_us); // the old StaleAfter re-stamped it
  KB_CHECK(kb::MarkStale(kb::Reading<int32_t>{}).quality == kb::Quality::NotYet);
}

KB_TEST("outcome: Done, Pending and Refused, the status rules, and the names") {
  const kb::Outcome p = kb::Outcome::Pending(kb_test::Rt<uint32_t>(17U));
  KB_CHECK(p.Kind() == kb::OutcomeKind::Pending);
  KB_CHECK(p.Code() == kb::Status::NotReady); // never mistaken for a finished effect
  KB_CHECK_EQ(p.Ticket(), 17U);
  KB_CHECK(!p.IsDoneOk());
  const kb::Outcome done = kb::Outcome::Done(kb_test::Rt(kb::Status::Ok));
  KB_CHECK(done.IsDoneOk());
  KB_CHECK_EQ(done.Ticket(), 0U);
  KB_CHECK(!kb::Outcome::Done(kb::Status::BusError).IsDoneOk());
  const kb::Outcome r = kb::Outcome::Refused(kb::Status::NotPermitted);
  KB_CHECK(r.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(r.Code() == kb::Status::NotPermitted);
  KB_CHECK_EQ(r.Ticket(), 0U);
  KB_CHECK(kb::Outcome::Refused(kb_test::Rt(kb::Status::Ok)).Code() == kb::Status::Fault);
  const kb::Outcome d{};
  KB_CHECK(d.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(d.Code() == kb::Status::NotReady);
  KB_CHECK(std::string_view{kb::ToString(kb::OutcomeKind::Pending)} == "Pending");
  KB_CHECK(std::string_view{kb::ToString(static_cast<kb::OutcomeKind>(kb_test::Rt<uint8_t>(3U)))} ==
           "Unknown");
  KB_CHECK(std::string_view{kb::ToString(kb::Status::NotPermitted)} == "NotPermitted");
}

KB_TEST("completion: defaults to Pending, only Done with Ok is IsDoneOk, names") {
  kb::Completion c{};
  KB_CHECK(c.state == kb::CompletionState::Pending);
  KB_CHECK(!c.IsDoneOk());
  c.state = kb::CompletionState::Done;
  c.status = kb::Status::Ok;
  KB_CHECK(c.IsDoneOk());
  c.status = kb::Status::BusError;
  KB_CHECK(!c.IsDoneOk());
  for (uint8_t i = 0U; i < kb::kCompletionStateCount; ++i) {
    KB_CHECK(std::string_view{kb::ToString(static_cast<kb::CompletionState>(i))} != "Unknown");
  }
  KB_CHECK(std::string_view{kb::ToString(
               static_cast<kb::CompletionState>(kb_test::Rt<uint8_t>(3U)))} == "Unknown");
}

KB_TEST("presence: usable only Ok and Degraded; names; a default entry is Probing") {
  for (uint8_t i = 0U; i < kb::kPresenceCount; ++i) {
    const auto p = static_cast<kb::Presence>(i);
    KB_CHECK(std::string_view{kb::ToString(p)} != "Unknown");
    KB_CHECK_EQ(kb::IsUsable(p), (p == kb::Presence::Ok) || (p == kb::Presence::Degraded));
  }
  KB_CHECK(std::string_view{kb::ToString(static_cast<kb::Presence>(kb_test::Rt<uint8_t>(7U)))} ==
           "Unknown");
  const kb::PresenceEntry<Part> e{};
  KB_CHECK(e.presence == kb::Presence::Probing);
  KB_CHECK(e.cause == kb::Status::Ok);
  KB_CHECK_EQ(e.detail, 0U);
}

KB_TEST("part set: insert, erase, contains, count, set algebra, first, equality") {
  Set5 s{};
  KB_CHECK(s.Empty());
  KB_CHECK_EQ(Set5::Capacity(), 5U);
  s.Insert(Part::B).Insert(Part::E);
  KB_CHECK(s.Contains(Part::B) && s.Contains(Part::E) && !s.Contains(Part::A));
  KB_CHECK_EQ(s.Count(), 2U);
  KB_CHECK(s.First(Part::A) == Part::B);
  s.Insert(static_cast<Part>(kb_test::Rt<uint8_t>(40U))); // out of range: ignored
  KB_CHECK_EQ(s.Count(), 2U);
  KB_CHECK(!s.Contains(static_cast<Part>(kb_test::Rt<uint8_t>(40U))));
  Set5 t{};
  t.Insert(Part::E).Insert(Part::C);
  KB_CHECK_EQ(s.Union(t).Count(), 3U);
  KB_CHECK_EQ(s.Intersect(t).Count(), 1U);
  KB_CHECK(s.Minus(t).Contains(Part::B) && !s.Minus(t).Contains(Part::E));
  s.Erase(Part::B).Erase(static_cast<Part>(kb_test::Rt<uint8_t>(40U)));
  KB_CHECK(s.First(Part::A) == Part::E);
  KB_CHECK(Set5{}.First(Part::D) == Part::D);
  KB_CHECK(Set5{}.Insert(Part::A).First(Part::D) == Part::A); // part 0 is found
  // Exactly one past the last part is out of range: never inserted, counted or contained.
  const auto past = static_cast<Part>(kb_test::Rt<uint8_t>(5U));
  KB_CHECK(!Set5::InRange(past));
  KB_CHECK_EQ(Set5{}.Insert(past).Count(), 0U);
  enum class Word : uint8_t { Zero = 0, Last = 31 };
  using Word32 = kb::PartSet<Word, 32U>;
  KB_CHECK(Word32{}.First(Word::Last) == Word::Last); // a full word: no read past it
  Word32 full{};
  for (uint8_t i = 0U; i < 32U; ++i) {
    full.Insert(static_cast<Word>(i));
  }
  KB_CHECK_EQ(full.Count(), 32U); // a full word: Count reads no word past it
  KB_CHECK(!full.Contains(static_cast<Word>(kb_test::Rt<uint8_t>(32U))));
  KB_CHECK(!(s == t));
  s.Insert(Part::C);
  KB_CHECK(s == t);
}

KB_TEST("part set: sizes past one word (40 parts) keep every bit") {
  enum class Many : uint8_t { First = 0, Last = 39 };
  kb::PartSet<Many, 40U> s{};
  for (uint8_t i = 0U; i < 40U; i = static_cast<uint8_t>(i + 3U)) {
    s.Insert(static_cast<Many>(i));
  }
  KB_CHECK_EQ(s.Count(), 14U);
  KB_CHECK(s.Contains(static_cast<Many>(39U)));
  KB_CHECK(!s.Contains(static_cast<Many>(38U)));
}

KB_TEST("type erasure: ContextAs gives the object back through void* and const void*") {
  Counter c{};
  void* erased = &c;
  kb::detail::ContextAs<Counter>(erased).value = 5;
  const void* cerased = &c;
  KB_CHECK_EQ(kb::detail::ContextAs<Counter>(cerased).value, 5);
  KB_CHECK_EQ(c.value, 5);
}
