// The BlobStore contract (ADR-0042) and TwoCopyBlobStore: every result of the contract table, the
// record format byte for byte (an encoder written here, apart from the one under test), the layout
// rules at their boundaries, the gate before every step, medium failures, decay, and a power cut at
// every byte of a write and of an erase, which must leave the record from before or the new one.
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "kb/interfaces/host/host.hpp"
#include "kb/interfaces/interfaces.hpp"
#include "kb/utils/crc.hpp"
#include "kb_test.hpp"

namespace h = kb::iface::host;
namespace i = kb::iface;
using kb::Status;

namespace {

static_assert(!i::BlobStore<int> && !i::BlobMedium<int> && !i::WriteGate<int>);
static_assert(i::BlobStore<i::BlobStoreRef>);

// Two keys on a 1 KiB medium: key 7 at 0/128, key 9 at 256/384, 128-byte copies.
template <uint32_t Unit>
using Medium = h::FakeBlobMedium<1024U, Unit>;
constexpr std::array<i::BlobSlot, 2U> kTwoKeys{{
    {.key = 7U, .copy_a = 0U, .copy_b = 128U, .copy_bytes = 128U},
    {.key = 9U, .copy_a = 256U, .copy_b = 384U, .copy_bytes = 128U},
}};
constexpr i::BlobKey kKey = 7U;

void Put32(std::array<uint8_t, 20>& h, std::size_t at, uint32_t v) {
  h[at] = static_cast<uint8_t>(v);
  h[at + 1U] = static_cast<uint8_t>(v >> 8U);
  h[at + 2U] = static_cast<uint8_t>(v >> 16U);
  h[at + 3U] = static_cast<uint8_t>(v >> 24U);
}

uint32_t Get32(std::span<const uint8_t> m, std::size_t at) {
  return static_cast<uint32_t>(m[at]) | (static_cast<uint32_t>(m[at + 1U]) << 8U) |
         (static_cast<uint32_t>(m[at + 2U]) << 16U) | (static_cast<uint32_t>(m[at + 3U]) << 24U);
}

// The record header as the file note of two_copy_blob_store.hpp describes it.
std::array<uint8_t, 20> Header(uint32_t seq, uint32_t length, uint32_t kind,
                               std::span<const uint8_t> payload) {
  std::array<uint8_t, 20> h{};
  h[0] = 0x4BU;
  h[1] = 0x42U;
  h[2] = 0x4CU;
  h[3] = 0x42U;
  Put32(h, 4U, seq);
  Put32(h, 8U, length);
  Put32(h, 12U, kind);
  kb::utils::Crc32C crc{};
  crc.Update(std::span<const uint8_t>{h}.first(16U));
  crc.Update(payload);
  Put32(h, 16U, crc.Value());
  return h;
}

// Writes a record straight into an erased copy of `m`, as a store of program unit `Unit` would.
template <typename M>
void Plant(M& m, uint32_t offset, uint32_t seq, uint32_t kind, std::span<const uint8_t> payload,
           uint32_t length_field) {
  constexpr uint32_t region = i::BlobHeaderRegion(M::kProgramUnit);
  std::array<uint8_t, 160> buf{};
  buf.fill(M::kBlank);
  const std::array<uint8_t, 20> h = Header(seq, length_field, kind, payload);
  for (std::size_t k = 0U; k < h.size(); ++k) {
    buf[k] = h[k];
  }
  for (std::size_t k = 0U; k < payload.size(); ++k) {
    buf[region + k] = payload[k];
  }
  const std::size_t used = region + payload.size();
  const std::size_t rounded = ((used + M::kProgramUnit) - 1U) / M::kProgramUnit * M::kProgramUnit;
  KB_REQUIRE(m.Program(offset, std::span<const uint8_t>{buf}.first(rounded)) == Status::Ok);
}

template <typename Store>
std::size_t ReadInto(Store& store, std::span<uint8_t> out, Status& status) {
  const kb::Result<std::size_t> r = store.Read(kKey, out);
  status = r.Error();
  return r.ValueOr(0U);
}

// The record of `store` under kKey as a value 0 to 255 in its first byte, or -1 for Empty, -2 for
// any other result.
template <typename Store>
int Value(Store& store) {
  std::array<uint8_t, 64> out{};
  Status s = Status::Ok;
  const std::size_t n = ReadInto(store, out, s);
  int v = -2;
  if (s == Status::Empty) {
    v = -1;
  } else if ((s == Status::Ok) && (n == 40U)) {
    v = out[0];
    for (std::size_t k = 1U; k < n; ++k) {
      v = (out[k] == static_cast<uint8_t>(out[0] + k)) ? v : -3;
    }
  } else {
    v = -2;
  }
  return v;
}

// A 40-byte record whose bytes count up from `first` (5 whole units of 8 plus none, and a tail for
// other units).
std::array<uint8_t, 40> Pattern(uint8_t first) {
  std::array<uint8_t, 40> p{};
  for (std::size_t k = 0U; k < p.size(); ++k) {
    p[k] = static_cast<uint8_t>(first + k);
  }
  return p;
}

} // namespace

KB_TEST("blob: format constants and defaults") {
  KB_CHECK_EQ(i::blob_format::kMagic, 0x424C424BU);
  KB_CHECK_EQ(i::blob_format::kKindData, 1U);
  KB_CHECK_EQ(i::blob_format::kKindTombstone, 2U);
  KB_CHECK_EQ(i::blob_format::kHeaderBytes, 20U);
  KB_CHECK_EQ(i::blob_format::kCrcCovered, 16U);
  KB_CHECK_EQ(i::blob_format::kMaxProgramUnit, 32U);
  using Fake = h::FakeBlobMedium<1024U>;
  KB_CHECK(Fake::kProgramUnit == 8U && Fake::kEraseUnit == 128U && Fake::kBlank == 0xFFU);
  KB_CHECK_EQ(Fake{}.Memory()[0], 0xFFU);
  KB_CHECK_EQ((h::FakeBlobMedium<1024U, 8U, 128U, 0x00U>{}.Memory()[7]), 0x00U);
  const i::BlobSlot slot{};
  KB_CHECK(slot.key == 0U && slot.copy_a == 0U && slot.copy_b == 0U && slot.copy_bytes == 0U);
}

