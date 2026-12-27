#pragma once

#include "../engine.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace server_list {
struct server_entry {
  engine::netadr_t address{};
  std::string address_str;
  std::string hostname;
  std::string mapname;
  std::string gametype;
  std::string mode;
  int clients{0};
  int max_clients{0};
  int ping_ms{-1};
  bool password_protected{false};
  bool favorite{false};
  bool responded{false};
  std::string challenge;
  std::chrono::steady_clock::time_point ping_sent{};
};

// Parses a Quake/CoD/BOIII binary getserversResponse payload:
//   "\\<4-byte ip><2-byte big-endian port>\\...\\EOT"
std::vector<engine::netadr_t> parse_getservers_response(const uint8_t *data, size_t len);

// Builds a binary getserversResponse payload (useful for master relays and testing).
std::vector<uint8_t> build_getservers_response(const std::vector<engine::netadr_t> &servers);

// Master server configuration (empty if none configured).
bool set_master(std::string_view address);
bool get_master(engine::netadr_t &out);
std::string master_address_string();

// Favorites persistence (<storage_root>/favorites.txt).
bool add_favorite(std::string_view address);
bool remove_favorite(std::string_view address);
std::vector<std::string> load_favorites();

// Server list state management.
void clear();
bool upsert_target(const engine::netadr_t &adr, bool favorite = false);
void handle_info_response(const engine::netadr_t &from, std::string_view info_string);
void handle_getservers_response(const uint8_t *data, size_t len);
void refresh();

// Returns a sorted copy of current servers (responded first, lowest ping first).
std::vector<server_entry> snapshot(std::string_view filter = {});
bool join_index(size_t one_based_index);

// Opens an interactive Win32 server browser window (non-blocking thread).
void open_browser_window();
} // namespace server_list
