#pragma once

#include "../engine.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace friends {
enum class presence_state : int {
  offline = 0,
  online = 1,
  in_lobby = 2,
  in_game = 3,
};

struct friend_entry {
  uint64_t xuid{0};
  std::string name;
  engine::netadr_t address{};
  std::string address_str;
  presence_state state{presence_state::offline};
  std::string current_server;
  std::string status_text;
  std::chrono::steady_clock::time_point last_seen{};
};

const char *state_name(presence_state state);

// Clears in-memory friends list (does not erase disk file).
void clear();

// Reloads persisted friends from <storage_root>/friends.txt.
void reload();

// Adds or updates a friend (persisted to <storage_root>/friends.txt).
// If xuid == 0, a stable deterministic 64-bit ID is derived from name + address.
bool add(std::string_view name, std::string_view address, uint64_t xuid = 0);
bool remove(std::string_view name_or_address);

// Queries (thread-safe).
std::vector<friend_entry> list();
size_t count();
bool get_by_index(size_t zero_based_index, friend_entry &out);
bool find(std::string_view name_or_address, friend_entry &out);
bool find_by_xuid(uint64_t xuid, friend_entry &out);

// Presence protocol (friendPing / friendPong OOB packets).
std::string build_presence_info(presence_state state, std::string_view current_server = {},
                                std::string_view status_text = {});
void refresh_presence();
void handle_presence_ping(const engine::netadr_t &from, std::string_view info_string);
void handle_presence_pong(const engine::netadr_t &from, std::string_view info_string);

// Joins a friend by name, 1-based list index, or address.
// Connects to their current_server if in_game, or requests to join their party if in_lobby.
bool join(std::string_view name_or_index);
} // namespace friends