KB_TEST("blob: program unit, header region, serial-number order") {
  KB_CHECK(!i::BlobProgramUnitValid(0U));
  KB_CHECK(i::BlobProgramUnitValid(1U) && i::BlobProgramUnitValid(2U) &&
           i::BlobProgramUnitValid(32U));
  KB_CHECK(!i::BlobProgramUnitValid(3U) && !i::BlobProgramUnitValid(12U) &&
           !i::BlobProgramUnitValid(64U) && !i::BlobProgramUnitValid(33U));
  KB_CHECK_EQ(i::BlobHeaderRegion(1U), 20U);
  KB_CHECK_EQ(i::BlobHeaderRegion(4U), 20U);
  KB_CHECK_EQ(i::BlobHeaderRegion(8U), 24U);
  KB_CHECK_EQ(i::BlobHeaderRegion(16U), 32U);
  KB_CHECK_EQ(i::BlobHeaderRegion(32U), 32U);
  KB_CHECK(i::BlobSequenceNewer(1U, 0U) && !i::BlobSequenceNewer(0U, 1U));
  KB_CHECK(!i::BlobSequenceNewer(5U, 5U));
  KB_CHECK(i::BlobSequenceNewer(0U, 0xFFFFFFFFU) && !i::BlobSequenceNewer(0xFFFFFFFFU, 0U));
  KB_CHECK(i::BlobSequenceNewer(0x7FFFFFFFU, 0U) && !i::BlobSequenceNewer(0x80000000U, 0U));
}

KB_TEST("blob: layout rules at their boundaries") {
  using S = i::BlobSlot;
  // The erase unit equals the program unit unless a case says otherwise.
  const auto valid = [](std::initializer_list<S> slots, uint32_t unit, uint32_t erase = 0U) {
    return i::BlobLayoutValid(std::span<const S>{slots.begin(), slots.size()}, unit,
                              (erase == 0U) ? unit : erase);
  };
  KB_CHECK(!i::BlobLayoutValid(std::span<const S>{}, 8U, 8U));
  KB_CHECK(valid({{1U, 0U, 32U, 32U}}, 8U));            // copies touch, header region 24 < 32
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}}, 3U));           // not a power of two
  KB_CHECK(!valid({{1U, 0U, 24U, 24U}}, 8U));           // no room after the header region
  KB_CHECK(valid({{1U, 0U, 21U, 21U}}, 1U));            // one payload byte, unit 1
  KB_CHECK(!valid({{1U, 0U, 20U, 20U}}, 1U));           // no payload byte
  KB_CHECK(!valid({{1U, 0U, 36U, 36U}}, 8U));           // copy size not a whole number of units
  KB_CHECK(!valid({{1U, 4U, 64U, 32U}}, 8U));           // copy A misaligned
  KB_CHECK(!valid({{1U, 0U, 36U, 32U}}, 8U));           // copy B misaligned
  KB_CHECK(!valid({{1U, 0U, 24U, 32U}}, 8U));           // A and B overlap
  KB_CHECK(!valid({{1U, 32U, 0U, 40U}}, 8U));           // B before A, overlapping
  KB_CHECK(valid({{1U, 40U, 0U, 40U}}, 8U));            // B before A, touching
  KB_CHECK(!valid({{1U, 0xFFFFFFC0U, 0U, 0x80U}}, 8U)); // copy A wraps
  KB_CHECK(!valid({{1U, 0U, 0xFFFFFFC0U, 0x80U}}, 8U)); // copy B wraps
  KB_CHECK(valid({{1U, 0xFFFFFF7FU, 0U, 0x80U}}, 1U));  // copy A ends one byte below 2^32
  KB_CHECK(!valid({{1U, 0xFFFFFF80U, 0U, 0x80U}}, 1U)); // copy A would end at 2^32
  KB_CHECK(valid({{1U, 0U, 0xFFFFFF7FU, 0x80U}}, 1U));  // copy B ends one byte below 2^32
  KB_CHECK(!valid({{1U, 0U, 0xFFFFFF80U, 0x80U}}, 1U)); // copy B would end at 2^32
  KB_CHECK(valid({{1U, 0U, 32U, 32U}, {2U, 64U, 96U, 32U}}, 8U));
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {1U, 64U, 96U, 32U}}, 8U)); // same key
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 0U, 96U, 32U}}, 8U));  // A on A
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 64U, 0U, 32U}}, 8U));  // B on A
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 32U, 96U, 32U}}, 8U)); // A on B
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 64U, 32U, 32U}}, 8U)); // B on B
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 64U, 96U, 32U}, {3U, 100U, 200U, 32U}}, 4U));
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}, {2U, 64U, 96U, 0U}}, 8U)); // a later slot malformed
  // Erase units: each copy starts on one and is whole units long, so two copies never share one.
  KB_CHECK(i::BlobEraseUnitValid(8U, 8U) && i::BlobEraseUnitValid(24U, 8U) &&
           i::BlobEraseUnitValid(2048U, 8U));
  KB_CHECK(!i::BlobEraseUnitValid(0U, 8U) && !i::BlobEraseUnitValid(12U, 8U) &&
           !i::BlobEraseUnitValid(4U, 8U) && !i::BlobEraseUnitValid(8U, 0U));
  KB_CHECK(valid({{1U, 0U, 64U, 64U}}, 8U, 64U));    // one unit each
  KB_CHECK(valid({{1U, 0U, 128U, 128U}}, 8U, 64U));  // two units each
  KB_CHECK(!valid({{1U, 0U, 64U, 128U}}, 8U, 128U)); // both copies in one 128-byte unit (overlap)
  KB_CHECK(!valid({{1U, 0U, 32U, 32U}}, 8U, 64U));   // two copies in one 64-byte erase unit
  KB_CHECK(
      !valid({{1U, 0U, 128U, 96U}}, 8U, 64U)); // copies on units, but 96 bytes is not whole units
  KB_CHECK(!valid({{1U, 0U, 96U, 32U}}, 8U, 64U));   // copies not a whole number of units long
  KB_CHECK(!valid({{1U, 32U, 128U, 64U}}, 8U, 64U)); // copy A not on an erase unit
  KB_CHECK(!valid({{1U, 0U, 160U, 64U}}, 8U, 64U));  // copy B not on an erase unit
  KB_CHECK(!valid({{1U, 0U, 64U, 64U}}, 8U, 12U)); // erase unit not a multiple of the program unit
  KB_CHECK(!valid({{1U, 0U, 64U, 64U}}, 8U, 4U));  // erase unit smaller than the program unit
  KB_CHECK(!i::BlobLayoutValid(std::span<const S>{}, 8U, 0U));
  constexpr std::array<S, 1U> shared{
      {{.key = 1U, .copy_a = 0U, .copy_b = 128U, .copy_bytes = 128U}}};
  KB_CHECK(i::BlobLayoutValid(shared, 8U, 128U));
  KB_CHECK(!i::BlobLayoutValid(shared, 8U, 256U)); // both copies in one 256-byte unit
}

