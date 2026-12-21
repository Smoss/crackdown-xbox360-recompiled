#pragma once
#include "guest_hooks.h"
#include "mp16/world.h"

namespace crackdown::mp16 {
using AgentObjects = std::array<uint32_t,kSeats>;
void ResetWorld();
bool StageRaceCar(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t vehicle, Point gate);
unsigned ActiveTraffic(uint32_t session, int slot);
void PreloadParked(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t session, const std::vector<Car>& cars);
void StepWorld(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t session, int slot, uint32_t frame, uint32_t driven, uint16_t leaders, const AgentObjects& agents, bool restoring, bool capture);
}
