#pragma once

#include "../engine.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dedicated {
struct rotation_entry {
  std::string gametype;
  std::string map;
};

bool is_enabled();
std::vector<rotation_entry> parse_rotation(std::string_view rotation_string);
void set_rotation(std::string_view rotation_string);
bool next_rotation_entry(rotation_entry &out);
std::string build_info_string(std::string_view challenge = {});
bool authorize_rcon(std::string_view provided_password, std::string_view configured_password);
bool verify_client_connect(const engine::netadr_t &from, std::string_view userinfo);
bool rotate_map();
} // namespace dedicated
