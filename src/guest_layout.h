#pragma once

#include <array>
#include <cstdint>

#include "guest_build.h"

namespace crackdown {

// Where the host code finds the game's globals and object fields in each recompiled guest. The Title Update 6 guest is
// a rebuild, so these differ; code that is shared between the builds reads them through Layout(). Evidence per entry:
// config/tu6/address-map.csv.
struct GuestLayout {
  uint32_t camera_aspect;
  uint32_t time_scale;
  uint32_t timing_object;
  uint32_t limiter_frame_rate;
  uint32_t measured_frame_valid;
  uint32_t measured_frame_ms;
  uint32_t player_controller;
  uint32_t coop_session;
  // The checksum manager the co-op sync check sums (src/sync_checksum_dump.h).
  uint32_t sync_checksum_manager;
  uint32_t entity_manager;
  uint32_t network;
  uint32_t event_manager;
  uint32_t district_owner_return;
  uint32_t enforcer_event_return;
  uint32_t gang_reset_return;
  uint32_t gang_clock;
  uint32_t gang_manager;
  uint32_t gang_rating;
  uint32_t gang_active;
  uint32_t gang_dispatch;
  uint32_t gang_id;
  uint32_t gang_pause;
  uint32_t npc_role;
  uint32_t npc_ordinary;
  uint32_t npc_squad;
  uint32_t route_retry_return;
  uint32_t gang_reset_register;
  uint32_t district_manager;
  uint32_t city_characters;
  uint32_t character_visible;
  uint32_t character_model;
  uint32_t character_actor;
  uint32_t animation_manager;
  uint32_t character_animation;
  uint32_t character_animation_map;
  uint32_t character_animation_clip;
  uint32_t character_distance;
  uint32_t character_lod;
  uint32_t character_owner;
  uint32_t owner_bias;
  uint32_t crowd_views;
  uint32_t crowd_eligible;
  uint32_t water_manager;
  uint32_t sync_enabled;
  uint32_t explosion_manager;
  uint32_t motion_transform;
  uint32_t motion_linear;
  uint32_t motion_angular;
  uint32_t respawn_event;
  uint32_t vehicle_wreck;
  uint32_t controller_spawn_state;
  uint32_t controller_member;
  uint32_t member_controller;
  uint32_t controller_bank;
  uint32_t supply_unlock_return;
  uint32_t boss_dossier_return;
  uint32_t campaign_read_return;
  uint32_t campaign_finish_return;
  uint32_t boss_discovery;
  uint32_t boss_stats;
  uint32_t boss_defeat;
  uint32_t campaign_version;
  uint32_t weapon_stride;
  uint32_t armory;
  uint32_t campaign_time_reader;
  std::array<uint32_t, 6> world_writers;
  uint32_t writer_data;
  uint32_t writer_size;
  uint32_t writer_valid;
  uint32_t controller_skills;
  uint32_t controller_event16;
  uint32_t ai_subject;
  uint32_t ai_vehicle;
  uint32_t vehicle_seats;
  uint32_t driver_link;
  uint32_t controller_tracker;
  uint32_t level;
  uint32_t member_name;
  uint32_t controller_preset;
  uint32_t controller_spawn;
  uint32_t member_ready;
  uint32_t member_data;
  uint32_t remote;
  uint32_t skill_defaults;
  uint32_t register_result;
  uint32_t action_vtable;
  uint32_t position_agent;
  uint32_t position_body;
  uint32_t position_bytes;
  uint32_t action_count;
  uint32_t get_skills;
  uint32_t skill_virtual;
  uint32_t character_skills;
  uint32_t streaming;
  uint32_t fade_radius;
  uint32_t fade_scale;
  uint32_t font_object;
  uint32_t camera_tuning;
  uint32_t presentation_flag;
  uint32_t frontend_singleton;
  std::array<uint32_t, 5> thrown_weapon_vtables;

  uint32_t repeat_present_return;
  uint32_t console_language_return;
  uint32_t null_audio_return;
  // fence, ring space, ring progress, swap throttle, resource
  std::array<uint32_t, 5> gpu_wait_returns;

