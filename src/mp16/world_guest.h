#pragma once
#include "guest_hooks.h"
#include "mp16/world.h"

namespace crackdown::mp16 {
using AgentObjects = std::array<uint32_t,kSeats>;
void ResetWorld();
void StepWorld(PPCContext& ctx, uint8_t* base, uint32_t scratch, uint32_t session, int slot, uint32_t frame, uint32_t driven, const AgentObjects& agents);
}