KB_TEST("blob: the fake erases whole units; a layout with both copies in one unit is refused") {
  using M = h::FakeBlobMedium<1024U, 8U, 256U>;
  M m{};
  const std::array<uint8_t, 8> bytes{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
  KB_REQUIRE(m.Program(8U, bytes) == Status::Ok);
  KB_REQUIRE(m.Program(200U, bytes) == Status::Ok);
  KB_REQUIRE(m.Program(256U, bytes) == Status::Ok);
  KB_CHECK_EQ(m.Program(8U, bytes), Status::Fault); // not blank: no second program
  KB_REQUIRE(m.Erase(8U, 8U) == Status::Ok);        // 8 bytes asked, the whole unit erased
  KB_CHECK_EQ(m.Memory()[8], 0xFFU);
  KB_CHECK_EQ(m.Memory()[200], 0xFFU);
  KB_CHECK_EQ(m.Memory()[255], 0xFFU);
  KB_CHECK_EQ(m.Memory()[256], 1U); // the next unit is untouched
  KB_CHECK_EQ(m.Erases(), 1U);
  KB_REQUIRE(m.Erase(248U, 16U) == Status::Ok); // spans two units: both erased
  KB_CHECK_EQ(m.Memory()[256], 0xFFU);
  KB_CHECK_EQ(m.Erase(1024U, 8U), Status::InvalidArgument); // outside the medium
  KB_CHECK_EQ(m.Erase(4U, 8U), Status::InvalidArgument);    // not whole program units
  // Both copies of key 7 (128 bytes each) in one 256-byte erase unit: the store refuses the layout
  // and touches nothing, where erasing one copy would have wiped the other.
  constexpr std::array<i::BlobSlot, 1U> one_unit{
      {{.key = 7U, .copy_a = 0U, .copy_b = 128U, .copy_bytes = 128U}}};
  M shared{};
  i::TwoCopyBlobStore<M> store{shared, one_unit};
  h::FakeWriteGate gate{};
  KB_CHECK(!store.Ready());
  KB_CHECK_EQ(store.Write(7U, bytes, i::WriteGateRef{gate}), Status::NotReady);
  KB_CHECK_EQ(shared.Erases() + shared.Programs(), 0U);
  // The same copies on a medium that erases 128 bytes are fine.
  h::FakeBlobMedium<1024U, 8U, 128U> fine{};
  i::TwoCopyBlobStore<h::FakeBlobMedium<1024U, 8U, 128U>> ok{fine, one_unit};
  KB_CHECK(ok.Ready());
}

KB_TEST("blob: a write the medium lost without an error is a Fault, and the record stays") {
  const std::array<uint8_t, 9> v1{1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
  const std::array<uint8_t, 9> v2{2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 9> out{};
  for (uint32_t skip = 0U; skip < 3U; ++skip) { // the payload's whole unit, its tail, the header
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    m.DropProgram(skip);
    KB_CHECK_EQ(store.Write(kKey, v2, i::WriteGateRef{gate}), Status::Fault);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 1U);
  }
}

KB_TEST("blob: a medium whose blank byte is 0x00 works the same") {
  using M = h::FakeBlobMedium<1024U, 8U, 128U, 0x00U>;
  M m{};
  i::TwoCopyBlobStore<M> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  const std::array<uint8_t, 9> v1{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U};
  const std::array<uint8_t, 3> v2{7U, 7U, 7U};
  std::array<uint8_t, 9> out{};
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
  KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(m.Memory()[20], 0x00U); // header region padding is the blank value
  KB_CHECK_EQ(m.Memory()[33], 0x00U); // tail padding too
  KB_REQUIRE(store.Write(kKey, v2, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 3U);
  KB_CHECK_EQ(out[2], 7U);
  KB_REQUIRE(store.Erase(kKey, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
  KB_CHECK_EQ(m.Overwrites(), 0U);
  // A blank-0x00 medium with a stray 0xFF byte in a header is "not blank".
  M other{};
  KB_REQUIRE(other.Program(8U, std::array<uint8_t, 8>{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0x01U}) ==
             Status::Ok);
  i::TwoCopyBlobStore<M> store2{other, kTwoKeys};
  KB_CHECK_EQ(store2.Read(kKey, out).Error(), Status::CrcMismatch);
}

KB_TEST("blob: a store with a bad layout answers NotReady and has no capacity") {
  Medium<8U> m{};
  constexpr std::array<i::BlobSlot, 1U> bad{
      {{.key = 1U, .copy_a = 0U, .copy_b = 8U, .copy_bytes = 64U}}};
  i::TwoCopyBlobStore<Medium<8U>> store{m, bad};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 4> out{};
  KB_CHECK(!store.Ready());
  KB_CHECK_EQ(store.Read(1U, out).Error(), Status::NotReady);
  KB_CHECK_EQ(store.Write(1U, out, i::WriteGateRef{gate}), Status::NotReady);
  KB_CHECK_EQ(store.Erase(1U, i::WriteGateRef{gate}), Status::NotReady);
  KB_CHECK_EQ(store.Capacity(1U), 0U);
  KB_CHECK_EQ(gate.Asks(), 0U);
  KB_CHECK_EQ(m.Erases() + m.Programs(), 0U);
}

KB_TEST("blob: fresh store, unknown keys, capacity and size limits") {
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 128> buf{};
  KB_CHECK(store.Ready());
  KB_CHECK_EQ(store.Capacity(kKey), 104U);
  KB_CHECK_EQ(store.Capacity(9U), 104U);
  KB_CHECK_EQ(store.Capacity(8U), 0U);
  KB_CHECK_EQ(store.Read(kKey, buf).Error(), Status::Empty);
  KB_CHECK_EQ(store.Read(8U, buf).Error(), Status::InvalidArgument);
  KB_CHECK_EQ(store.Write(8U, std::span<const uint8_t>{buf}.first(1U), i::WriteGateRef{gate}),
              Status::InvalidArgument);
  KB_CHECK_EQ(store.Erase(8U, i::WriteGateRef{gate}), Status::InvalidArgument);
  KB_CHECK_EQ(store.Write(kKey, std::span<const uint8_t>{buf}.first(105U), i::WriteGateRef{gate}),
              Status::OutOfRange);
  KB_CHECK_EQ(gate.Asks(), 0U);
  KB_CHECK_EQ(m.Erases(), 0U);
  KB_CHECK_EQ(store.Write(kKey, std::span<const uint8_t>{buf}.first(104U), i::WriteGateRef{gate}),
              Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, std::span<uint8_t>{buf}.first(103U)).Error(), Status::OutOfRange);
  KB_CHECK_EQ(store.Read(kKey, std::span<uint8_t>{buf}.first(104U)).Value(), 104U);
  KB_CHECK_EQ(store.Read(9U, buf).Error(), Status::Empty); // the other key is untouched
}

KB_TEST("blob: the record format byte for byte, alternating copies, units 1, 8 and 32") {
  const std::array<uint8_t, 3> v1{0x11U, 0x22U, 0x33U};
  const std::array<uint8_t, 9> v2{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U};
  h::FakeWriteGate gate{};
  {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    const std::span<const uint8_t> mem = m.Memory();
    const std::array<uint8_t, 20> want = Header(1U, 3U, 1U, v1);
    for (std::size_t k = 0U; k < want.size(); ++k) {
      KB_CHECK_EQ(mem[k], want[k]);
    }
    for (std::size_t k = 20U; k < 24U; ++k) {
      KB_CHECK_EQ(mem[k], 0xFFU); // header region padding
    }
    KB_CHECK(mem[24] == 0x11U && mem[25] == 0x22U && mem[26] == 0x33U);
    for (std::size_t k = 27U; k < 32U; ++k) {
      KB_CHECK_EQ(mem[k], 0xFFU); // tail padding
    }
    KB_CHECK_EQ(mem[128], 0xFFU); // copy B untouched
    KB_CHECK_EQ(m.Erases(), 1U);
    KB_CHECK_EQ(m.Programs(), 2U); // the tail unit, then the header
    KB_CHECK_EQ(gate.Asks(), 3U);
    // The second record goes to copy B with sequence 2, the third back to A with sequence 3.
    KB_REQUIRE(store.Write(kKey, v2, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(gate.Asks(), 7U); // erase, the whole unit, the tail, the header
    KB_CHECK_EQ(Get32(mem, 128U + 4U), 2U);
    KB_CHECK_EQ(Get32(mem, 128U + 8U), 9U);
    KB_CHECK_EQ(Get32(mem, 4U), 1U);
    std::array<uint8_t, 16> out{};
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK(out[0] == 1U && out[8] == 9U);
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(Get32(mem, 4U), 3U);
    KB_CHECK_EQ(Get32(mem, 128U + 4U), 2U);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 3U);
    KB_CHECK_EQ(out[2], 0x33U);
    KB_CHECK_EQ(m.Overwrites(), 0U);
  }
  {
    Medium<1U> m{};
    i::TwoCopyBlobStore<Medium<1U>> store{m, kTwoKeys};
    KB_CHECK_EQ(store.Capacity(kKey), 108U);
    KB_REQUIRE(store.Write(kKey, v2, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(m.Memory()[20], 1U); // the payload right after the 20-byte header
    KB_CHECK_EQ(m.Memory()[28], 9U);
    KB_CHECK_EQ(m.Memory()[29], 0xFFU);
    KB_CHECK_EQ(m.Programs(), 2U); // the payload in whole units, then the header
    std::array<uint8_t, 9> out{};
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
  }
  {
    Medium<32U> m{};
    i::TwoCopyBlobStore<Medium<32U>> store{m, kTwoKeys};
    KB_CHECK_EQ(store.Capacity(kKey), 96U);
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(m.Memory()[32], 0x11U);
    KB_CHECK_EQ(m.Memory()[20], 0xFFU);
    std::array<uint8_t, 3> out{};
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 3U);
  }
}

KB_TEST("blob: an empty record, a full record, and whole-unit lengths") {
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 104> big{};
  for (std::size_t k = 0U; k < big.size(); ++k) {
    big[k] = static_cast<uint8_t>(k * 7U);
  }
  std::array<uint8_t, 104> out{};
  KB_REQUIRE(store.Write(kKey, std::span<const uint8_t>{}, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(m.Programs(), 1U); // the header only
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 0U);
  KB_CHECK_EQ(store.Read(kKey, std::span<uint8_t>{}).Value(), 0U);
  for (const std::size_t n : {1U, 7U, 8U, 16U, 33U, 64U, 65U, 104U}) {
    KB_REQUIRE(store.Write(kKey, std::span<const uint8_t>{big}.first(n), i::WriteGateRef{gate}) ==
               Status::Ok);
    out.fill(0U);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), n);
    bool same = true;
    for (std::size_t k = 0U; k < n; ++k) {
      same = same && (out[k] == big[k]);
    }
    KB_CHECK(same);
  }
  KB_CHECK_EQ(m.Overwrites(), 0U);
}

KB_TEST("blob: erase writes a tombstone, only when there is a record") {
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 8> out{};
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Ok);
  KB_CHECK_EQ(m.Erases(), 0U); // nothing to erase
  const std::array<uint8_t, 2> v{5U, 6U};
  KB_REQUIRE(store.Write(kKey, v, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
  const std::span<const uint8_t> mem = m.Memory();
  const std::array<uint8_t, 20> want = Header(2U, 0U, 2U, std::span<const uint8_t>{});
  for (std::size_t k = 0U; k < want.size(); ++k) {
    KB_CHECK_EQ(mem[128U + k], want[k]); // copy B, sequence 2, kind 2, length 0
  }
  const uint32_t erases = m.Erases();
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Ok);
  KB_CHECK_EQ(m.Erases(), erases); // already erased
  KB_REQUIRE(store.Write(kKey, v, i::WriteGateRef{gate}) == Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 2U);
  KB_CHECK_EQ(Get32(mem, 4U), 3U);
}

KB_TEST("blob: the gate is asked before every step; a shut gate keeps the record") {
  const std::array<uint8_t, 9> v1{1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
  const std::array<uint8_t, 9> v2{2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
  for (uint32_t open_asks = 0U; open_asks < 5U; ++open_asks) {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    h::FakeWriteGate gate{};
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    gate.ShutAfter(open_asks);
    const Status s = store.Write(kKey, v2, i::WriteGateRef{gate});
    std::array<uint8_t, 9> out{};
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    if (open_asks < 4U) {
      KB_CHECK_EQ(s, Status::NotPermitted);
      KB_CHECK_EQ(out[0], 1U);
      KB_CHECK_EQ(m.Erases(), (open_asks == 0U) ? 1U : 2U);
    } else {
      KB_CHECK_EQ(s, Status::Ok);
      KB_CHECK_EQ(out[0], 2U);
    }
  }
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
  gate.Set(false);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::NotPermitted);
  gate.ShutAfter(1U);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::NotPermitted);
  std::array<uint8_t, 9> out{};
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
  gate.Set(true);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Ok);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
}

KB_TEST("blob: medium failures pass through and keep the record") {
  const std::array<uint8_t, 9> v1{1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
  const std::array<uint8_t, 9> v2{2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 9> out{};
  for (uint32_t skip = 0U; skip < 3U; ++skip) {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    m.FailNext(h::MediumOp::Program, Status::BusError, 1U, skip);
    KB_CHECK_EQ(store.Write(kKey, v2, i::WriteGateRef{gate}), Status::BusError);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 1U);
  }
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
  m.FailNext(h::MediumOp::Erase, Status::Timeout);
  KB_CHECK_EQ(store.Write(kKey, v2, i::WriteGateRef{gate}), Status::Timeout);
  m.FailNext(h::MediumOp::Erase, Status::Fault);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Fault);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
  KB_CHECK_EQ(out[0], 1U);
  // Reads: header A, payload A, header B (blank), then the copy into `out`.
  m.FailNext(h::MediumOp::Read, Status::BusError, 1U, 3U);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::BusError);
  // The copy into `out` reads differently from the check before it, and no other copy is intact.
  m.FlipRead(3U);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::CrcMismatch);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
}

KB_TEST("blob: a read that fails or is disturbed is not a lost copy; nothing is erased") {
  const std::array<uint8_t, 9> r4{4U, 4U, 4U, 4U, 4U, 4U, 4U, 4U, 4U};
  const std::array<uint8_t, 9> r5{5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U};
  const std::array<uint8_t, 9> r6{6U, 6U, 6U, 6U, 6U, 6U, 6U, 6U, 6U};
  const std::array<uint8_t, 9> r7{7U, 7U, 7U, 7U, 7U, 7U, 7U, 7U, 7U};
  h::FakeWriteGate gate{};
  // Copy A = R6 (sequence 3), copy B = R5 (sequence 2): R4 goes to A, R5 to B, R6 back to A.
  const auto prepare = [&](Medium<8U>& m, i::TwoCopyBlobStore<Medium<8U>>& store) {
    KB_REQUIRE(store.Write(kKey, r4, i::WriteGateRef{gate}) == Status::Ok);
    KB_REQUIRE(store.Write(kKey, r5, i::WriteGateRef{gate}) == Status::Ok);
    KB_REQUIRE(store.Write(kKey, r6, i::WriteGateRef{gate}) == Status::Ok);
    KB_REQUIRE(Get32(m.Memory(), 4U) == 3U);
    KB_REQUIRE(Get32(m.Memory(), 128U + 4U) == 2U);
  };
  std::array<uint8_t, 9> out{};
  // The header of A (the newest copy) is unreadable once during Write(R7): A must not be erased.
  {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    prepare(m, store);
    const uint32_t erases = m.Erases();
    const uint32_t programs = m.Programs();
    const uint32_t asks = gate.Asks();
    m.FailNext(h::MediumOp::Read, Status::BusError); // the first read: header A
    KB_CHECK_EQ(store.Write(kKey, r7, i::WriteGateRef{gate}), Status::BusError);
    KB_CHECK_EQ(m.Erases(), erases);
    KB_CHECK_EQ(m.Programs(), programs);
    KB_CHECK_EQ(gate.Asks(), asks);
    KB_CHECK_EQ(Get32(m.Memory(), 4U), 3U); // A still holds R6
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 6U);
    // The same for an Erase.
    m.FailNext(h::MediumOp::Read, Status::BusError);
    KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::BusError);
    KB_CHECK_EQ(m.Erases(), erases);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 6U);
    // And the write goes through once the medium reads again.
    KB_CHECK_EQ(store.Write(kKey, r7, i::WriteGateRef{gate}), Status::Ok);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 7U);
  }
  // Each read of the look at both copies, failing or flipped: header A, payload A, header B,
  // payload B. A flipped read is read again, differs, and gives Fault; nothing is erased.
  for (uint32_t skip = 0U; skip < 4U; ++skip) {
    for (const bool flip : {false, true}) {
      Medium<8U> m{};
      i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
      prepare(m, store);
      const uint32_t erases = m.Erases();
      if (flip) {
        m.FlipRead(skip);
      } else {
        m.FailNext(h::MediumOp::Read, Status::Timeout, 1U, skip);
      }
      KB_CHECK_EQ(store.Write(kKey, r7, i::WriteGateRef{gate}),
                  flip ? Status::Fault : Status::Timeout);
      KB_CHECK_EQ(m.Erases(), erases);
      // Read passes the medium's status through instead of giving the older record R5 (or R6).
      if (flip) {
        m.FlipRead(skip);
      } else {
        m.FailNext(h::MediumOp::Read, Status::Timeout, 1U, skip);
      }
      KB_CHECK_EQ(store.Read(kKey, out).Error(), flip ? Status::Fault : Status::Timeout);
      KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U); // the medium is fine again
      KB_CHECK_EQ(out[0], 6U);
    }
  }
  // A permanent read failure of the newer copy stops Write and Erase every time (the record stays).
  {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    prepare(m, store);
    m.FailNext(h::MediumOp::Read, Status::BusError, 1000U);
    KB_CHECK_EQ(store.Write(kKey, r7, i::WriteGateRef{gate}), Status::BusError);
    KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::BusError);
    KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::BusError);
    m.FailNext(h::MediumOp::Read, Status::Ok);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
    KB_CHECK_EQ(out[0], 6U);
  }
}

