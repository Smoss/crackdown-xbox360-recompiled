#pragma once

#include <bit>
#include <cstring>
#include "be_bytes.h"
#include "check.h"
#include "guest/guest_world.h"
#include "guest_layout.h"
#include "mp16/campaign.h"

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
  CHECK(layout.campaign_version == kRecordVersion);
  Armory armory{{layout.campaign_version}};
  constexpr auto manager = record_controller + 4096, entries = manager + 128;
  const auto count = armory.format.Weapons();
  word(manager + 12, entries);
  word(manager + 16, uint32_t(entries + count * layout.weapon_stride));
  for (unsigned i = 0; i < count; ++i)
    base[entries + i * layout.weapon_stride + 9] = armory.data[i] = uint8_t(i % 3 == 0 || i == count - 1);
  for (unsigned i = 0; i < 3; ++i) {
    word(manager + 24 + 4*i, 0x10203040 + i);
    StoreBE32(armory.data.data() + count, 4*i, 0x10203040 + i);
  }
  Bytes pending(base + buffer, base + buffer + 20 + AgentSkills::bytes);
  CHECK(UpdateGuestWeapons(pending, armory));
  invoke(begin_record, writer, 17);
  invoke(write_armory, manager + 4, writer);
  invoke(close_record, writer);
  CHECK(LoadBE32(base + writer, layout.writer_size) == pending.size());
  CHECK(std::equal(pending.begin(), pending.end(), base + buffer));
  CHECK(UpdateGuestWeapons(pending, armory));
  CHECK(std::equal(pending.begin(), pending.end(), base + buffer));
  // Retail writes two flags and two times per boss. TU6 appends a
  // second pass over the revealed mask. Use nonzero first and last bits.
  constexpr auto gangs = supply_state + 4096, stats = gangs + 8192;
  constexpr auto times = stats + 6144, cache = times + 512;
  const auto old_gangs = LoadBE32(base + layout.gang_manager, 0);
  const auto old_stats = LoadBE32(base + kBossStats, 0);
  word(layout.gang_manager, gangs);
  word(kBossStats, stats);
  word(stats + kBossTimes, times);
  word(stats + kBossTimes + 4, times + 128);
  if (kRecordVersion == 6) word(stats + 4500, 0x100001);
  Bytes expected(378);
  for (unsigned i = 0; i < 21; ++i) {
    const auto boss = gangs + 512 + 256*i;
    word(gangs + 208 + 4*i, boss);
    base[boss + 144] = expected[18*i] = uint8_t(i % 2);
    base[boss + 148] = expected[18*i + 1] = uint8_t(i == 20);
    word(times + 4*i, i + 13);
    word(times + 128 + 4*i, i + 39);
    StoreBE64(expected.data(), 18*i + 2, i + 13);
    StoreBE64(expected.data(), 18*i + 10, i + 39);
  }
  if (kRecordVersion == 6) {
    expected.resize(399);
    expected[378] = expected.back() = 1;
  }
  word(writer + layout.writer_size, 0);
  invoke(begin_record, writer, 15);
  invoke(write_bosses, cache, writer);
  invoke(close_record, writer);
  CHECK(LoadBE32(base + writer, layout.writer_size) == 20 + expected.size());
  CHECK(std::equal(expected.begin(), expected.end(), base + buffer + 20));
  CHECK(CampaignWorld::ValidRecord(15, expected, armory.format));
  word(layout.gang_manager, old_gangs);
  word(kBossStats, old_stats);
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
