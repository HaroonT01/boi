#pragma once

#include "../engine.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace party {
enum class state : int {
  idle = 0,
  in_lobby = 1,
  launching = 2,
  in_match = 3,
};

struct member {
  uint64_t xuid{0};
  std::string name;
  engine::netadr_t address{};
  std::string address_str;
  bool is_leader{false};
  bool ready{false};
  bool is_local{false};
  std::chrono::steady_clock::time_point last_seen{};
};

struct invite_info {
  uint64_t party_id{0};
  uint64_t leader_xuid{0};
  std::string leader_name;
  engine::netadr_t leader_address{};
  std::string leader_address_str;
  std::string mode;
};

struct info {
  uint64_t party_id{0};
  state current_state{state::idle};
  uint64_t leader_xuid{0};
  std::string target_server;
  bool auto_follow{true};
  size_t max_members{6};
  std::vector<member> members;
};

const char *state_name(state s);

// Resets all local party state and pending invites.
void reset();

// Party lifecycle.
uint64_t create();
bool invite(std::string_view friend_or_address);
bool has_pending_invite();
bool pending_invite(invite_info &out);
bool accept_invite();
void decline_invite();
bool join(std::string_view leader_address, uint64_t party_id = 0);
bool leave();
bool kick(std::string_view name_or_xuid);

// Ready-up workflow.
bool set_ready(bool ready);
bool toggle_ready();
bool all_ready();

// Follow-the-leader workflow.
bool launch(std::string_view server_address, bool force = false);
void on_local_connect(std::string_view server_address);
void set_auto_follow(bool enabled);

// Return-to-lobby workflow.
bool return_to_lobby(std::string_view reason = "leader returned to lobby");

// Introspection.
info snapshot();
bool in_party();
bool is_leader();

// OOB wire protocol helpers (also wired to network::on in post_unpack).
std::string serialize_state();
bool handle_invite(const engine::netadr_t &from, std::string_view info_string);
bool handle_join(const engine::netadr_t &from, std::string_view info_string);
bool handle_leave(const engine::netadr_t &from, std::string_view info_string);
bool handle_ready(const engine::netadr_t &from, std::string_view info_string);
bool handle_state(const engine::netadr_t &from, std::string_view info_string);
bool handle_follow(const engine::netadr_t &from, std::string_view info_string);
bool handle_return(const engine::netadr_t &from, std::string_view info_string);
} // namespace party