KB_TEST("blob: a payload that reads wrong at the last copy falls back to the other intact copy") {
  const std::array<uint8_t, 9> r5{5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U, 5U};
  const std::array<uint8_t, 9> r6{6U, 6U, 6U, 6U, 6U, 6U, 6U, 6U, 6U};
  h::FakeWriteGate gate{};
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  KB_REQUIRE(store.Write(kKey, r5, i::WriteGateRef{gate}) == Status::Ok); // A
  KB_REQUIRE(store.Write(kKey, r6, i::WriteGateRef{gate}) == Status::Ok); // B, the newest
  std::array<uint8_t, 9> out{};
  // Reads: header A, payload A, header B, payload B, then the copy of B into `out`.
  m.FlipRead(4U);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
  KB_CHECK_EQ(out[0], 5U); // the other copy
  // The other copy's own copy-out fails too: the status of that read is not hidden.
  m.FlipRead(4U);
  m.FailNext(h::MediumOp::Read, Status::BusError, 1U, 5U);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::BusError);
  // The other copy is a tombstone: not a record to fall back to.
  KB_REQUIRE(store.Erase(kKey, i::WriteGateRef{gate}) == Status::Ok); // tombstone into A
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
  KB_REQUIRE(store.Write(kKey, r5, i::WriteGateRef{gate}) == Status::Ok); // into B; A tombstone
  m.FlipRead(3U); // header A (the tombstone has no payload), header B, payload B, the copy-out
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::CrcMismatch);
  KB_CHECK_EQ(store.Read(kKey, out).Value(), 9U);
}

