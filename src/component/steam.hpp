#pragma once

#include <cstdint>

namespace steam {
uint64_t user_id();
const char *player_name();
uint32_t app_id();
void *friends_interface_ptr();
} // namespace steam
