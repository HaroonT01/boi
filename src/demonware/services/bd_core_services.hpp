#pragma once

#include "../servers/lobby_server.hpp"

namespace demonware {
// Registers all core Demonware services (bdStorage, bdProfiles, bdTitleUtilities, bdStats,
// bdMessaging, bdBandwidthTest, bdMatchMaking, bdCounter, bdDML, bdGroups) on `lobby`.
void register_default_services(lobby_server &lobby);
} // namespace demonware
