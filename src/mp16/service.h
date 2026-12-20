#pragma once

#include "online/online_service.h"
#include "online/websocket.h"
#include "service_endpoints.h"

namespace crackdown::mp16 {

// The experimental protocol needs a matching Worker. Never implicitly
// negotiate it with the default service or send an identity over plain WAN.
enum class Endpoint { Disabled, Local, Secure };

inline Endpoint TestEndpoint(const std::string& url) {
  online::WsUrl parsed;
  if (!online::parse_ws_url(url, parsed, nullptr) || IsRetiredServiceUrl(url) ||
      parsed.path != "/") return Endpoint::Disabled;
  if (!parsed.tls)
    return parsed.host == "127.0.0.1" ? Endpoint::Local : Endpoint::Disabled;
  online::WsUrl production;
  if (!online::parse_ws_url(online::kDefaultServiceUrl, production, nullptr)) return Endpoint::Disabled;
  for (auto& c : parsed.host) c = char(std::tolower(static_cast<unsigned char>(c)));
  while (parsed.host.ends_with('.')) parsed.host.pop_back();
  return parsed.host.empty() || parsed.host == production.host ? Endpoint::Disabled : Endpoint::Secure;
}

}  // namespace crackdown::mp16
