#pragma once

#include "lockstep16/engine.h"
#include "netplay/lobby_mux.h"

namespace crackdown::mp16 {
// Called on the simulation thread. The bridge owns the mux for the lifetime
// of one match generation and serializes access against transport changes.
inline std::optional<Frame> Pump(netplay::LobbyMux& mux, LockstepEngine16& engine,
                                 uint64_t now, const Pad& pad, uint64_t checksum) {
  auto send = [&](int dest, const Bytes& bytes) {
    mux.SendLobby(dest, {kPort, kPort, bytes});
  };
  int from;
  netplay::LobbyDatagram datagram;
  for (int n = 0; n < 128 && mux.TakePort(kPort, from, datagram); ++n) {
    if (datagram.from_port == kPort) engine.Receive(from, datagram.data, now, send);
  }
  return engine.Poll(now, pad, checksum, send);
}
}  // namespace crackdown::mp16
