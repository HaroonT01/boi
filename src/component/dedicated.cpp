#include "dedicated.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../ownership.hpp"
#include "command.hpp"
#include "dvar.hpp"
#include "network.hpp"
#include "scheduler.hpp"
#include "server_list.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace dedicated {
namespace {
std::mutex ded_mutex;
std::vector<rotation_entry> active_rotation;
size_t rotation_index = 0;
std::string current_map;
std::string current_gametype;
std::atomic<uint32_t> heartbeat_count{0};
std::atomic<uint32_t> connect_attempts{0};

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string read_dvar_string(const std::string_view name, const char *fallback) {
  const engine::setting *s = dvar::find(name);
  if (!s) {
    return fallback;
  }
  switch (s->type) {
  case engine::setting_type::string:
    return (s->current.string && *s->current.string) ? std::string(s->current.string) : std::string(fallback);
  case engine::setting_type::integer:
    return std::to_string(s->current.integer);
  case engine::setting_type::boolean:
    return s->current.boolean ? "1" : "0";
  case engine::setting_type::decimal:
    return std::to_string(s->current.decimal);
  }
  return fallback;
}

std::vector<std::string> split_tokens(const std::string_view text) {
  std::vector<std::string> tokens;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) {
      ++i;
    }
    if (i >= text.size()) {
      break;
    }
    std::string tok;
    if (text[i] == '"') {
      ++i;
      while (i < text.size() && text[i] != '"') {
        tok.push_back(text[i++]);
      }
      if (i < text.size() && text[i] == '"') {
        ++i;
      }
    } else {
      while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) {
        tok.push_back(text[i++]);
      }
    }
    if (!tok.empty()) {
      tokens.push_back(std::move(tok));
    }
  }
  return tokens;
}

void exec_server_config_if_present() {
  char cfg_env[MAX_PATH]{};
  const DWORD env_len = GetEnvironmentVariableA("BO1_CLIENT_SERVER_CFG", cfg_env, sizeof(cfg_env));
  const std::string cfg_name = (env_len > 0 && env_len < sizeof(cfg_env)) ? std::string(cfg_env, env_len)
                                                                          : std::string("dedicated.cfg");

  wchar_t exe[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (exe_len == 0 || exe_len >= MAX_PATH) {
    return;
  }
  const std::filesystem::path exe_dir = std::filesystem::path(exe).parent_path();
  std::filesystem::path found;
  for (const auto &candidate : {std::filesystem::path(cfg_name), exe_dir / cfg_name, exe_dir / "bo1-client" / cfg_name}) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec)) {
      found = candidate;
      break;
    }
  }
  if (found.empty()) {
    return;
  }

  std::ifstream in(found);
  std::string line;
  int executed = 0;
  while (std::getline(in, line)) {
    const size_t comment = line.find("//");
    if (comment != std::string::npos) {
      line.resize(comment);
    }
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) {
      line.erase(line.begin());
    }
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
      line.pop_back();
    }
    if (!line.empty()) {
      command::execute(line);
      ++executed;
    }
  }
  logging::write("[dedicated] queued %d line(s) from %s", executed, found.string().c_str());
}