KB_TEST("blob: a write that does not read back is a Fault, and the record stays") {
  const std::array<uint8_t, 3> v1{1U, 1U, 1U};
  const std::array<uint8_t, 3> v2{2U, 2U, 2U};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 3> out{};
  {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    // Fresh: the store reads header A and header B, writes, then reads back header and payload.
    m.FlipRead(2U);
    KB_CHECK_EQ(store.Write(kKey, v1, i::WriteGateRef{gate}), Status::Fault);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 3U); // the record is in fact intact
  }
  {
    Medium<8U> m{};
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_REQUIRE(store.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
    // Header A, payload A, header B (blank); after the write: header B, payload B (flipped).
    m.FlipRead(4U);
    KB_CHECK_EQ(store.Write(kKey, v2, i::WriteGateRef{gate}), Status::Fault);
    // B now holds v2 intact. Header A, payload A, header B, payload B; after the write over A:
    // header A (unreadable: the medium's status, not a verdict on the copy).
    m.FailNext(h::MediumOp::Read, Status::BusError, 1U, 4U);
    KB_CHECK_EQ(store.Write(kKey, v1, i::WriteGateRef{gate}), Status::BusError); // not "Fault"
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 3U);
  }
}

KB_TEST("blob: the newest intact copy wins; ties, wrap and decay") {
  const std::array<uint8_t, 2> a{0xAAU, 0xAAU};
  const std::array<uint8_t, 2> b{0xBBU, 0xBBU};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 2> out{};
  const auto first = [&out](i::TwoCopyBlobStore<Medium<8U>>& store) {
    out.fill(0U);
    return store.Read(kKey, out).IsOk() ? static_cast<int>(out[0]) : -1;
  };
  {
    Medium<8U> m{};
    Plant(m, 0U, 5U, 1U, a, 2U);
    Plant(m, 128U, 5U, 1U, b, 2U);
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_CHECK_EQ(first(store), 0xAA); // equal sequences: copy A
    KB_REQUIRE(store.Write(kKey, b, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(Get32(m.Memory(), 128U + 4U), 6U); // written over B
  }
  {
    Medium<8U> m{};
    Plant(m, 0U, 0xFFFFFFFFU, 1U, a, 2U);
    Plant(m, 128U, 0U, 1U, b, 2U);
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_CHECK_EQ(first(store), 0xBB); // 0 follows 0xFFFFFFFF
    KB_REQUIRE(store.Write(kKey, a, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(Get32(m.Memory(), 4U), 1U);
  }
  {
    Medium<8U> m{};
    Plant(m, 0U, 9U, 1U, a, 2U);
    Plant(m, 128U, 8U, 1U, b, 2U);
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_CHECK_EQ(first(store), 0xAA);
    m.Corrupt(24U, 0x01U); // the newest copy's payload decays
    KB_CHECK_EQ(first(store), 0xBB);
    m.Corrupt(128U + 24U, 0x01U);
    KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::CrcMismatch);
    KB_REQUIRE(store.Write(kKey, a, i::WriteGateRef{gate}) == Status::Ok); // no intact copy: A, 1
    KB_CHECK_EQ(Get32(m.Memory(), 4U), 1U);
    KB_CHECK_EQ(first(store), 0xAA);
  }
  {
    Medium<8U> m{};
    Plant(m, 128U, 4U, 1U, b, 2U); // only B
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    KB_CHECK_EQ(first(store), 0xBB);
    KB_REQUIRE(store.Write(kKey, a, i::WriteGateRef{gate}) == Status::Ok);
    KB_CHECK_EQ(Get32(m.Memory(), 4U), 5U); // written over A, after B
    KB_CHECK_EQ(first(store), 0xAA);
  }
}

KB_TEST("blob: malformed headers are not intact") {
  const std::array<uint8_t, 2> a{0xAAU, 0xAAU};
  std::array<uint8_t, 2> out{};
  const auto result = [&out](const auto& plant) {
    Medium<8U> m{};
    plant(m);
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    return store.Read(kKey, out).Error();
  };
  KB_CHECK_EQ(result([&a](Medium<8U>& m) { Plant(m, 0U, 1U, 1U, a, 2U); }), Status::Ok);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) { Plant(m, 0U, 1U, 3U, a, 2U); }), Status::CrcMismatch);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) { Plant(m, 0U, 1U, 0U, a, 2U); }), Status::CrcMismatch);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) { Plant(m, 0U, 1U, 2U, a, 2U); }), Status::CrcMismatch);
  KB_CHECK_EQ(result([](Medium<8U>& m) { Plant(m, 0U, 1U, 2U, std::span<const uint8_t>{}, 0U); }),
              Status::Empty);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) {
                Plant(m, 0U, 1U, 1U, a, 2U);
                m.Corrupt(0U, 0x01U); // the magic
              }),
              Status::CrcMismatch);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) {
                Plant(m, 0U, 1U, 1U, a, 2U);
                m.Corrupt(19U, 0x80U); // the CRC
              }),
              Status::CrcMismatch);
  KB_CHECK_EQ(result([](Medium<8U>& m) {
                std::array<uint8_t, 8> one{};
                one.fill(0xFFU);
                one[7] = 0xFEU; // one header bit programmed
                KB_REQUIRE(m.Program(8U, one) == Status::Ok);
              }),
              Status::CrcMismatch);
  // A length one past the capacity, with a CRC over the blank bytes it would cover (the last one is
  // copy B's first byte).
  KB_CHECK_EQ(result([](Medium<8U>& m) {
                std::array<uint8_t, 105> blank{};
                blank.fill(0xFFU);
                const std::array<uint8_t, 20> hdr = Header(1U, 105U, 1U, blank);
                std::array<uint8_t, 24> region{};
                region.fill(0xFFU);
                for (std::size_t k = 0U; k < hdr.size(); ++k) {
                  region[k] = hdr[k];
                }
                KB_REQUIRE(m.Program(0U, region) == Status::Ok);
              }),
              Status::CrcMismatch);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) {
                Plant(m, 0U, 1U, 1U, a, 2U);
                m.FailNext(h::MediumOp::Read, Status::BusError); // header A unreadable
              }),
              Status::BusError);
  KB_CHECK_EQ(result([&a](Medium<8U>& m) {
                Plant(m, 0U, 1U, 1U, a, 2U);
                m.FailNext(h::MediumOp::Read, Status::BusError, 1U, 1U); // payload A unreadable
              }),
              Status::BusError);
}

