#pragma once

#include "demonware/servers/auth_server.hpp"
#include "demonware/servers/lobby_server.hpp"
#include "demonware/servers/stun_server.hpp"

#include <cstdint>
#include <string_view>

namespace demonware {
constexpr uint32_t auth_virtual_ip = 0x7F000002U;  // 127.0.0.2
constexpr uint32_t lobby_virtual_ip = 0x7F000003U; // 127.0.0.3
constexpr uint32_t stun_virtual_ip = 0x7F000004U;  // 127.0.0.4

uint32_t resolve_virtual_ip(std::string_view hostname);

auth_server &auth();
lobby_server &lobby();
stun_server &stun();
} // namespace demonware