void emit_heartbeat() {
  const uint32_t seq = heartbeat_count.fetch_add(1, std::memory_order_relaxed) + 1;
  const std::string host = read_dvar_string("sv_hostname", "BO1 Dedicated Server");
  const std::string port = read_dvar_string("net_port", "3074");
  const std::string map = read_dvar_string("mapname", current_map.empty() ? "mp_nuked" : current_map.c_str());
  const std::string gt = read_dvar_string("g_gametype", current_gametype.empty() ? "tdm" : current_gametype.c_str());
  engine::netadr_t master{};
  if (server_list::get_master(master) && loader::unpacked()) {
    const char *tag = game::identify().which == game::mode::singleplayer ? "T5SP" : "T5MP";
    network::send(master, "heartbeat", tag, engine::netsrc_server);
  }
  logging::write("[dedicated] heartbeat #%u host=\"%s\" port=%s map=%s gametype=%s", seq, host.c_str(), port.c_str(),
                 map.c_str(), gt.c_str());
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    command::add("client_map_rotate", [] { rotate_map(); });
    command::add("client_heartbeat", [] { emit_heartbeat(); });
    command::add("client_server_status", [] {
      std::lock_guard lock(ded_mutex);
      logging::write("[dedicated] mode=%s host=\"%s\" port=%s map=%s gametype=%s rotation=%zu/%zu connects=%u",
                     is_enabled() ? "dedicated" : "client",
                     read_dvar_string("sv_hostname", "BO1 Server").c_str(), read_dvar_string("net_port", "3074").c_str(),
                     read_dvar_string("mapname", current_map.empty() ? "none" : current_map.c_str()).c_str(),
                     read_dvar_string("g_gametype", current_gametype.empty() ? "tdm" : current_gametype.c_str()).c_str(),
                     rotation_index, active_rotation.size(), connect_attempts.load(std::memory_order_acquire));
    });

    network::on_server("getinfo", [](const engine::netadr_t &from, const command::params &args) {
      if (!is_enabled()) {
        return false;
      }
      const std::string challenge = args.size() > 1 ? std::string(args.get(1)) : "";
      const std::string payload = "\n" + build_info_string(challenge);
      network::send(from, "infoResponse", payload, engine::netsrc_server);
      return true;
    });

    network::on_server("connect", [](const engine::netadr_t &from, const command::params &args) {
      connect_attempts.fetch_add(1, std::memory_order_relaxed);
      const std::string userinfo = args.join(1);
      if (!verify_client_connect(from, userinfo)) {
        network::send(from, "error", "\nInvalid ownership ticket", engine::netsrc_server);
        return true;
      }
      return false;
    });

    network::on_server("rcon", [](const engine::netadr_t &from, const command::params &args) {
      if (args.size() < 3) {
        return false;
      }
      const std::string configured = read_dvar_string("rcon_password", "");
      if (configured.empty()) {
        return false;
      }
      if (!authorize_rcon(args.get(1), configured)) {
        logging::write("[dedicated] rejected rcon from %s (bad password)", network::format_address(from).c_str());
        network::send(from, "print", "\nInvalid rcon password.\n", engine::netsrc_server);
        return true;
      }
      const std::string cmd = args.join(2);
      logging::write("[dedicated] rcon from %s: %s", network::format_address(from).c_str(), cmd.c_str());
      command::execute(cmd);
      network::send(from, "print", "\nCommand executed.\n", engine::netsrc_server);
      return true;
    });

    if (!is_enabled()) {
      return;
    }

    scheduler::schedule(
        []() {
          const engine::parts &p = engine::find();
          if (!p.commands || !*p.commands) {
            return scheduler::evaluation::reschedule;
          }
          if (p.com_dedicated && *p.com_dedicated) {
            (*p.com_dedicated)->current.integer = 2;
            (*p.com_dedicated)->latched.integer = 2;
          }
          for (engine::command *cmd = *p.commands; cmd; cmd = cmd->next) {
            if (cmd->name && std::string_view(cmd->name) == "map_rotate") {
              cmd->function = +[] { rotate_map(); };
              logging::write("[dedicated] wired map_rotate to client rotation handler");
              break;
            }
          }
          exec_server_config_if_present();
          return scheduler::evaluation::remove;
        },
        scheduler::pipeline::main);

    scheduler::loop([] { emit_heartbeat(); }, scheduler::pipeline::async, std::chrono::seconds(60));
    logging::write("[dedicated] dedicated server mode active (%s)", game::identify().name);
  }
};
} // namespace

bool is_enabled() {
  if (GetEnvironmentVariableW(L"BO1_CLIENT_DEDICATED", nullptr, 0) != 0) {
    return true;
  }
  const char *cmd = GetCommandLineA();
  if (!cmd) {
    return false;
  }
  const std::string lower = to_lower(cmd);
  return lower.find("+set dedicated 2") != std::string::npos || lower.find("+set dedicated 1") != std::string::npos ||
         lower.find("-dedicated") != std::string::npos;
}