KB_TEST("blob: a long payload is checked in chunks") {
  Medium<8U> m{};
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  h::FakeWriteGate gate{};
  std::array<uint8_t, 100> v{};
  for (std::size_t k = 0U; k < v.size(); ++k) {
    v[k] = static_cast<uint8_t>(k);
  }
  KB_REQUIRE(store.Write(kKey, v, i::WriteGateRef{gate}) == Status::Ok);
  std::array<uint8_t, 100> out{};
  for (const uint32_t at : {0U, 31U, 32U, 63U, 64U, 99U}) {
    m.Corrupt(24U + at, 0x10U);
    KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::CrcMismatch);
    m.Corrupt(24U + at, 0x10U);
    KB_CHECK_EQ(store.Read(kKey, out).Value(), 100U);
  }
  // A failed read of the third chunk: the medium's status.
  m.FailNext(h::MediumOp::Read, Status::BusError, 1U, 3U);
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::BusError);
  // A payload whose two chunks are equal: a failed read of the second leaves the first in the
  // buffer, which matches; the copy is still not intact, and the failure is reported.
  std::array<uint8_t, 64> twice{};
  for (std::size_t k = 0U; k < twice.size(); ++k) {
    twice[k] = static_cast<uint8_t>(k % 32U);
  }
  KB_REQUIRE(store.Erase(kKey, i::WriteGateRef{gate}) == Status::Ok);
  Medium<8U> fresh{};
  i::TwoCopyBlobStore<Medium<8U>> other{fresh, kTwoKeys};
  KB_REQUIRE(other.Write(kKey, twice, i::WriteGateRef{gate}) == Status::Ok);
  fresh.FailNext(h::MediumOp::Read, Status::BusError, 1U, 2U); // header A, chunk 1, chunk 2
  KB_CHECK_EQ(other.Read(kKey, out).Error(), Status::BusError);
  KB_CHECK_EQ(other.Read(kKey, out).Value(), 64U);
}

