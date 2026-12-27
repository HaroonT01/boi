#pragma once

#include "../engine.hpp"
#include "command.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace network {
using oob_callback = std::function<bool(const engine::netadr_t &from, const command::params &args)>;

bool parse_address(std::string_view text, engine::netadr_t &out, uint16_t default_port = engine::default_server_port);
std::string format_address(const engine::netadr_t &adr);

bool send(const engine::netadr_t &target, std::string_view cmd, std::string_view data = {},
          int sock = engine::netsrc_client1);

void on(std::string_view cmd, oob_callback callback);
void on_server(std::string_view cmd, oob_callback callback);

bool dispatch_client_oob(int local_client, const engine::netadr_t &from, void *msg);
bool dispatch_server_oob(const engine::netadr_t &from, void *msg);

std::unordered_map<std::string, std::string> parse_info_string(std::string_view text);

bool connect_to(std::string_view address);
std::string last_target();
} // namespace network