  uint32_t character_look_target;
  uint32_t character_ragdoll_flags;
  uint8_t character_ragdoll_mask;
  uint32_t character_primary_equipment;
  uint32_t character_secondary_equipment;
  uint32_t character_vehicle;
  uint32_t character_vehicle_flags;
  uint32_t character_last_damage;  // level milliseconds followed by three view floats
  uint32_t vehicle_state;
  uint32_t controller_desired_velocity;
  std::array<uint32_t, 2> controller_aim;
  uint32_t action_character;
  // The intro sequence state, counted from the address its per-frame callback receives.
  uint32_t sequence_state;

  uint32_t camera_bytes;
  uint32_t camera_velocity;
  uint32_t camera_target;
  uint32_t camera_previous_target;
  uint32_t camera_listener_point;

  uint32_t hit_merge_ticks;
  bool jump_height_cheat;
  // The float the jump solver multiplies by the gravity scale and the squared air time.
  uint32_t jump_gravity_constant;

  // Free Aim (src/free_aim.cpp); aim_action is the LT action id the lock-on input reads.
  uint32_t aim_action;
  uint32_t character_targeting;
  uint32_t controller_zoomed;
  uint32_t targeting_forced_target;
  // The camera's lock framing flag, its state, the controller it follows, that controller's yaw and pitch, and the
  // targeting object's locked-target link.
  uint32_t camera_aim_framing;
  uint32_t camera_state;
  uint32_t camera_manager;
  uint32_t camera_allocation;
  uint32_t camera_player_flag;
  uint32_t camera_active;
  uint32_t controller_camera;
  uint32_t controller_input_enabled;
  uint32_t camera_controller;
  uint32_t controller_yaw;
  uint32_t controller_pitch;
  uint32_t targeting_locked;

  // The orb map overlay (src/orb_map.cpp). cPickup's own vtable, and the list-entry descriptor vtable the minimap and
  // pause map markers share with supply points; the supply point table global; and the two float constants the pause
  // map view's world-to-layout conversion reads (an "unset" pan sentinel and the pan blend factor).
  uint32_t orb_pickup_vtable;
  uint32_t orb_list_vtable;
  uint32_t listener_position;
  uint32_t orbs;
  uint32_t save_closed_return;
  uint32_t orb_return;
  uint32_t orb_supply_points;
  uint32_t orb_unset_pan;
  uint32_t orb_pan_factor;

  // The options object's global and its music and voice volumes, the values the audio screen's sliders show.
  uint32_t options_object;
  uint32_t options_music_volume;
  uint32_t options_voice_volume;