namespace {
// Runs `act` on a copy of `before` with the power cut after every possible byte count, then reads
// with a fresh store after power-on. Returns false when an outcome is not `old_value` (or
// `old_alt`) before the commit, or not `new_value` after an uncut action; `total` gets the bytes
// the uncut action changes. The last bytes programmed are the header region's padding, after the
// 20 header bytes: a cut there may leave either record.
template <typename M, typename Act>
bool EveryCut(const M& before, Act act, int old_value, int new_value, uint32_t& total,
              int old_alt = 1000) {
  constexpr uint32_t pad = i::BlobHeaderRegion(M::kProgramUnit) - 20U;
  M full = before;
  bool ok = true;
  {
    i::TwoCopyBlobStore<M> store{full, kTwoKeys};
    ok = act(store) == Status::Ok;
  }
  total = full.BytesChanged() - before.BytesChanged();
  ok = ok && (total != 0U);
  for (uint32_t n = 0U; n <= total; ++n) {
    M m = before;
    {
      i::TwoCopyBlobStore<M> store{m, kTwoKeys};
      m.CutPowerAfter(n);
      const Status s = act(store);
      ok = ok && ((n < total) ? (s == Status::Fault) : (s == Status::Ok));
      ok = ok && ((n < total) != m.Powered());
    }
    m.PowerOn();
    i::TwoCopyBlobStore<M> store{m, kTwoKeys};
    const int v = Value(store);
    const bool old = (v == old_value) || (v == old_alt);
    if (n < (total - pad)) {
      ok = ok && old;
    } else if (n < total) {
      ok = ok && (old || (v == new_value));
    } else {
      ok = ok && (v == new_value);
    }
    // The store still works after the cut.
    h::FakeWriteGate gate{};
    const std::array<uint8_t, 40> p = Pattern(200U);
    ok = ok && (store.Write(kKey, p, i::WriteGateRef{gate}) == Status::Ok) && (Value(store) == 200);
    KB_CHECK(ok);
  }
  return ok;
}

template <uint32_t Unit>
void PowerCuts() {
  using M = Medium<Unit>;
  h::FakeWriteGate gate{};
  const std::array<uint8_t, 40> v1 = Pattern(10U);
  const std::array<uint8_t, 40> v2 = Pattern(20U);
  const std::array<uint8_t, 40> v3 = Pattern(30U);
  const auto write_v3 = [&](i::TwoCopyBlobStore<M>& s) {
    return s.Write(kKey, v3, i::WriteGateRef{gate});
  };
  const auto erase = [&](i::TwoCopyBlobStore<M>& s) {
    return s.Erase(kKey, i::WriteGateRef{gate});
  };
  uint32_t total = 0U;

  // Fresh medium: a cut first write leaves no record: Empty while the header is blank, CrcMismatch
  // once a header byte is torn or programmed.
  M fresh{};
  KB_CHECK(EveryCut(fresh, write_v3, -1, 30, total, -2));
  KB_CHECK(total > 128U);

  // One copy holds v1: a cut write leaves v1.
  M one{};
  {
    i::TwoCopyBlobStore<M> s{one, kTwoKeys};
    KB_REQUIRE(s.Write(kKey, v1, i::WriteGateRef{gate}) == Status::Ok);
  }
  KB_CHECK(EveryCut(one, write_v3, 10, 30, total));
  KB_CHECK(EveryCut(one, erase, 10, -1, total));

  // Both copies hold records (v1 older, v2 newer): a cut write overwrites v1's copy and leaves v2,
  // never v1.
  M two = one;
  {
    i::TwoCopyBlobStore<M> s{two, kTwoKeys};
    KB_REQUIRE(s.Write(kKey, v2, i::WriteGateRef{gate}) == Status::Ok);
  }
  KB_CHECK(EveryCut(two, write_v3, 20, 30, total));
  KB_CHECK(EveryCut(two, erase, 20, -1, total));
}
} // namespace

