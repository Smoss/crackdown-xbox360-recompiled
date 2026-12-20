#pragma once

#include <bit>
#include <cstring>
#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"
#include "lockstep16/skills.h"

namespace guest_test {
constexpr auto record_controller = kHeap + 0x790000, record_actor = record_controller + 8192;
constexpr auto supply_table = record_actor + 16384, supply_state = supply_table + 4096;
inline bool SkillVirtual(PPCContext& ctx, uint8_t* base, uint32_t target,
                         const crackdown::GuestLayout& layout) {
  if (target != layout.get_skills) return false;
  CHECK(ctx.r3.u32 == record_actor);
  get_agent_skills(ctx, base);
  CHECK(ctx.r3.u32 == record_actor + layout.character_skills);
  return true;
}

inline void CheckPersonalRecords(uint8_t* base, const crackdown::GuestLayout& layout) {
  using namespace crackdown;
  using namespace crackdown::mp16;
  constexpr auto vt = record_actor + 1024, writer = vt + 2048, buffer = writer + 512;
  constexpr auto reader = buffer + 512, copy = reader + 512;
  const auto skills = record_actor + layout.character_skills;
  auto word = [&](uint32_t addr, uint32_t value) { StoreBE32(base + addr, 0, value); };
  auto invoke = [&](auto fn, auto... args) {
    auto ctx = Registers(args...);
    fn(ctx, base);
    return ctx.r3.u32;
  };
  word(record_controller + 292, record_actor + 32);
  word(record_actor, vt);
  word(vt + layout.skill_virtual, layout.get_skills);
  for (unsigned i = 0; i < 5; ++i) {
    base[skills + 12 + i] = 1 + i;
    base[skills + 17 + i] = 5 - i;
    word(skills + 28 + 4*i, std::bit_cast<uint32_t>(3.5f + i));
    word(skills + 48 + 4*i, std::bit_cast<uint32_t>(.25f + i));
  }
  base[skills + 341] = 1;
  const auto profile = AgentSkills::Read(base + skills);
  CHECK(profile.Valid());

  // Keep allocation and file I/O outside the test. The native code
  // produces and closes the entire type 3 record in this buffer.
  word(writer + 28, kRecordVersion);
  word(writer + layout.writer_data, buffer);
  word(writer + layout.writer_data + 4, 512);
  base[writer + layout.writer_valid] = 1;
  invoke(begin_record, writer, 3);
  invoke(save_agent_skills, record_controller + layout.controller_skills, writer);
  invoke(close_record, writer);
  CHECK(LoadBE32(base + writer, layout.writer_size) == 20 + AgentSkills::bytes);
  CHECK(LoadBE32(base + buffer, 0) == 0x4352414B);
  CHECK(LoadBE32(base + buffer, 4) == kRecordVersion);
  CHECK(LoadBE32(base + buffer, 8) == 3);
  uint32_t check = 0;
  for (auto byte : profile.data) check ^= byte;
  CHECK(LoadBE32(base + buffer, 12) == check);
  CHECK(LoadBE32(base + buffer, 16) == AgentSkills::bytes);
  CHECK(std::equal(profile.data.begin(), profile.data.end(), base + buffer + 20));

  base[reader + kRecordValid] = 1;
  word(reader + kRecordCapacity, AgentSkills::bytes);
  word(reader + kRecordData, buffer + 20);
  word(reader + kRecordLimit, AgentSkills::bytes);
  invoke(read_skills, copy, reader);
  CHECK(LoadBE32(base + reader, kRecordCursor) == AgentSkills::bytes);
  CHECK(AgentSkills::Read(base + copy) == profile);
  word(writer + layout.writer_size, 0x19000);
  invoke(write_skill_bytes, writer, buffer, 1);
  CHECK(!base[writer + layout.writer_valid]);
  CHECK(LoadBE32(base + writer, layout.writer_size) == 0x19000);

  word(layout.orb_supply_points, supply_table);
  for (unsigned bank : {0u, 1u}) {
    for (unsigned index = 0; index < 40; ++index) {
      base[supply_state + 154] = 1;
      CHECK(invoke(unlock_supply, supply_table, bank, index) == 1);
      CHECK(base[supply_table + 2616 + 40*bank + index] == 1);
      CHECK(!base[supply_state + 154]);
      CHECK(!invoke(unlock_supply, supply_table, bank, index));
    }
  }
  word(layout.orb_supply_points, 0);
}
}  // namespace guest_test

REX_EXTERN(supply_status) { ctx.r3.u64 = guest_test::supply_state; }
REX_EXTERN(save_copy) {
  std::memcpy(base + ctx.r3.u32, base + ctx.r4.u32, ctx.r5.u32);
}