std::vector<rotation_entry> parse_rotation(const std::string_view rotation_string) {
  std::vector<rotation_entry> out;
  const std::vector<std::string> tokens = split_tokens(rotation_string);
  std::string active_gt;
  for (size_t i = 0; i + 1 < tokens.size(); ++i) {
    const std::string key = to_lower(tokens[i]);
    if (key == "gametype") {
      active_gt = tokens[++i];
    } else if (key == "map") {
      out.push_back({active_gt, tokens[++i]});
    }
  }
  return out;
}

void set_rotation(const std::string_view rotation_string) {
  std::lock_guard lock(ded_mutex);
  active_rotation = parse_rotation(rotation_string);
  rotation_index = 0;
}

bool next_rotation_entry(rotation_entry &out) {
  std::lock_guard lock(ded_mutex);
  if (active_rotation.empty()) {
    return false;
  }
  out = active_rotation[rotation_index % active_rotation.size()];
  rotation_index = (rotation_index + 1) % active_rotation.size();
  current_gametype = out.gametype;
  current_map = out.map;
  return true;
}

std::string build_info_string(const std::string_view challenge) {
  const std::string hostname = read_dvar_string("sv_hostname", "BO1 Dedicated Server");
  const std::string mapname = read_dvar_string("mapname", current_map.empty() ? "mp_nuked" : current_map.c_str());
  const std::string gametype = read_dvar_string("g_gametype", current_gametype.empty() ? "tdm" : current_gametype.c_str());
  const std::string maxclients = read_dvar_string("sv_maxclients", "18");
  const char *mode = game::identify().which == game::mode::singleplayer ? "sp" : "mp";

  std::string out = "\\hostname\\" + hostname + "\\mapname\\" + mapname + "\\gametype\\" + gametype +
                    "\\clients\\0\\sv_maxclients\\" + maxclients + "\\mode\\" + mode + "\\bo1client\\1";
  if (!challenge.empty()) {
    out += "\\challenge\\";
    out.append(challenge);
  }
  return out;
}

bool authorize_rcon(const std::string_view provided_password, const std::string_view configured_password) {
  return !configured_password.empty() && provided_password == configured_password;
}

bool verify_client_connect(const engine::netadr_t &from, const std::string_view userinfo) {
  const auto fields = network::parse_info_string(userinfo);
  const auto it = fields.find("ownership_ticket");
  const std::string_view ticket = (it != fields.end()) ? std::string_view(it->second) : std::string_view{};
  const ownership::result verdict = ownership::verify_ticket(ticket);
  if (verdict == ownership::result::not_owned) {
    logging::write("[dedicated] rejected connect from %s (ownership ticket rejected)",
                   network::format_address(from).c_str());
    return false;
  }
  logging::write("[dedicated] accepted connect from %s (ownership=%s)", network::format_address(from).c_str(),
                 verdict == ownership::result::owned ? "verified" : "placeholder");
  return true;
}

bool rotate_map() {
  {
    std::lock_guard lock(ded_mutex);
    if (active_rotation.empty()) {
      const std::string dvar_rot = read_dvar_string("sv_mapRotation", "");
      if (!dvar_rot.empty()) {
        active_rotation = parse_rotation(dvar_rot);
        rotation_index = 0;
      }
    }
  }
  rotation_entry next;
  if (!next_rotation_entry(next)) {
    logging::write("[dedicated] map_rotate: sv_mapRotation is empty");
    return false;
  }
  logging::write("[dedicated] map_rotate -> gametype=%s map=%s",
                 next.gametype.empty() ? "(unchanged)" : next.gametype.c_str(), next.map.c_str());
  if (loader::unpacked()) {
    if (!next.gametype.empty()) {
      command::execute("g_gametype " + next.gametype);
    }
    command::execute("map " + next.map);
  }
  return true;
}

REGISTER_COMPONENT(component)
} // namespace dedicated