  // The crowd pedestrian's velocity and its arrival count of updates.
  uint32_t crowd_velocity;
  uint32_t crowd_arrival_count;
};

inline constexpr uint32_t kCharacterPositionOffset = 0x140;

inline constexpr GuestLayout kLayoutBase = {
    .camera_aspect = 0x82BAA498,
    .time_scale = 0x82C63578,
    .timing_object = 0x82DE25C0,
    .limiter_frame_rate = 0x82BAA330,
    .measured_frame_valid = 0x82DE3FB0,
    .measured_frame_ms = 0x82D99128,
    .player_controller = 0x82DE3F3C,
    .coop_session = 0x82DE3EA8,
    .sync_checksum_manager = 0x82BAEB78,
    .entity_manager = 0x82DE3F2C,
    .network = 0x82DE27E4,
    .event_manager = 0x82DE3FB4,
    .district_owner_return = 0x825103FC,
    .enforcer_event_return = 0x824F40BC,
    .gang_reset_return = 0x824F3BE4,
    .gang_clock = 0x83071080,
    .gang_manager = 0x82DE27F4,
    .gang_rating = 80,
    .gang_active = 88,
    .gang_dispatch = 12193,
    .gang_id = 100,
    .gang_pause = 0,
    .npc_role = 2740,
    .npc_ordinary = 2744,
    .npc_squad = 2792,
    .route_retry_return = 0x821914A4,
    .gang_reset_register = 29,
    .district_manager = 0x82DE44F4,
    .city_characters = 0x82DE2368,
    .character_visible = 888,
    .character_model = 9400,
    .character_actor = 4672,
    .animation_manager = 0x82DE23D4,
    .character_animation = 6560,
    .character_animation_map = 8272,
    .character_animation_clip = 6804,
    .character_distance = 9024,
    .character_lod = 9035,
    .character_owner = 5148,
    .owner_bias = 32,
    .crowd_views = 0x82FDE454,
    .crowd_eligible = 2697,
    .water_manager = 0x82DE4338,
    .sync_enabled = 0x82DE25C7,
    .explosion_manager = 0x82DE2644,
    .motion_transform = 0x82988AC0,
    .motion_linear = 0x82988AE0,
    .motion_angular = 0x82988AF0,
    .respawn_event = 0x83071034,
    .vehicle_wreck = 3056,
    .controller_spawn_state = 5912,
    .controller_member = 4896,
    .member_controller = 476,
    .controller_bank = 5904,
    .supply_unlock_return = 0x82533490,
    .boss_dossier_return = 0x826503E8,
    .campaign_read_return = 0x8254E420,
    .campaign_finish_return = 0x8254E65C,
    .boss_discovery = 4468,
    .boss_stats = 4888,
    .boss_defeat = 196,
    .campaign_version = 4,
    .weapon_stride = 112,
    .armory = 0x835d3f84,
    .campaign_time_reader = 0x825671f8,
    .world_writers = {0x82653620, 0x823CD8B8, 0x82567210, 0x8266B7E0, 0x82614F10, 0x822007A0},
    .writer_data = 60,
    .writer_size = 68,
    .writer_valid = 76,
    .controller_skills = 2740,
    .controller_event16 = 2852,
    .ai_subject = 352,
    .ai_vehicle = 348,
    .vehicle_seats = 3136,
    .driver_link = 188,
    .controller_tracker = 5388,
    .level = 0x82DE2674,
    .member_name = 416,
    .controller_preset = 5361,
    .controller_spawn = 4912,
    .member_ready = 405,
    .member_data = 408,
    .remote = 0x82DE3F40,
    .skill_defaults = 0x82BA84E8,
    .register_result = 0x830A18A4,
    .action_vtable = 0x820AAD18,
    .position_agent = 0x822A2738,
    .position_body = 2004,
    .position_bytes = 9005,
    .action_count = 0x82DE2920,
    .get_skills = 0x82299350,
    .skill_virtual = 1220,
    .character_skills = 9056,
    .streaming = 0x82DE2338,
    .fade_radius = 0x82BAAC08,
    .fade_scale = 0x82BA9054,
    .font_object = 0x82D94CBC,
    .camera_tuning = 0x82DE258C,
    .presentation_flag = 0x82DE450A,
    .frontend_singleton = 0x835D3C70,
    .thrown_weapon_vtables = {0x820991D8, 0x8209C3D0, 0x8209CA90, 0x8209D0D8, 0x820991D8},
    .repeat_present_return = 0x826CE148,
    .console_language_return = 0x8232293C,
    .null_audio_return = 0x8225D5F0,
    .gpu_wait_returns = {0x826BB590, 0x826BAD10, 0x826BA6EC, 0x826BD160, 0x826CD9C0},
    .character_look_target = 5040,
    .character_ragdoll_flags = 4220,
    .character_ragdoll_mask = 0xFF,
    .character_primary_equipment = 6304,
    .character_secondary_equipment = 6308,
    .character_vehicle = 5580,
    .character_vehicle_flags = 5457,
    .character_last_damage = 9016,
    .vehicle_state = 3064,
    .controller_desired_velocity = 5072,
    .controller_aim = {5152, 5104},
    .action_character = 260,
    .sequence_state = 136,
    .camera_bytes = 7152,
    .camera_velocity = 6336,
    .camera_target = 6352,
    .camera_previous_target = 6368,
    .camera_listener_point = 6384,
    .hit_merge_ticks = 10,
    .jump_height_cheat = true,
    .jump_gravity_constant = 0x8207047C,
    .aim_action = 0x82D94DB8,
    .character_targeting = 5152,
    .controller_zoomed = 4976,
    .targeting_forced_target = 1956,
    .camera_aim_framing = 6059,
    .camera_state = 6508,
    .camera_manager = 0x82DE2574,
    .camera_allocation = 7584,
    .camera_player_flag = 5672,
    .camera_active = 6500,
    .controller_camera = 5692,
    .controller_input_enabled = 2748,
    .camera_controller = 5696,
    .controller_yaw = 5268,
    .controller_pitch = 5264,
    .targeting_locked = 732,
    .orb_pickup_vtable = 0x820B39C8,
    .orb_list_vtable = 0x820A83C8,
    .listener_position = 0x82D33F48,
    .orbs = 0x82DE3F34,
    .save_closed_return = 0x82673ACC,
    .orb_return = 0x82313D50,
    .orb_supply_points = 0x82DE2678,
    .orb_unset_pan = 0x820722DC,
    .orb_pan_factor = 0x8207047C,
    .options_object = 0x835D47F8,
    .options_music_volume = 1720,
    .options_voice_volume = 1716,
    .crowd_velocity = 112,
    .crowd_arrival_count = 176,
};

inline constexpr uint32_t kTu6ProfileManager = 0x82E79AD8;
inline constexpr uint32_t kTu6WeaponProfileType = 0x83090ACC;
inline constexpr uint32_t kTu6KeysSkillTable = 0x82E7B44C;
inline constexpr uint32_t kTu6TagLauncherName = 0x820B13E0;
inline constexpr uint32_t kTu6OfflineSerial = 0x82C3A190;
inline constexpr uint32_t kTu6Action2Vtable = 0x8208E2C0;
inline constexpr uint32_t kTu6ActionRandom = 0x82EE6A58;
inline constexpr uint32_t kTu6IdleClock = 0x83095FA8;
inline constexpr uint32_t kTu6Action15Vtable = 0x8208E518;
inline constexpr uint32_t kTu6CharacterImpulseReturn = 0x822E0890;
inline constexpr uint32_t kTu6VehiclePhysicsVtable = 0x820BC5A8;
inline constexpr uint32_t kTu6AgentDriftVtable = 0x8208C6D4;
inline constexpr uint32_t kTu6Action12Vtable = 0x8208D230;
inline constexpr uint32_t kTu6CityVehicleType = 0x830C51EC;
inline constexpr uint32_t kTu6EnforcerActorReturn = 0x8240D5AC;
inline constexpr uint32_t kTu6EnforcerAllyReturn = 0x8240D64C;

inline constexpr GuestLayout kLayoutTitleUpdate6 = {
    .camera_aspect = 0x82C3ACB8,
    .time_scale = 0x82CF6C98,
    .timing_object = 0x82E79A14,
    .limiter_frame_rate = 0x82C3A9A4,
    .measured_frame_valid = 0x82E7B447,
    .measured_frame_ms = 0x82E2C268,
    .player_controller = 0x82E7B3DC,
    .coop_session = 0x82E7B344,
    .sync_checksum_manager = 0x82C3F4D8,
    .entity_manager = 0x82E7B3CC,
    .network = 0x82E79C44,
    .event_manager = 0x82E7B46C,
    .district_owner_return = 0x82577144,
    .enforcer_event_return = 0x82554A9C,
    .gang_reset_return = 0x82554658,
    .gang_clock = 0x83095FAC,
    .gang_manager = 0x82E79C54,
    .gang_rating = 84,
    .gang_active = 92,
    .gang_dispatch = 12209,
    .gang_id = 104,
    .gang_pause = 80,
    .npc_role = 2724,
    .npc_ordinary = 2728,
    .npc_squad = 2776,
    .route_retry_return = 0x821A41F4,
    .gang_reset_register = 30,
    .district_manager = 0x82E7B9F0,
    .city_characters = 0x82E797A8,
    .character_visible = 892,
    .character_model = 7448,
    .character_actor = 3008,
    .animation_manager = 0x82E7981C,
    .character_animation = 4560,
    .character_animation_map = 6240,
    .character_animation_clip = 4772,
    .character_distance = 7028,
    .character_lod = 7069,
    .character_owner = 3184,
    .owner_bias = 0,
    .crowd_views = 0x8300EE34,
    .crowd_eligible = 2689,
    .water_manager = 0x82E7B7F0,
    .sync_enabled = 0x82E79A1B,
    .explosion_manager = 0x82E79A9C,
    .motion_transform = 0x82A11A00,
    .motion_linear = 0x82A11A20,
    .motion_angular = 0x82A11A30,
    .respawn_event = 0x83095F60,
    .vehicle_wreck = 3040,
    .controller_spawn_state = 8052,
    .controller_member = 5264,
    .member_controller = 484,
    .controller_bank = 8044,
    .supply_unlock_return = 0x8259CEE8,
    .boss_dossier_return = 0,
    .campaign_read_return = 0x825B90D8,
    .campaign_finish_return = 0x825B94A8,
    .boss_discovery = 4492,
    .boss_stats = 5248,
    .boss_defeat = 364,
    .campaign_version = 6,
    .weapon_stride = 88,
    .armory = 0x835fb7ec,
    .campaign_time_reader = 0x825d1ac0,
    .world_writers = {0x826CC6C8, 0x82414DC0, 0x825D1AD8, 0x826E66D0, 0x82688468, 0x822176B8},
    .writer_data = 64,
    .writer_size = 72,
    .writer_valid = 84,
    .controller_skills = 2724,
    .controller_event16 = 2836,
    .ai_subject = 400,
    .ai_vehicle = 396,
    .vehicle_seats = 3120,
    .driver_link = 188,
    .controller_tracker = 5280,
    .level = 0x82E79AD0,
    .member_name = 424,
    .controller_preset = 5967,
    .controller_spawn = 5296,
    .member_ready = 413,
    .member_data = 416,
    .remote = 0x82E7B3E0,
    .skill_defaults = 0x82C38AFC,
    .register_result = 0x830C88BC,
    .action_vtable = 0x820B14C8,
    .position_agent = 0x822CB3D0,
    .position_body = 1260,
    .position_bytes = 7007,
    .action_count = 0x82E79D98,
    .get_skills = 0x822C1B10,
    .skill_virtual = 1240,
    .character_skills = 7104,
    .streaming = 0x82E79778,
    .fade_radius = 0x82C3B438,
    .fade_scale = 0x82C3972C,
    .font_object = 0x82E27B78,
    .camera_tuning = 0x82E799DC,
    .presentation_flag = 0x82E7BA07,
    .frontend_singleton = 0x835FB5A0,
    .thrown_weapon_vtables = {0x820A0530, 0x8209C2B0, 0x8209C988, 0x8209CFE8, 0x820A1DB0},
    .repeat_present_return = 0x827574F0,
    .console_language_return = 0x82356964,
    .null_audio_return = 0x82282388,
    .gpu_wait_returns = {0x82744928, 0x827440A8, 0x82743A84, 0x827464F8, 0x82756D68},
    .character_look_target = 3088,
    .character_ragdoll_flags = 2436,
    .character_ragdoll_mask = 0x20,
    .character_primary_equipment = 4304,
    .character_secondary_equipment = 4308,
    .character_vehicle = 3588,
    .character_vehicle_flags = 3473,
    .character_last_damage = 7020,
    .vehicle_state = 3048,
    .controller_desired_velocity = 5696,
    .controller_aim = {5760, 5728},
    .action_character = 252,
    .sequence_state = 140,
    .camera_bytes = 7184,
    .camera_velocity = 6368,
    .camera_target = 6384,
    .camera_previous_target = 6400,
    .camera_listener_point = 6416,
    .hit_merge_ticks = 5,
    .jump_height_cheat = true,
    .jump_gravity_constant = 0x82070594,
    .aim_action = 0x82E27C94,
    .character_targeting = 3188,
    .controller_zoomed = 7503,
    .targeting_forced_target = 1968,
    .camera_aim_framing = 6091,
    .camera_state = 6540,
    .camera_manager = 0x82E799C0,
    .camera_allocation = 7632,
    .camera_player_flag = 5688,
    .camera_active = 6532,
    .controller_camera = 7808,
    .controller_input_enabled = 2732,
    .camera_controller = 5712,
    .controller_yaw = 5884,
    .controller_pitch = 5880,
    .targeting_locked = 748,
    .orb_pickup_vtable = 0x820BAD38,
    .orb_list_vtable = 0x820AD9D8,
    .listener_position = 0x82DC72B0,
    .orbs = 0x82E7B3D4,
    .save_closed_return = 0x826EFCEC,
    .orb_return = 0x82346DBC,
    .orb_supply_points = 0x82E79AD4,
    .orb_unset_pan = 0x820725DC,
    .orb_pan_factor = 0x82070594,
    .options_object = 0x835FC0E0,
    .options_music_volume = 2032,
    .options_voice_volume = 2028,
    .crowd_velocity = 96,
    .crowd_arrival_count = 156,
};

inline constexpr const GuestLayout& LayoutFor(content::GuestBuild build) {
  return build == content::GuestBuild::kTitleUpdate6 ? kLayoutTitleUpdate6 : kLayoutBase;
}

inline const GuestLayout& Layout() {
  return LayoutFor(RunningBuild());
}

}  // namespace crackdown