KB_TEST("blob: a power cut at every byte of a write or an erase leaves the old or the new record") {
  PowerCuts<1U>();
  PowerCuts<8U>();
  PowerCuts<32U>();
}

KB_TEST("blob: a cut first write that reached the header reads as CrcMismatch, not Empty") {
  Medium<8U> m{};
  h::FakeWriteGate gate{};
  const std::array<uint8_t, 8> v{};
  {
    i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
    // Erase 128 bytes, program 8 payload bytes, then 2 header bytes before the cut.
    m.CutPowerAfter(128U + 8U + 2U);
    KB_CHECK_EQ(store.Write(kKey, v, i::WriteGateRef{gate}), Status::Fault);
    KB_CHECK_EQ(store.Read(kKey, std::span<uint8_t>{}).Error(), Status::NotReady); // medium off
  }
  m.PowerOn();
  i::TwoCopyBlobStore<Medium<8U>> store{m, kTwoKeys};
  std::array<uint8_t, 8> out{};
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::CrcMismatch);
  KB_CHECK_EQ(store.Erase(kKey, i::WriteGateRef{gate}), Status::Ok); // a tombstone clears it
  KB_CHECK_EQ(store.Read(kKey, out).Error(), Status::Empty);
}

KB_TEST("blob: FakeBlobStore through BlobStoreRef and WriteGateRef") {
  h::FakeBlobStore fake{};
  i::BlobStoreRef store{fake};
  KB_CHECK(store.Context() == &fake);
  h::FakeWriteGate gate{};
  const i::WriteGateRef g{gate};
  KB_CHECK(g.IsOpen());
  KB_CHECK_EQ(store.Capacity(1U), 232U);
  KB_CHECK_EQ(store.Capacity(4U), 232U);
  KB_CHECK_EQ(store.Capacity(5U), 0U);
  const std::array<uint8_t, 4> v{1U, 2U, 3U, 4U};
  std::array<uint8_t, 4> out{};
  KB_CHECK_EQ(store.Read(2U, out).Error(), Status::Empty);
  KB_CHECK_EQ(store.Write(2U, v, g), Status::Ok);
  KB_CHECK_EQ(store.Read(2U, out).Value(), 4U);
  KB_CHECK_EQ(out[3], 4U);
  KB_CHECK_EQ(store.Read(3U, out).Error(), Status::Empty);
  KB_CHECK_EQ(store.Write(5U, v, g), Status::InvalidArgument);
  fake.Medium().FailNext(h::MediumOp::Erase, Status::BusError);
  KB_CHECK_EQ(store.Write(2U, v, g), Status::BusError);
  gate.Set(false);
  KB_CHECK(!g.IsOpen());
  KB_CHECK_EQ(store.Erase(2U, g), Status::NotPermitted);
  gate.Set(true);
  KB_CHECK_EQ(store.Erase(2U, g), Status::Ok);
  KB_CHECK_EQ(store.Read(2U, out).Error(), Status::Empty);
  KB_CHECK_EQ(gate.Asks(), 9U);
}
